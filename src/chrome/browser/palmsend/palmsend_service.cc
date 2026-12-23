// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/palmsend/palmsend_service.h"

#include <algorithm>
#include <utility>

#include "base/base64.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/palmsend/palmsend_platform.h"
#include "chrome/browser/palmsend/palmsend_strings.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/qr_code_generator/qr_code_generator.h"
#include "content/public/browser/browser_thread.h"
#include "net/base/mime_util.h"
#include "net/base/url_util.h"
#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"

#if BUILDFLAG(IS_ANDROID)
#include "base/android/content_uri_utils.h"
#endif

namespace palmsend {

namespace {

constexpr char kPrefDeviceId[] = "palmsend.device_id";
constexpr char kPrefName[] = "palmsend.name";
constexpr char kPrefEnabled[] = "palmsend.enabled";
constexpr char kPrefLive[] = "palmsend.live_clipboard";
constexpr char kPrefBackground[] = "palmsend.background";
constexpr char kPrefIncognitoTabs[] = "palmsend.share_incognito_tabs";
constexpr char kPrefPeers[] = "palmsend.peers";

constexpr size_t kMaxHistory = 50;
// How long a copied text is still delivered to devices that show up later.
constexpr base::TimeDelta kLiveTextLifetime = base::Minutes(10);
constexpr base::TimeDelta kActiveInterval = base::Seconds(5);
constexpr base::TimeDelta kContactLifetime = base::Minutes(2);
#if BUILDFLAG(IS_ANDROID)
constexpr base::TimeDelta kBackgroundInterval = base::Seconds(20);
#else
constexpr base::TimeDelta kClipboardPoll = base::Milliseconds(700);
#endif

constexpr char kQrScheme[] = "palmsend";

bool g_shut_down = false;
PalmSendService* g_service = nullptr;

const char* RuleToString(PalmSendService::Rule rule) {
  switch (rule) {
    case PalmSendService::Rule::kAsk:
      return "ask";
    case PalmSendService::Rule::kAuto:
      return "auto";
    case PalmSendService::Rule::kBlock:
      return "block";
  }
}

PalmSendService::Rule RuleFromString(const std::string* value) {
  if (value && *value == "auto") {
    return PalmSendService::Rule::kAuto;
  }
  if (value && *value == "block") {
    return PalmSendService::Rule::kBlock;
  }
  return PalmSendService::Rule::kAsk;
}

const char* StateToString(TransferState state) {
  switch (state) {
    case TransferState::kConnecting:
      return "connecting";
    case TransferState::kWaiting:
      return "waiting";
    case TransferState::kActive:
      return "active";
    case TransferState::kDone:
      return "done";
    case TransferState::kRejected:
      return "rejected";
    case TransferState::kCanceled:
      return "canceled";
    case TransferState::kFailed:
      return "failed";
  }
}

// Credentials embedded in a URL never leave this device.
GURL WithoutCredentials(const GURL& url) {
  GURL::Replacements replacements;
  replacements.ClearUsername();
  replacements.ClearPassword();
  return url.ReplaceComponents(replacements);
}

std::u16string DescribeFiles(const std::string& name, int count) {
  return count > 1
             ? GetString(Str::kMoreFiles, base::UTF8ToUTF16(name),
                         base::NumberToString16(count - 1))
             : base::UTF8ToUTF16(name);
}

struct QrCode {
  std::string id;
  std::string token;
  std::string name;
  std::vector<net::IPEndPoint> endpoints;
};

std::optional<QrCode> ParseQr(const std::string& text) {
  const GURL url(text);
  if (!url.is_valid() || !url.SchemeIs(kQrScheme)) {
    return std::nullopt;
  }
  QrCode code;
  std::string addresses;
  std::string port_string;
  int port = 0;
  if (!net::GetValueForKeyInQuery(url, "i", &code.id) ||
      !net::GetValueForKeyInQuery(url, "s", &code.token) ||
      !net::GetValueForKeyInQuery(url, "a", &addresses) ||
      !net::GetValueForKeyInQuery(url, "p", &port_string) ||
      !base::StringToInt(port_string, &port) || port <= 0 || port > 65535 ||
      code.id.size() != 32 || code.token.size() != 32) {
    return std::nullopt;
  }
  std::string name;
  net::GetValueForKeyInQuery(url, "n", &name);
  base::TruncateUTF8ToByteSize(name, 64, &code.name);
  for (const auto& piece :
       base::SplitStringPiece(addresses, ",", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    net::IPAddress address;
    if (code.endpoints.size() < 8 && address.AssignFromIPLiteral(piece)) {
      code.endpoints.emplace_back(address, static_cast<uint16_t>(port));
    }
  }
  return code;
}

std::string BuildQr(const LocalDevice& device, const PairingOffer& offer) {
  GURL url(base::StrCat({kQrScheme, "://pair"}));
  url = net::AppendQueryParameter(url, "i", device.id);
  url = net::AppendQueryParameter(url, "s", offer.token);
  url = net::AppendQueryParameter(url, "p", base::NumberToString(offer.port));
  url = net::AppendQueryParameter(url, "a",
                                  base::JoinString(offer.addresses, ","));
  url = net::AppendQueryParameter(url, "n", device.name);
  return url.spec();
}

}  // namespace

PalmSendService::PairedDevice::PairedDevice() = default;
PalmSendService::PairedDevice::PairedDevice(const PairedDevice&) = default;
PalmSendService::PairedDevice& PalmSendService::PairedDevice::operator=(
    const PairedDevice&) = default;
PalmSendService::PairedDevice::~PairedDevice() = default;

// static
PalmSendService* PalmSendService::Get() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!g_service && !g_shut_down && g_browser_process &&
      g_browser_process->local_state()) {
    g_service = new PalmSendService();
  }
  return g_service;
}

// static
void PalmSendService::Shutdown() {
  g_shut_down = true;
  delete std::exchange(g_service, nullptr);
}

// static
void PalmSendService::RegisterLocalStatePrefs(PrefRegistrySimple* registry) {
  registry->RegisterStringPref(kPrefDeviceId, std::string());
  registry->RegisterStringPref(kPrefName, std::string());
  registry->RegisterBooleanPref(kPrefEnabled, true);
  registry->RegisterBooleanPref(kPrefLive, false);
  registry->RegisterBooleanPref(kPrefBackground, false);
  registry->RegisterBooleanPref(kPrefIncognitoTabs, false);
  registry->RegisterDictionaryPref(kPrefPeers);
}

PalmSendService::PalmSendService() {
  PrefService* prefs = g_browser_process->local_state();
  if (prefs->GetString(kPrefDeviceId).size() != 32) {
    prefs->SetString(kPrefDeviceId, base::ToLowerASCII(base::HexEncode(
                                        base::RandBytesAsVector(16))));
  }
  g_browser_process->os_crypt_async()->GetInstance(base::BindOnce(
      &PalmSendService::OnEncryptor, weak_factory_.GetWeakPtr()));
}

PalmSendService::~PalmSendService() {
  engine_.Reset();
  thread_.Stop();
}

void PalmSendService::OnEncryptor(
    scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  encryptor_ = std::move(encryptor);
  LoadPeers();

  base::Thread::Options options(base::MessagePumpType::IO, 0);
  if (!thread_.StartWithOptions(std::move(options))) {
    return;
  }
  const auto weak = weak_factory_.GetWeakPtr();
  const auto bind = [&]<typename... Args>(void (PalmSendService::*method)(
                        Args...)) {
    return base::BindPostTaskToCurrentDefault(
        base::BindRepeating(method, weak));
  };
  Engine::Callbacks callbacks;
  callbacks.on_nearby = bind(&PalmSendService::OnNearby);
  callbacks.on_pairing_offer = bind(&PalmSendService::OnPairingOffer);
  callbacks.on_paired = bind(&PalmSendService::OnPaired);
  callbacks.on_peer_seen = bind(&PalmSendService::OnPeerSeen);
  callbacks.on_unpaired = bind(&PalmSendService::OnUnpaired);
  callbacks.on_transfer = bind(&PalmSendService::OnTransfer);
  callbacks.on_incoming_files = bind(&PalmSendService::OnIncomingFiles);
  callbacks.on_link = bind(&PalmSendService::OnLink);
  callbacks.on_text = bind(&PalmSendService::OnText);
  callbacks.on_tabs_request = bind(&PalmSendService::OnTabsRequest);
  engine_ = base::SequenceBound<Engine>(
      thread_.task_runner(), std::move(callbacks),
      base::BindRepeating(&platform::CreateSink), Engine::Options());
  PushPeers();
  ApplyState();
}

// Settings ---------------------------------------------------------------------

void PalmSendService::LoadPeers() {
  const base::DictValue& stored =
      g_browser_process->local_state()->GetDict(kPrefPeers);
  for (const auto [id, value] : stored) {
    const base::DictValue* dict = value.GetIfDict();
    const std::string* key = dict ? dict->FindString("key") : nullptr;
    std::string encrypted;
    std::string plain;
    if (!key || !base::Base64Decode(*key, &encrypted) ||
        !encryptor_->DecryptString(encrypted, &plain) ||
        plain.size() != std::tuple_size_v<Key>) {
      // Without its key a device can't be talked to. It stays in the prefs, as
      // the system's key store may just be locked right now.
      continue;
    }
    PairedDevice device;
    device.peer.id = id;
    std::ranges::copy(base::as_byte_span(plain), device.peer.key.begin());
    if (const auto* name = dict->FindString("name")) {
      device.peer.name = *name;
    }
    if (const auto* kind = dict->FindString("kind")) {
      device.peer.kind = *kind;
    }
    device.files = RuleFromString(dict->FindString("files"));
    device.links = RuleFromString(dict->FindString("links"));
    device.clipboard = dict->FindBool("clipboard").value_or(true);
    device.tabs = dict->FindBool("tabs").value_or(true);
    if (const auto* directory = dict->FindString("dir")) {
      device.directory = base::FilePath::FromUTF8Unsafe(*directory);
    }
    net::IPAddress address;
    const auto* ip = dict->FindString("ip");
    if (ip && address.AssignFromIPLiteral(*ip)) {
      device.peer.last_endpoint = net::IPEndPoint(
          address, static_cast<uint16_t>(dict->FindInt("port").value_or(0)));
    }
    peers_[id] = std::move(device);
  }
}

void PalmSendService::SavePeers() {
  if (!encryptor_) {
    return;
  }
  ScopedDictPrefUpdate update(g_browser_process->local_state(), kPrefPeers);
  for (const auto& [id, device] : peers_) {
    std::string encrypted;
    if (!encryptor_->EncryptString(
            std::string(device.peer.key.begin(), device.peer.key.end()),
            &encrypted)) {
      continue;
    }
    base::DictValue dict;
    dict.Set("key", base::Base64Encode(encrypted));
    dict.Set("name", device.peer.name);
    dict.Set("kind", device.peer.kind);
    dict.Set("files", RuleToString(device.files));
    dict.Set("links", RuleToString(device.links));
    dict.Set("clipboard", device.clipboard);
    dict.Set("tabs", device.tabs);
    dict.Set("dir", device.directory.AsUTF8Unsafe());
    if (!device.peer.last_endpoint.address().empty()) {
      dict.Set("ip", device.peer.last_endpoint.address().ToString());
      dict.Set("port", device.peer.last_endpoint.port());
    }
    update->Set(id, std::move(dict));
  }
}

void PalmSendService::PushPeers() {
  std::vector<Peer> peers;
  for (auto& [id, device] : peers_) {
    device.peer.allow_files = device.files != Rule::kBlock;
    device.peer.allow_links = device.links != Rule::kBlock;
    device.peer.allow_clipboard = device.clipboard;
    device.peer.allow_tabs = device.tabs;
    peers.push_back(device.peer);
  }
  if (engine_) {
    engine_.AsyncCall(&Engine::SetPeers).WithArgs(std::move(peers));
  }
}

LocalDevice PalmSendService::GetLocalDevice() const {
  const PrefService* prefs = g_browser_process->local_state();
  LocalDevice device;
  device.id = prefs->GetString(kPrefDeviceId);
  std::string name = prefs->GetString(kPrefName);
  if (name.empty()) {
    name = platform::GetDefaultDeviceName();
  }
  base::TruncateUTF8ToByteSize(name, 64, &device.name);
  device.kind = platform::GetDeviceKind();
  return device;
}

void PalmSendService::ApplyState() {
  if (!engine_) {
    return;
  }
  const PrefService* prefs = g_browser_process->local_state();
  bool wanted = prefs->GetBoolean(kPrefEnabled);
  base::TimeDelta interval = kActiveInterval;
#if BUILDFLAG(IS_ANDROID)
  // Nothing runs behind the user's back: in the background only with the
  // visible service, or to finish a transfer.
  if (!foreground_) {
    wanted = wanted && (prefs->GetBoolean(kPrefBackground) ||
                        HasActiveTransfer());
    interval = kBackgroundInterval;
  }
#endif
  engine_.AsyncCall(&Engine::SetLiveClipboard)
      .WithArgs(prefs->GetBoolean(kPrefLive));
  if (wanted != running_) {
    running_ = wanted;
    if (wanted) {
      engine_.AsyncCall(&Engine::Start).WithArgs(GetLocalDevice());
    } else {
      engine_.AsyncCall(&Engine::Stop);
    }
  }
  engine_.AsyncCall(&Engine::SetAnnounceInterval).WithArgs(interval);
  UpdateClipboardWatch();
  NotifyChanged();
}

void PalmSendService::SetEnabled(bool enabled) {
  g_browser_process->local_state()->SetBoolean(kPrefEnabled, enabled);
  ApplyState();
}

bool PalmSendService::live_clipboard() const {
  return g_browser_process->local_state()->GetBoolean(kPrefLive);
}

void PalmSendService::SetLiveClipboard(bool enabled) {
  g_browser_process->local_state()->SetBoolean(kPrefLive, enabled);
  // What was copied before isn't sent.
  live_text_.clear();
  clipboard_sequence_.reset();
  ApplyState();
}

void PalmSendService::SetBackground(bool enabled) {
  g_browser_process->local_state()->SetBoolean(kPrefBackground, enabled);
  ApplyState();
}

void PalmSendService::SetShareIncognitoTabs(bool enabled) {
  g_browser_process->local_state()->SetBoolean(kPrefIncognitoTabs, enabled);
  NotifyChanged();
}

void PalmSendService::SetForeground(bool foreground) {
  if (foreground_ == foreground) {
    return;
  }
  foreground_ = foreground;
  ApplyState();
  if (foreground) {
    Refresh();
  }
}

void PalmSendService::SetName(const std::string& name) {
  g_browser_process->local_state()->SetString(
      kPrefName,
      base::TrimWhitespaceASCII(name, base::TRIM_ALL));
  if (running_ && engine_) {
    engine_.AsyncCall(&Engine::Start).WithArgs(GetLocalDevice());
  }
  NotifyChanged();
}

void PalmSendService::SetRule(const std::string& peer_id,
                              const std::string& what,
                              Rule rule) {
  auto it = peers_.find(peer_id);
  if (it == peers_.end()) {
    return;
  }
  if (what == "files") {
    it->second.files = rule;
  } else if (what == "links") {
    it->second.links = rule;
  } else if (what == "clipboard") {
    it->second.clipboard = rule != Rule::kBlock;
  } else if (what == "tabs") {
    it->second.tabs = rule != Rule::kBlock;
  }
  SavePeers();
  PushPeers();
  NotifyChanged();
}

void PalmSendService::SetDirectory(const std::string& peer_id,
                                   const base::FilePath& path) {
  auto it = peers_.find(peer_id);
  if (it != peers_.end()) {
    it->second.directory = path;
    SavePeers();
    NotifyChanged();
  }
}

void PalmSendService::Unpair(const std::string& peer_id) {
  if (engine_) {
    engine_.AsyncCall(&Engine::Unpair).WithArgs(peer_id);
  }
  OnUnpaired(peer_id);
}

void PalmSendService::OnUnpaired(const std::string& peer_id) {
  peers_.erase(peer_id);
  last_contact_.erase(peer_id);
  ScopedDictPrefUpdate(g_browser_process->local_state(), kPrefPeers)
      ->Remove(peer_id);
  UpdateClipboardWatch();
  NotifyChanged();
}

void PalmSendService::Refresh() {
  if (engine_) {
    engine_.AsyncCall(&Engine::Refresh);
  }
}

// Pairing ----------------------------------------------------------------------

void PalmSendService::StartPairing() {
  if (engine_) {
    engine_.AsyncCall(&Engine::StartPairing);
  }
}

void PalmSendService::StopPairing() {
  if (engine_) {
    engine_.AsyncCall(&Engine::StopPairing);
  }
}

void PalmSendService::OnPairingOffer(const std::optional<PairingOffer>& offer) {
  offer_ = offer;
  NotifyChanged();
}

void PalmSendService::PairWithPin(const std::string& id,
                                  const std::string& pin,
                                  PairCallback callback) {
  std::string digits;
  base::RemoveChars(pin, " -", &digits);
  PairImpl(id, {}, digits, /*is_token=*/false, std::move(callback));
}

void PalmSendService::PairWithQr(const std::string& text,
                                 PairCallback callback) {
  auto code = ParseQr(text);
  if (!code) {
    std::move(callback).Run(PairError::kProtocol);
    return;
  }
  PairImpl(code->id, std::move(code->endpoints), code->token,
           /*is_token=*/true, std::move(callback));
}

// static
std::optional<std::string> PalmSendService::GetQrDeviceName(
    const std::string& text) {
  const auto code = ParseQr(text);
  return code ? std::make_optional(code->name) : std::nullopt;
}

void PalmSendService::PairImpl(const std::string& id,
                               std::vector<net::IPEndPoint> endpoints,
                               const std::string& code,
                               bool is_token,
                               PairCallback callback) {
  if (!engine_) {
    std::move(callback).Run(PairError::kUnreachable);
    return;
  }
  engine_.AsyncCall(&Engine::Pair)
      .WithArgs(id, std::move(endpoints), code, is_token,
                base::BindPostTaskToCurrentDefault(std::move(callback)));
}

void PalmSendService::OnPaired(const Peer& peer) {
  // Pairing again keeps the rules.
  PairedDevice& device = peers_[peer.id];
  device.peer = peer;
  MarkContact(peer.id);
#if BUILDFLAG(IS_ANDROID)
  // Without this, nothing arrives once the phone leaves Palmium. The user can
  // turn it off, and pairing again does not turn it back on.
  if (g_browser_process->local_state()
          ->FindPreference(kPrefBackground)
          ->IsDefaultValue()) {
    SetBackground(true);
  }
#endif
  SavePeers();
  PushPeers();
  UpdateClipboardWatch();
  platform::ShowInfo(
      GetString(Str::kNotifyPaired, base::UTF8ToUTF16(peer.name)),
      std::u16string());
  NotifyChanged();
}

void PalmSendService::OnPeerSeen(const std::string& peer_id,
                                 const std::string& name,
                                 const std::string& kind,
                                 const net::IPEndPoint& endpoint) {
  auto it = peers_.find(peer_id);
  if (it == peers_.end()) {
    return;
  }
  const bool was_online = IsOnline(peer_id);
  MarkContact(peer_id);
  Peer& peer = it->second.peer;
  const bool changed = (!name.empty() && peer.name != name) ||
                       (!kind.empty() && peer.kind != kind) ||
                       peer.last_endpoint != endpoint;
  if (!changed) {
    if (!was_online) {
      NotifyChanged();
    }
    return;
  }
  if (!name.empty()) {
    peer.name = name;
  }
  if (!kind.empty()) {
    peer.kind = kind;
  }
  peer.last_endpoint = endpoint;
  SavePeers();
  PushPeers();
  NotifyChanged();
}

void PalmSendService::OnNearby(const std::vector<NearbyDevice>& devices) {
  nearby_ = devices;
  // A phone that just woke up gets what was copied in the meantime.
  SendLiveText();
  UpdateClipboardWatch();
  NotifyChanged();
}

// Sending ----------------------------------------------------------------------

// static
bool PalmSendService::CanSendUrl(const GURL& url) {
  return url.is_valid() && url.SchemeIsHTTPOrHTTPS();
}

void PalmSendService::SendLink(const std::string& peer_id,
                               const GURL& url,
                               const std::u16string& title) {
  if (!engine_ || !CanSendUrl(url)) {
    return;
  }
  const GURL clean = WithoutCredentials(url);
  HistoryEntry entry;
  entry.kind = "link";
  entry.url = clean.spec();
  entry.transfer.peer_id = peer_id;
  entry.transfer.name = base::UTF16ToUTF8(title);
  const int id = AddHistory(std::move(entry));
  engine_.AsyncCall(&Engine::SendLink)
      .WithArgs(peer_id, clean.spec(), base::UTF16ToUTF8(title),
                base::BindPostTaskToCurrentDefault(
                    base::BindOnce(&PalmSendService::OnSent,
                                   weak_factory_.GetWeakPtr(), peer_id, id)));
}

void PalmSendService::SendText(const std::string& peer_id,
                               const std::u16string& text) {
  const std::string utf8 = base::UTF16ToUTF8(text);
  if (!engine_ || utf8.empty() || utf8.size() > kMaxTextBytes) {
    return;
  }
  HistoryEntry entry;
  entry.kind = "text";
  entry.transfer.peer_id = peer_id;
  const int id = AddHistory(std::move(entry));
  engine_.AsyncCall(&Engine::SendText)
      .WithArgs(peer_id, utf8, /*live=*/false,
                base::BindPostTaskToCurrentDefault(
                    base::BindOnce(&PalmSendService::OnSent,
                                   weak_factory_.GetWeakPtr(), peer_id, id)));
}

void PalmSendService::SendClipboard(const std::string& peer_id) {
  // An explicit request, so confidential text is sent as well.
  ui::Clipboard::GetForCurrentThread()->ReadText(
      ui::ClipboardBuffer::kCopyPaste, std::nullopt,
      base::BindOnce(
          [](base::WeakPtr<PalmSendService> self, std::string peer_id,
             std::u16string text) {
            if (!self) {
              return;
            }
            if (text.empty()) {
              platform::ShowInfo(GetString(Str::kClipboardEmpty),
                                 std::u16string());
              return;
            }
            self->SendText(peer_id, text);
          },
          weak_factory_.GetWeakPtr(), peer_id));
}

void PalmSendService::OnSent(std::string peer_id,
                             int history_id,
                             SendStatus status) {
  if (HistoryEntry* entry = FindHistory(history_id)) {
    entry->transfer.state = status == SendStatus::kOk ? TransferState::kDone
                            : status == SendStatus::kBlocked
                                ? TransferState::kRejected
                                : TransferState::kFailed;
    if (status == SendStatus::kUnpaired) {
      entry->transfer.error = "unpaired";
    } else if (status == SendStatus::kUnreachable) {
      entry->transfer.error = "unreachable";
    } else if (status == SendStatus::kBlocked) {
      entry->transfer.error = "blocked";
    }
  }
  if (status == SendStatus::kUnreachable) {
    last_contact_.erase(peer_id);
  }
  if (status != SendStatus::kOk) {
    platform::ShowInfo(GetString(status == SendStatus::kBlocked
                                     ? Str::kNotifySendBlocked
                                     : Str::kNotifySendFailed,
                                 DeviceName(peer_id)),
                       std::u16string());
  }
  NotifyChanged();
}

void PalmSendService::SendFiles(const std::string& peer_id,
                                std::vector<OutgoingFile> files) {
  if (!engine_ || files.empty()) {
    return;
  }
  HistoryEntry entry;
  entry.kind = "files";
  entry.transfer.peer_id = peer_id;
  entry.transfer.name = files.front().name;
  entry.transfer.file_count = static_cast<int>(files.size());
  const int id = AddHistory(std::move(entry));
  engine_.AsyncCall(&Engine::SendFiles)
      .WithArgs(id, peer_id, std::move(files));
  ApplyState();
}

void PalmSendService::SendPaths(const std::string& peer_id,
                                const std::vector<base::FilePath>& paths) {
  std::vector<OutgoingFile> files;
  for (const auto& path : paths) {
    OutgoingFile file;
    file.path = path;
#if BUILDFLAG(IS_ANDROID)
    if (path.IsContentUri()) {
      std::u16string name;
      base::MaybeGetFileDisplayName(path, &name);
      file.name = base::UTF16ToUTF8(name);
      file.mime = base::GetContentUriMimeType(path);
    }
#endif
    if (file.name.empty()) {
      file.name = path.BaseName().AsUTF8Unsafe();
    }
    if (file.mime.empty()) {
      net::GetMimeTypeFromFile(path, &file.mime);
    }
    files.push_back(std::move(file));
  }
  SendFiles(peer_id, std::move(files));
}

void PalmSendService::GetRemoteTabs(const std::string& peer_id,
                                    TabsCallback callback) {
  if (!engine_) {
    std::move(callback).Run(SendStatus::kUnreachable, {});
    return;
  }
  engine_.AsyncCall(&Engine::GetTabs)
      .WithArgs(peer_id,
                base::BindPostTaskToCurrentDefault(base::BindOnce(
                    &PalmSendService::OnRemoteTabs, weak_factory_.GetWeakPtr(),
                    peer_id, std::move(callback))));
}

void PalmSendService::OnRemoteTabs(std::string peer_id,
                                   TabsCallback callback,
                                   SendStatus status,
                                   std::vector<OpenTab> tabs) {
  if (status == SendStatus::kUnreachable) {
    last_contact_.erase(peer_id);
    NotifyChanged();
  }
  std::erase_if(tabs,
                [](const OpenTab& tab) { return !CanSendUrl(GURL(tab.url)); });
  std::move(callback).Run(status, std::move(tabs));
}

void PalmSendService::OnTabsRequest(
    const std::string& peer_id,
    base::OnceCallback<void(std::optional<std::vector<OpenTab>>)> callback) {
  auto it = peers_.find(peer_id);
  if (it == peers_.end() || !it->second.tabs) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  auto tabs = platform::GetOpenTabs(
      g_browser_process->local_state()->GetBoolean(kPrefIncognitoTabs));
  if (tabs) {
    std::erase_if(*tabs, [](OpenTab& tab) {
      const GURL url(tab.url);
      if (!CanSendUrl(url)) {
        return true;
      }
      tab.url = WithoutCredentials(url).spec();
      return false;
    });
  }
  std::move(callback).Run(std::move(tabs));
}

void PalmSendService::SetPendingFiles(std::vector<base::FilePath> paths) {
  pending_files_ = std::move(paths);
  NotifyChanged();
}

void PalmSendService::SendPendingFiles(const std::string& peer_id) {
  SendPaths(peer_id, std::exchange(pending_files_, {}));
}

void PalmSendService::SetSourcePage(const GURL& url,
                                    const std::u16string& title) {
  source_url_ = CanSendUrl(url) ? url : GURL();
  source_title_ = title;
  NotifyChanged();
}

// Receiving --------------------------------------------------------------------

void PalmSendService::OnTransfer(const Transfer& transfer) {
  HistoryEntry* entry = FindHistory(transfer.id);
  if (!entry) {
    if (transfer.finished() && !transfer.incoming) {
      return;  // Cleared from the list.
    }
    HistoryEntry added;
    added.kind = "files";
    added.transfer = transfer;
    history_.insert(history_.begin(), std::move(added));
    entry = &history_.front();
  }
  entry->transfer = transfer;
  if (transfer.state != TransferState::kWaiting &&
      requests_.erase(transfer.id)) {
    platform::HideRequest(transfer.id);
  }
  if (transfer.finished()) {
    const std::u16string files =
        DescribeFiles(transfer.name, transfer.file_count);
    if (transfer.state == TransferState::kDone) {
      platform::ShowInfo(GetString(transfer.incoming ? Str::kNotifyReceived
                                                     : Str::kNotifySent,
                                   DeviceName(transfer.peer_id)),
                         files);
    } else if (!transfer.incoming &&
               transfer.state != TransferState::kCanceled) {
      platform::ShowInfo(GetString(transfer.error == "blocked"
                                       ? Str::kNotifySendBlocked
                                       : Str::kNotifySendFailed,
                                   DeviceName(transfer.peer_id)),
                         files);
    }
    ApplyState();
    return;
  }
  NotifyChanged();
}

void PalmSendService::OnIncomingFiles(const Transfer& transfer) {
  auto it = peers_.find(transfer.peer_id);
  if (it == peers_.end()) {
    engine_.AsyncCall(&Engine::Cancel).WithArgs(transfer.id);
    return;
  }
  OnTransfer(transfer);
  if (it->second.files == Rule::kAuto) {
    AnswerRequest(transfer.id, true);
    return;
  }
  Request request;
  request.peer_id = transfer.peer_id;
  request.title = transfer.name;
  request.file_count = transfer.file_count;
  request.bytes = transfer.total_bytes;
  requests_[transfer.id] = std::move(request);
  platform::ShowRequest(
      transfer.id, GetString(Str::kNotifyFiles, DeviceName(transfer.peer_id)),
      DescribeFiles(transfer.name, transfer.file_count), GURL());
  NotifyChanged();
}

void PalmSendService::OnLink(const std::string& peer_id,
                             const std::string& url_string,
                             const std::string& title) {
  auto it = peers_.find(peer_id);
  const GURL url(url_string);
  // Another device must never get to open chrome:, file: or javascript: URLs.
  if (it == peers_.end() || !CanSendUrl(url)) {
    return;
  }
  HistoryEntry entry;
  entry.kind = "link";
  entry.url = url.spec();
  entry.transfer.peer_id = peer_id;
  entry.transfer.incoming = true;
  entry.transfer.name = title;
  entry.transfer.state = TransferState::kDone;
  const int id = AddHistory(std::move(entry));
  if (it->second.links == Rule::kAuto && platform::CanOpenUrl()) {
    platform::OpenUrl(url);
    return;
  }
  Request request;
  request.peer_id = peer_id;
  request.is_link = true;
  request.url = url;
  request.title = title;
  requests_[id] = std::move(request);
  platform::ShowRequest(id, GetString(Str::kNotifyLink, DeviceName(peer_id)),
                        base::UTF8ToUTF16(title.empty() ? url.spec()
                                                        : title + "\n" +
                                                              url.spec()),
                        url);
  NotifyChanged();
}

void PalmSendService::OnText(const std::string& peer_id,
                             const std::string& text,
                             bool live) {
  if (!peers_.contains(peer_id)) {
    return;
  }
  received_text_ = base::UTF8ToUTF16(text);
  // Newer than anything copied here.
  live_text_.clear();
  {
    ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
    writer.WriteText(received_text_);
  }
  if (live) {
    return;
  }
  HistoryEntry entry;
  entry.kind = "text";
  entry.transfer.peer_id = peer_id;
  entry.transfer.incoming = true;
  entry.transfer.state = TransferState::kDone;
  AddHistory(std::move(entry));
  platform::ShowInfo(GetString(Str::kNotifyText, DeviceName(peer_id)),
                     std::u16string());
}

void PalmSendService::AnswerRequest(int id, bool accept) {
  auto request = requests_.find(id);
  if (request != requests_.end() && request->second.is_link) {
    const GURL url = request->second.url;
    requests_.erase(request);
    platform::HideRequest(id);
    if (accept) {
      platform::OpenUrl(url);
    }
    NotifyChanged();
    return;
  }
  HistoryEntry* entry = FindHistory(id);
  if (!entry || !engine_ || entry->transfer.state != TransferState::kWaiting ||
      !entry->transfer.incoming) {
    return;
  }
  if (requests_.erase(id)) {
    platform::HideRequest(id);
  }
  if (accept) {
    auto peer = peers_.find(entry->transfer.peer_id);
    base::FilePath directory;
    if (peer != peers_.end()) {
      directory = peer->second.directory;
    }
    if (directory.empty()) {
      directory = platform::GetDefaultDirectory();
    }
    engine_.AsyncCall(&Engine::Accept).WithArgs(id, directory);
  } else {
    engine_.AsyncCall(&Engine::Cancel).WithArgs(id);
  }
  NotifyChanged();
}

void PalmSendService::CancelTransfer(int id) {
  if (engine_) {
    engine_.AsyncCall(&Engine::Cancel).WithArgs(id);
  }
}

void PalmSendService::OpenReceived(int id, bool show_in_folder) {
  const HistoryEntry* entry = FindHistory(id);
  if (!entry || !entry->transfer.incoming ||
      entry->transfer.state != TransferState::kDone) {
    return;
  }
  if (entry->kind == "link") {
    platform::OpenUrl(GURL(entry->url));
  } else if (!entry->transfer.path.empty()) {
    if (show_in_folder) {
      platform::ShowInFolder(entry->transfer.path);
    } else {
      platform::OpenFile(entry->transfer.path, entry->transfer.mime);
    }
  }
}

void PalmSendService::ClearHistory() {
  std::erase_if(history_, [](const HistoryEntry& entry) {
    return entry.transfer.finished();
  });
  NotifyChanged();
}

int PalmSendService::AddHistory(HistoryEntry entry) {
  const int id = next_id_++;
  entry.transfer.id = id;
  entry.transfer.time = base::Time::Now();
  history_.insert(history_.begin(), std::move(entry));
  while (history_.size() > kMaxHistory &&
         history_.back().transfer.finished()) {
    history_.pop_back();
  }
  NotifyChanged();
  return id;
}

PalmSendService::HistoryEntry* PalmSendService::FindHistory(int id) {
  auto it = std::ranges::find(
      history_, id, [](const HistoryEntry& e) { return e.transfer.id; });
  return it == history_.end() ? nullptr : &*it;
}

bool PalmSendService::HasActiveTransfer() const {
  return std::ranges::any_of(history_, [](const HistoryEntry& entry) {
    return !entry.transfer.finished();
  });
}

// Live Clipboard ---------------------------------------------------------------

void PalmSendService::UpdateClipboardWatch() {
#if !BUILDFLAG(IS_ANDROID)
  // Polling a sequence number is cheap, and works the same everywhere,
  // including for text copied in other applications.
  const bool wanted = running_ && live_clipboard() && !peers_.empty();
  if (wanted && !clipboard_timer_.IsRunning()) {
    clipboard_sequence_ = ui::Clipboard::GetForCurrentThread()
                              ->GetSequenceNumber(
                                  ui::ClipboardBuffer::kCopyPaste);
    clipboard_timer_.Start(FROM_HERE, kClipboardPoll, this,
                           &PalmSendService::PollClipboard);
  } else if (!wanted) {
    clipboard_timer_.Stop();
  }
#endif
}

void PalmSendService::PollClipboard() {
  ui::Clipboard* clipboard = ui::Clipboard::GetForCurrentThread();
  const auto& sequence =
      clipboard->GetSequenceNumber(ui::ClipboardBuffer::kCopyPaste);
  if (clipboard_sequence_ == sequence) {
    return;
  }
  clipboard_sequence_ = sequence;
  // Passwords copied from a password manager stay on this device.
  if (clipboard->IsMarkedByOriginatorAsConfidential()) {
    return;
  }
  clipboard->ReadText(ui::ClipboardBuffer::kCopyPaste, std::nullopt,
                      base::BindOnce(&PalmSendService::OnClipboardRead,
                                     weak_factory_.GetWeakPtr()));
}

void PalmSendService::OnLocalClipboardText(const std::u16string& text) {
  OnClipboardRead(text);
}

void PalmSendService::OnClipboardRead(std::u16string text) {
  if (!live_clipboard() || text.empty() || text == received_text_ ||
      text == live_text_) {
    return;
  }
  received_text_.clear();
  live_text_ = std::move(text);
  live_text_time_ = base::TimeTicks::Now();
  live_sent_to_.clear();
  ++live_generation_;
  SendLiveText();
}

void PalmSendService::SendLiveText() {
  if (!engine_ || !live_clipboard() || live_text_.empty()) {
    return;
  }
  const std::string text = base::UTF16ToUTF8(live_text_);
  if (base::TimeTicks::Now() - live_text_time_ > kLiveTextLifetime ||
      text.size() > kMaxTextBytes) {
    live_text_.clear();
    return;
  }
  for (const auto& [id, device] : peers_) {
    if (IsOnline(id) && live_sent_to_.insert(id).second) {
      engine_.AsyncCall(&Engine::SendText)
          .WithArgs(id, text, /*live=*/true,
                    base::BindPostTaskToCurrentDefault(base::BindOnce(
                        &PalmSendService::OnLiveTextSent,
                        weak_factory_.GetWeakPtr(), id, live_generation_)));
    }
  }
}

void PalmSendService::OnLiveTextSent(std::string peer_id,
                                     uint64_t generation,
                                     SendStatus status) {
  // Tried again when the device is next discovered.
  if (generation == live_generation_ && (status == SendStatus::kUnreachable ||
                                         status == SendStatus::kFailed)) {
    live_sent_to_.erase(peer_id);
  }
}

// State ------------------------------------------------------------------------

void PalmSendService::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void PalmSendService::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

void PalmSendService::NotifyChanged() {
  // Coalesces bursts.
  if (!changed_timer_.IsRunning()) {
    changed_timer_.Start(FROM_HERE, base::Milliseconds(30), this,
                         &PalmSendService::FlushChanged);
  }
}

void PalmSendService::FlushChanged() {
  const PrefService* prefs = g_browser_process->local_state();
  const Summary summary = GetSummary();
  platform::Status status;
  status.enabled = prefs->GetBoolean(kPrefEnabled);
  status.running = running_;
  status.background = prefs->GetBoolean(kPrefBackground);
  status.transferring = summary.active;
  if (summary.progress >= 0) {
    status.progress = static_cast<int>(summary.progress * 100);
  }
  for (const auto& entry : history_) {
    if (!entry.transfer.finished()) {
      status.transfer_name = entry.transfer.name;
      break;
    }
  }
  platform::UpdateStatus(status);
  observers_.Notify(&Observer::OnPalmSendChanged);
}

bool PalmSendService::IsOnline(const std::string& peer_id) const {
  if (std::ranges::contains(nearby_, peer_id, &NearbyDevice::id)) {
    return true;
  }
  auto it = last_contact_.find(peer_id);
  return it != last_contact_.end() &&
         base::TimeTicks::Now() - it->second < kContactLifetime;
}

void PalmSendService::MarkContact(const std::string& peer_id) {
  last_contact_[peer_id] = base::TimeTicks::Now();
  contact_timer_.Start(FROM_HERE, kContactLifetime + base::Seconds(1), this,
                       &PalmSendService::NotifyChanged);
}

std::u16string PalmSendService::DeviceName(const std::string& peer_id) const {
  auto it = peers_.find(peer_id);
  return it == peers_.end() ? u"PalmSend"
                            : base::UTF8ToUTF16(it->second.peer.name);
}

std::vector<PalmSendService::Target> PalmSendService::GetTargets() const {
  std::vector<Target> targets;
  for (const auto& [id, device] : peers_) {
    targets.push_back(
        {id, device.peer.name, device.peer.kind, IsOnline(id)});
  }
  std::ranges::sort(targets, [](const Target& a, const Target& b) {
    return a.online != b.online ? a.online : a.name < b.name;
  });
  return targets;
}

PalmSendService::Summary PalmSendService::GetSummary() const {
  Summary summary;
  std::vector<std::u16string> names;
  for (const auto& device : nearby_) {
    if (peers_.contains(device.id)) {
      summary.paired_online = true;
    } else {
      summary.stranger_nearby = true;
    }
    names.push_back(base::UTF8ToUTF16(device.name));
  }
  summary.nearby_names = base::JoinString(names, u", ");
  int64_t total = 0;
  int64_t done = 0;
  bool unknown = false;
  for (const auto& entry : history_) {
    const Transfer& transfer = entry.transfer;
    if (entry.kind != "files" || transfer.finished() ||
        requests_.contains(transfer.id)) {
      continue;
    }
    summary.active = true;
    unknown |= transfer.total_bytes < 0;
    total += std::max<int64_t>(transfer.total_bytes, 0);
    done += transfer.done_bytes;
  }
  if (summary.active && !unknown && total > 0) {
    summary.progress =
        std::min(1.0, static_cast<double>(done) / static_cast<double>(total));
  }
  summary.needs_attention = !requests_.empty() || !pending_files_.empty();
  return summary;
}

base::DictValue PalmSendService::GetState() const {
  const PrefService* prefs = g_browser_process->local_state();
  const LocalDevice me = GetLocalDevice();
  base::DictValue state;
  state.Set("lang", g_browser_process->GetApplicationLocale());
  state.Set("name", me.name);
  state.Set("kind", me.kind);
  state.Set("enabled", prefs->GetBoolean(kPrefEnabled));
  state.Set("live", prefs->GetBoolean(kPrefLive));
  state.Set("background", prefs->GetBoolean(kPrefBackground));
  state.Set("incognitoTabs", prefs->GetBoolean(kPrefIncognitoTabs));
  state.Set("android", !!BUILDFLAG(IS_ANDROID));

  base::ListValue nearby;
  for (const auto& device : nearby_) {
    if (!peers_.contains(device.id)) {
      nearby.Append(base::DictValue()
                        .Set("id", device.id)
                        .Set("name", device.name)
                        .Set("kind", device.kind));
    }
  }
  state.Set("nearby", std::move(nearby));

  base::ListValue peers;
  for (const auto& target : GetTargets()) {
    const PairedDevice& device = peers_.at(target.id);
    peers.Append(base::DictValue()
                     .Set("id", target.id)
                     .Set("name", target.name)
                     .Set("kind", target.kind)
                     .Set("online", target.online)
                     .Set("files", RuleToString(device.files))
                     .Set("links", RuleToString(device.links))
                     .Set("clipboard", device.clipboard)
                     .Set("tabs", device.tabs)
                     .Set("dir", device.directory.AsUTF8Unsafe()));
  }
  state.Set("peers", std::move(peers));

  base::ListValue requests;
  for (const auto& [id, request] : requests_) {
    requests.Append(
        base::DictValue()
            .Set("id", id)
            .Set("peer", base::UTF16ToUTF8(DeviceName(request.peer_id)))
            .Set("link", request.is_link)
            .Set("url", request.url.is_valid() ? request.url.spec() : "")
            .Set("title", request.title)
            .Set("count", request.file_count)
            .Set("bytes", static_cast<double>(request.bytes)));
  }
  state.Set("requests", std::move(requests));

  base::ListValue transfers;
  for (const auto& entry : history_) {
    const Transfer& transfer = entry.transfer;
    if (requests_.contains(transfer.id)) {
      continue;
    }
    transfers.Append(
        base::DictValue()
            .Set("id", transfer.id)
            .Set("kind", entry.kind)
            .Set("peer", base::UTF16ToUTF8(DeviceName(transfer.peer_id)))
            .Set("incoming", transfer.incoming)
            .Set("state", StateToString(transfer.state))
            .Set("error", transfer.error)
            .Set("name", transfer.name)
            .Set("url", entry.url)
            .Set("count", transfer.file_count)
            .Set("total", static_cast<double>(transfer.total_bytes))
            .Set("done", static_cast<double>(transfer.done_bytes))
            .Set("time", transfer.time.InMillisecondsFSinceUnixEpoch()));
  }
  state.Set("transfers", std::move(transfers));

  base::ListValue pending;
  for (const auto& path : pending_files_) {
    pending.Append(path.BaseName().AsUTF8Unsafe());
  }
  state.Set("pending", std::move(pending));

  if (source_url_.is_valid()) {
    state.Set("page", base::DictValue()
                          .Set("url", source_url_.spec())
                          .Set("title", source_title_));
  }

  if (offer_) {
    base::DictValue offer;
    offer.Set("pin", offer_->pin);
    offer.Set("expires", offer_->expires.InMillisecondsFSinceUnixEpoch());
    const auto code = qr_code_generator::GenerateCode(
        base::as_byte_span(BuildQr(me, *offer_)));
    if (code.has_value()) {
      std::string modules;
      for (const uint8_t module : code->data) {
        modules.push_back(module & 1 ? '1' : '0');
      }
      offer.Set("qr", modules);
      offer.Set("size", code->qr_size);
    }
    state.Set("pairing", std::move(offer));
  }
  return state;
}

}  // namespace palmsend
