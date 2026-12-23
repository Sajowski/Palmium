// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/palmsend/engine.h"

#include <algorithm>
#include <utility>

#include "base/base64.h"
#include "base/check.h"
#include "base/files/file.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "components/palmsend/crypto.h"
#include "components/palmsend/secure_channel.h"
#include "net/base/address_list.h"
#include "net/base/net_errors.h"
#include "net/log/net_log_source.h"
#include "net/socket/tcp_client_socket.h"
#include "net/socket/tcp_server_socket.h"

// The protocol
// ------------
// Every operation uses its own TCP connection carrying length prefixed frames.
//
// Session between paired devices:
//   C: {t:"sess", v, id, to, e, m}    ephemeral key, MAC with the pairing key
//   S: {e, m}                         ephemeral key, MAC with the session key
//   -- everything below is AES-256-GCM encrypted --
//   C: {t:"link"|"text"|"unpair"|"files", n, k, p, ...}
//   S: {ok:true} or {r:<reason>}
// For files, {ok:true} is followed by, per file, data frames and {t:"eof"}, and
// at the very end the receiver confirms with another {ok:true}.
//
// Pairing (SPAKE2, see PairingExchange):
//   C: {t:"pair", v, id, to, n, k, p, qr, s}
//   S: {s, n, k} or {r}
//   C: {c}                            key confirmation
//   S: {c} or {r}

namespace palmsend {

namespace {

constexpr base::TimeDelta kConnectTimeout = base::Seconds(4);
constexpr base::TimeDelta kHandshakeTimeout = base::Seconds(10);
constexpr base::TimeDelta kDataTimeout = base::Seconds(60);
constexpr base::TimeDelta kApprovalTimeout = base::Minutes(10);
constexpr base::TimeDelta kProgressInterval = base::Milliseconds(200);
constexpr base::TimeDelta kOfferLifetime = base::Minutes(5);
constexpr size_t kMaxSessions = 64;
// A 6 digit PIN is replaced after this many wrong guesses...
constexpr int kTriesPerPin = 5;
// ...and pairing stops altogether after this many.
constexpr int kMaxTries = 15;

// Refusal reasons.
constexpr char kReasonBlocked[] = "blocked";
constexpr char kReasonUnpaired[] = "unpaired";
constexpr char kReasonUnavailable[] = "unavailable";
constexpr char kReasonRejected[] = "rejected";
constexpr char kReasonNotPairing[] = "notpairing";
constexpr char kReasonCode[] = "code";
constexpr char kReasonLocked[] = "locked";

// Transfer errors.
constexpr char kErrorUnreachable[] = "unreachable";
constexpr char kErrorConnection[] = "connection";
constexpr char kErrorRead[] = "read";
constexpr char kErrorDisk[] = "disk";

std::string Encode(base::span<const uint8_t> bytes) {
  return base::Base64Encode(bytes);
}

std::vector<uint8_t> DecodeField(const base::DictValue& dict,
                                 std::string_view field) {
  const std::string* value = dict.FindString(field);
  return value ? base::Base64Decode(*value).value_or(std::vector<uint8_t>())
               : std::vector<uint8_t>();
}

std::optional<Key> DecodeKey(const base::DictValue& dict,
                             std::string_view field) {
  const auto bytes = DecodeField(dict, field);
  Key key;
  if (bytes.size() != key.size()) {
    return std::nullopt;
  }
  std::ranges::copy(bytes, key.begin());
  return key;
}

std::string GetString(const base::DictValue& dict, std::string_view field) {
  const std::string* value = dict.FindString(field);
  return value ? *value : std::string();
}

std::string GetName(const base::DictValue& dict) {
  std::string name;
  base::TruncateUTF8ToByteSize(GetString(dict, "n"), 64, &name);
  return name;
}

bool IsLocalAddress(const net::IPAddress& address) {
  if (!address.IsPubliclyRoutable()) {
    return true;
  }
  // Some private networks use public addresses.
  return std::ranges::any_of(
      Discovery::GetInterfaces(), [&](const net::NetworkInterface& i) {
        return net::IPAddressMatchesPrefix(address, i.address,
                                           i.prefix_length);
      });
}

base::DictValue Refusal(const char* reason) {
  return base::DictValue().Set("r", reason);
}

}  // namespace

Engine::Callbacks::Callbacks() = default;
Engine::Callbacks::Callbacks(Callbacks&&) = default;
Engine::Callbacks& Engine::Callbacks::operator=(Callbacks&&) = default;
Engine::Callbacks::~Callbacks() = default;

// Sessions ---------------------------------------------------------------------

// One connection's worth of work. Owned by the engine; Finish() destroys it.
class Engine::Session {
 public:
  explicit Session(Engine* engine) : engine_(engine) {}
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  virtual ~Session() = default;

  virtual int transfer_id() const { return 0; }
  virtual void Accept(const base::FilePath& directory) {}
  virtual void Cancel() {}

 protected:
  void Finish() {
    if (!finished_) {
      finished_ = true;
      engine_->RemoveSession(this);
    }
  }

  // Adds who we are and where to reach us.
  void AddDeviceInfo(base::DictValue& message) {
    message.Set("n", engine_->device_.name);
    message.Set("k", engine_->device_.kind);
    message.Set("p", engine_->tcp_port_);
  }

  // Reports `transfer`, at most every kProgressInterval while it's just
  // progress.
  void ReportTransfer(const Transfer& transfer, bool force) {
    const auto now = base::TimeTicks::Now();
    if (!force && now - last_report_ < kProgressInterval) {
      return;
    }
    last_report_ = now;
    engine_->callbacks_.on_transfer.Run(transfer);
  }

  const raw_ptr<Engine> engine_;
  bool finished_ = false;

 private:
  base::TimeTicks last_report_;
};

// Tries addresses one after the other.
class Engine::Connector {
 public:
  using ConnectedCallback =
      base::OnceCallback<void(std::unique_ptr<net::StreamSocket>,
                              const net::IPEndPoint&)>;

  void Start(std::vector<net::IPEndPoint> endpoints,
             ConnectedCallback callback) {
    endpoints_ = std::move(endpoints);
    next_ = 0;
    callback_ = std::move(callback);
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&Connector::TryNext, weak_factory_.GetWeakPtr()));
  }

  // Goes on with the remaining addresses.
  void Continue(ConnectedCallback callback) {
    Start(std::vector(endpoints_.begin() + next_, endpoints_.end()),
          std::move(callback));
  }

  bool has_more() const { return next_ < endpoints_.size(); }

 private:
  void TryNext() {
    timer_.Stop();
    socket_.reset();
    if (next_ >= endpoints_.size()) {
      std::move(callback_).Run(nullptr, net::IPEndPoint());
      return;
    }
    const net::IPEndPoint endpoint = endpoints_[next_++];
    if (!IsLocalAddress(endpoint.address())) {
      TryNext();
      return;
    }
    socket_ = std::make_unique<net::TCPClientSocket>(
        net::AddressList(endpoint), nullptr, nullptr, nullptr,
        net::NetLogSource(), net::handles::kInvalidNetworkHandle);
    timer_.Start(FROM_HERE, kConnectTimeout, this, &Connector::TryNext);
    // Destroying the socket drops the callback.
    const int result = socket_->Connect(
        base::BindOnce(&Connector::OnConnected, base::Unretained(this)));
    if (result != net::ERR_IO_PENDING) {
      OnConnected(result);
    }
  }

  void OnConnected(int result) {
    if (result != net::OK) {
      TryNext();
      return;
    }
    timer_.Stop();
    socket_->SetNoDelay(true);
    const net::IPEndPoint endpoint = endpoints_[next_ - 1];
    std::move(callback_).Run(std::move(socket_), endpoint);
  }

  std::vector<net::IPEndPoint> endpoints_;
  size_t next_ = 0;
  ConnectedCallback callback_;
  std::unique_ptr<net::TCPClientSocket> socket_;
  base::OneShotTimer timer_;
  base::WeakPtrFactory<Connector> weak_factory_{this};
};

// Connects to a paired device and performs the session handshake.
class Engine::OutgoingSession : public Session {
 public:
  OutgoingSession(Engine* engine, const Peer& peer)
      : Session(engine), peer_(peer) {}

  void Start() {
    connector_.Start(engine_->EndpointsFor(peer_),
                     base::BindOnce(&OutgoingSession::OnConnected,
                                    base::Unretained(this)));
  }

 protected:
  virtual void OnReady() = 0;
  virtual void OnFailed(SendStatus status) = 0;

  const Peer peer_;
  std::unique_ptr<SecureChannel> channel_;

 private:
  void OnConnected(std::unique_ptr<net::StreamSocket> socket,
                   const net::IPEndPoint& endpoint) {
    if (!socket) {
      OnFailed(failure_.value_or(SendStatus::kUnreachable));
      return;
    }
    channel_ = std::make_unique<SecureChannel>(std::move(socket), endpoint);
    handshake_ = std::make_unique<SessionHandshake>();
    const std::string& my_id = engine_->device_.id;
    base::DictValue hello;
    hello.Set("t", "sess");
    hello.Set("v", kProtocolVersion);
    hello.Set("id", my_id);
    hello.Set("to", peer_.id);
    hello.Set("e", Encode(handshake_->public_key()));
    hello.Set("m", Encode(SessionHandshake::ClientMac(
                       peer_.key, my_id, peer_.id, handshake_->public_key())));
    channel_->SendJson(hello, base::BindOnce(&OutgoingSession::OnHelloSent,
                                             base::Unretained(this)));
  }

  // Announcements aren't authenticated, so an address may belong to something
  // else, and so may a refusal. Only a completed handshake counts.
  void TryNextAddress(SendStatus status) {
    if (failure_ != SendStatus::kUnpaired) {
      failure_ = status;
    }
    if (!connector_.has_more()) {
      OnFailed(*failure_);
      return;
    }
    // This runs in the channel's callback.
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(
        FROM_HERE, std::move(channel_));
    connector_.Continue(base::BindOnce(&OutgoingSession::OnConnected,
                                       base::Unretained(this)));
  }

  void OnHelloSent(bool ok) {
    if (!ok) {
      TryNextAddress(SendStatus::kFailed);
      return;
    }
    channel_->Read(connector_.has_more() ? kConnectTimeout : kHandshakeTimeout,
                   base::BindOnce(&OutgoingSession::OnHelloReply,
                                  base::Unretained(this)));
  }

  void OnHelloReply(std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json) {
      TryNextAddress(SendStatus::kFailed);
      return;
    }
    if (GetString(*frame->json, "r") == kReasonUnpaired) {
      TryNextAddress(SendStatus::kUnpaired);
      return;
    }
    const auto server_public = DecodeKey(*frame->json, "e");
    const auto server_mac = DecodeKey(*frame->json, "m");
    if (!server_public || !server_mac) {
      TryNextAddress(SendStatus::kFailed);
      return;
    }
    const auto keys = handshake_->Derive(
        peer_.key, engine_->device_.id, peer_.id, handshake_->public_key(),
        *server_public, /*is_client=*/true);
    if (!keys || !ConstantTimeEqual(keys->server_mac, *server_mac)) {
      TryNextAddress(SendStatus::kFailed);
      return;
    }
    channel_->Secure(keys->client_to_server, keys->server_to_client);
    engine_->callbacks_.on_peer_seen.Run(peer_.id, std::string(),
                                         std::string(), channel_->peer());
    OnReady();
  }

  Connector connector_;
  std::unique_ptr<SessionHandshake> handshake_;
  std::optional<SendStatus> failure_;
};

// Sends a single message and waits for the acknowledgement.
class Engine::MessageSession : public OutgoingSession {
 public:
  MessageSession(Engine* engine,
                 const Peer& peer,
                 base::DictValue message,
                 ReplyCallback callback)
      : OutgoingSession(engine, peer),
        message_(std::move(message)),
        callback_(std::move(callback)) {}

  // Also when the engine is stopped, so that callers never wait forever.
  ~MessageSession() override {
    if (callback_) {
      std::move(callback_).Run(SendStatus::kFailed, base::DictValue());
    }
  }

 private:
  void OnReady() override {
    AddDeviceInfo(message_);
    channel_->SendJson(message_, base::BindOnce(&MessageSession::OnSent,
                                                base::Unretained(this)));
  }

  void OnSent(bool ok) {
    if (!ok) {
      Complete(SendStatus::kFailed);
      return;
    }
    channel_->Read(kHandshakeTimeout, base::BindOnce(&MessageSession::OnReply,
                                                     base::Unretained(this)));
  }

  void OnReply(std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json) {
      Complete(SendStatus::kFailed);
    } else if (frame->json->FindBool("ok").value_or(false)) {
      Complete(SendStatus::kOk, std::move(*frame->json));
    } else {
      Complete(GetString(*frame->json, "r") == kReasonUnavailable
                   ? SendStatus::kUnavailable
                   : SendStatus::kBlocked);
    }
  }

  void OnFailed(SendStatus status) override { Complete(status); }

  void Complete(SendStatus status, base::DictValue reply = {}) {
    if (callback_) {
      std::move(callback_).Run(status, std::move(reply));
    }
    Finish();
  }

  base::DictValue message_;
  ReplyCallback callback_;
};

// Streams files, holding a single chunk in memory at any time.
class Engine::SendFilesSession : public OutgoingSession {
 public:
  SendFilesSession(Engine* engine,
                   const Peer& peer,
                   int id,
                   std::vector<OutgoingFile> files)
      : OutgoingSession(engine, peer), files_(std::move(files)) {
    transfer_.id = id;
    transfer_.peer_id = peer.id;
    transfer_.file_count = static_cast<int>(files_.size());
    transfer_.time = base::Time::Now();
    if (!files_.empty()) {
      transfer_.name = files_.front().name;
      transfer_.mime = files_.front().mime;
    }
  }

  // Returns false, having reported the failure, if a file can't be read.
  bool Prepare() {
    for (auto& file : files_) {
      base::File handle = Open(file);
      if (!handle.IsValid()) {
        Report(TransferState::kFailed, kErrorRead);
        return false;
      }
      base::File::Info info;
      if (handle.GetInfo(&info) && info.is_directory) {
        Report(TransferState::kFailed, kErrorRead);
        return false;
      }
      if (file.size < 0) {
        file.size = handle.GetLength();
#if BUILDFLAG(IS_ANDROID)
        // Some providers hand out pipes, which have no length.
        if (file.size == 0) {
          file.size = -1;
        }
#endif
      }
      if (file.size < 0 || transfer_.total_bytes < 0) {
        transfer_.total_bytes = -1;
      } else {
        transfer_.total_bytes += file.size;
      }
      if (file.opened) {
        file.opened->data = std::move(handle);
      }
    }
    Report(TransferState::kConnecting);
    return true;
  }

  int transfer_id() const override { return transfer_.id; }

  void Cancel() override {
    Report(TransferState::kCanceled);
    Finish();
  }

 private:
  static base::File Open(OutgoingFile& file) {
    if (file.opened) {
      return std::move(file.opened->data);
    }
    return base::File(file.path,
                      base::File::FLAG_OPEN | base::File::FLAG_READ |
                          base::File::FLAG_WIN_SEQUENTIAL_SCAN);
  }

  void Report(TransferState state, const char* error = "") {
    transfer_.state = state;
    transfer_.error = error;
    ReportTransfer(transfer_, /*force=*/true);
  }

  void Fail(const char* error) {
    Report(TransferState::kFailed, error);
    Finish();
  }

  void OnReady() override {
    base::ListValue list;
    for (const auto& file : files_) {
      list.Append(base::DictValue()
                      .Set("n", file.name)
                      .Set("s", static_cast<double>(file.size))
                      .Set("m", file.mime));
    }
    base::DictValue request;
    request.Set("t", "files");
    request.Set("files", std::move(list));
    AddDeviceInfo(request);
    Report(TransferState::kWaiting);
    channel_->SendJson(request, base::BindOnce(&SendFilesSession::OnRequestSent,
                                               base::Unretained(this)));
  }

  void OnRequestSent(bool ok) {
    if (!ok) {
      Fail(kErrorConnection);
      return;
    }
    channel_->Read(kApprovalTimeout + base::Seconds(10),
                   base::BindOnce(&SendFilesSession::OnAnswer,
                                  base::Unretained(this)));
  }

  void OnAnswer(std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json) {
      Fail(kErrorConnection);
      return;
    }
    if (!frame->json->FindBool("ok").value_or(false)) {
      Report(TransferState::kRejected,
             GetString(*frame->json, "r") == kReasonBlocked ? kReasonBlocked
                                                            : "");
      Finish();
      return;
    }
    buffer_.resize(SecureChannel::kChunkSize);
    Report(TransferState::kActive);
    NextFile();
  }

  void NextFile() {
    if (index_ == files_.size()) {
      buffer_ = std::vector<uint8_t>();
      channel_->Read(kDataTimeout,
                     base::BindOnce(&SendFilesSession::OnConfirmed,
                                    base::Unretained(this)));
      return;
    }
    current_ = Open(files_[index_]);
    if (!current_.IsValid()) {
      Fail(kErrorRead);
      return;
    }
    sent_ = 0;
    NextChunk(true);
  }

  void NextChunk(bool ok) {
    if (!ok) {
      Fail(kErrorConnection);
      return;
    }
    const int64_t size = files_[index_].size;
    size_t wanted = buffer_.size();
    if (size >= 0) {
      wanted = static_cast<size_t>(
          std::min<int64_t>(static_cast<int64_t>(wanted), size - sent_));
    }
    size_t read = 0;
    if (wanted > 0) {
      const auto result =
          current_.ReadAtCurrentPos(base::span(buffer_).first(wanted));
      // The file must not have been truncated in the meantime.
      if (!result || (*result == 0 && size >= 0)) {
        Fail(kErrorRead);
        return;
      }
      read = *result;
    }
    if (read == 0) {
      current_.Close();
      ++index_;
      channel_->SendJson(base::DictValue().Set("t", "eof"),
                         base::BindOnce(&SendFilesSession::OnFileSent,
                                        base::Unretained(this)));
      return;
    }
    sent_ += read;
    channel_->SendData(base::span(buffer_).first(read),
                       base::BindOnce(&SendFilesSession::OnChunkSent,
                                      base::Unretained(this), read));
  }

  void OnChunkSent(size_t size, bool ok) {
    if (ok) {
      transfer_.done_bytes += size;
      ReportTransfer(transfer_, /*force=*/false);
    }
    NextChunk(ok);
  }

  void OnFileSent(bool ok) {
    if (!ok) {
      Fail(kErrorConnection);
      return;
    }
    NextFile();
  }

  void OnConfirmed(std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json ||
        !frame->json->FindBool("ok").value_or(false)) {
      Fail(frame && frame->json ? kErrorDisk : kErrorConnection);
      return;
    }
    Report(TransferState::kDone);
    Finish();
  }

  void OnFailed(SendStatus status) override {
    Fail(status == SendStatus::kUnreachable ? kErrorUnreachable
         : status == SendStatus::kUnpaired  ? kReasonUnpaired
                                            : kErrorConnection);
  }

  std::vector<OutgoingFile> files_;
  Transfer transfer_;
  size_t index_ = 0;
  base::File current_;
  int64_t sent_ = 0;
  std::vector<uint8_t> buffer_;
};

// The side of pairing where the code is entered.
class Engine::PairSession : public Session {
 public:
  PairSession(Engine* engine,
              const std::string& peer_id,
              const std::string& code,
              bool is_token,
              PairCallback callback)
      : Session(engine),
        exchange_(PairingExchange::Role::kInitiator,
                  engine->device_.id,
                  peer_id),
        code_(code),
        is_token_(is_token),
        callback_(std::move(callback)) {
    peer_.id = peer_id;
  }

  ~PairSession() override {
    if (callback_) {
      std::move(callback_).Run(PairError::kUnreachable);
    }
  }

  void Start(std::vector<net::IPEndPoint> endpoints) {
    connector_.Start(
        std::move(endpoints),
        base::BindOnce(&PairSession::OnConnected, base::Unretained(this)));
  }

 private:
  void Done(PairError error) {
    std::move(callback_).Run(error);
    Finish();
  }

  void OnConnected(std::unique_ptr<net::StreamSocket> socket,
                   const net::IPEndPoint& endpoint) {
    if (!socket) {
      Done(PairError::kUnreachable);
      return;
    }
    channel_ = std::make_unique<SecureChannel>(std::move(socket), endpoint);
    peer_.last_endpoint = endpoint;
    base::DictValue hello;
    hello.Set("t", "pair");
    hello.Set("v", kProtocolVersion);
    hello.Set("id", engine_->device_.id);
    hello.Set("to", peer_.id);
    hello.Set("qr", is_token_);
    hello.Set("s", Encode(exchange_.Start(code_)));
    AddDeviceInfo(hello);
    channel_->SendJson(
        hello, base::BindOnce(&PairSession::ReadReply, base::Unretained(this),
                              &PairSession::OnExchange));
  }

  void ReadReply(void (PairSession::*handler)(const base::DictValue&),
                 bool sent) {
    if (!sent) {
      Done(PairError::kProtocol);
      return;
    }
    channel_->Read(kHandshakeTimeout,
                   base::BindOnce(&PairSession::OnReply, base::Unretained(this),
                                  handler));
  }

  void OnReply(void (PairSession::*handler)(const base::DictValue&),
               std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json) {
      Done(PairError::kProtocol);
      return;
    }
    const std::string reason = GetString(*frame->json, "r");
    if (reason == kReasonNotPairing) {
      Done(PairError::kNotPairing);
    } else if (reason == kReasonCode) {
      Done(PairError::kWrongCode);
    } else if (reason == kReasonLocked) {
      Done(PairError::kTooManyTries);
    } else if (!reason.empty()) {
      Done(PairError::kProtocol);
    } else {
      (this->*handler)(*frame->json);
    }
  }

  void OnExchange(const base::DictValue& reply) {
    if (!exchange_.Finish(DecodeField(reply, "s"))) {
      Done(PairError::kProtocol);
      return;
    }
    peer_.name = GetName(reply);
    peer_.kind = GetString(reply, "k").substr(0, 16);
    channel_->SendJson(
        base::DictValue().Set("c", Encode(exchange_.confirmation())),
        base::BindOnce(&PairSession::ReadReply, base::Unretained(this),
                       &PairSession::OnConfirmation));
  }

  void OnConfirmation(const base::DictValue& reply) {
    // Without this check, anyone answering on that address could pose as the
    // device showing the code.
    if (!exchange_.VerifyPeerConfirmation(DecodeField(reply, "c"))) {
      Done(PairError::kWrongCode);
      return;
    }
    peer_.key = exchange_.key();
    engine_->peers_[peer_.id] = peer_;
    engine_->callbacks_.on_paired.Run(peer_);
    Done(PairError::kNone);
  }

  Connector connector_;
  PairingExchange exchange_;
  const std::string code_;
  const bool is_token_;
  PairCallback callback_;
  Peer peer_;
  std::unique_ptr<SecureChannel> channel_;
};

// Whatever another device connected for.
class Engine::IncomingSession : public Session {
 public:
  IncomingSession(Engine* engine,
                  std::unique_ptr<net::StreamSocket> socket,
                  const net::IPEndPoint& from)
      : Session(engine),
        channel_(std::make_unique<SecureChannel>(std::move(socket), from)) {
    channel_->Read(kHandshakeTimeout, base::BindOnce(&IncomingSession::OnHello,
                                                     base::Unretained(this)));
  }

  int transfer_id() const override { return transfer_ ? transfer_->id : 0; }

  void Accept(const base::FilePath& directory) override {
    if (!transfer_ || transfer_->state != TransferState::kWaiting) {
      return;
    }
    directory_ = directory;
    Report(TransferState::kActive);
    channel_->SendJson(base::DictValue().Set("ok", true),
                       base::BindOnce(&IncomingSession::OnAcceptSent,
                                      base::Unretained(this)));
  }

  void Cancel() override {
    if (!transfer_ || transfer_->finished()) {
      return;
    }
    if (transfer_->state == TransferState::kWaiting) {
      Report(TransferState::kRejected);
      Refuse(kReasonRejected);
      return;
    }
    Report(TransferState::kCanceled);
    Finish();
  }

 private:
  void OnHello(std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json ||
        GetString(*frame->json, "to") != engine_->device_.id) {
      Finish();
      return;
    }
    const std::string type = GetString(*frame->json, "t");
    if (type == "sess") {
      StartSession(*frame->json);
    } else if (type == "pair") {
      StartPairing(*frame->json);
    } else {
      Finish();
    }
  }

  // Pairing, on the device which shows the code.
  void StartPairing(const base::DictValue& hello) {
    peer_.id = GetString(hello, "id");
    if (peer_.id.size() != engine_->device_.id.size() ||
        peer_.id == engine_->device_.id) {
      Finish();
      return;
    }
    if (!engine_->offer_) {
      Refuse(kReasonNotPairing);
      return;
    }
    peer_.name = GetName(hello);
    peer_.kind = GetString(hello, "k").substr(0, 16);
    SetEndpoint(hello);
    // The PIN is captured by the exchange, so one connection tests one guess.
    exchange_ = std::make_unique<PairingExchange>(
        PairingExchange::Role::kResponder, peer_.id, engine_->device_.id);
    const bool is_token = hello.FindBool("qr").value_or(false);
    const auto message = exchange_->Start(is_token ? engine_->offer_->token
                                                   : engine_->offer_->pin);
    if (!exchange_->Finish(DecodeField(hello, "s"))) {
      Finish();
      return;
    }
    base::DictValue reply;
    reply.Set("s", Encode(message));
    AddDeviceInfo(reply);
    channel_->SendJson(reply,
                       base::BindOnce(&IncomingSession::OnExchangeSent,
                                      base::Unretained(this), is_token));
  }

  void OnExchangeSent(bool is_token, bool ok) {
    if (!ok) {
      Finish();
      return;
    }
    channel_->Read(kHandshakeTimeout,
                   base::BindOnce(&IncomingSession::OnConfirmation,
                                  base::Unretained(this), is_token));
  }

  void OnConfirmation(bool is_token,
                      std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json) {
      Finish();
      return;
    }
    // Checked again: parallel connections must not get extra guesses once the
    // offer is gone.
    if (!engine_->offer_) {
      Refuse(kReasonLocked);
      return;
    }
    if (!exchange_->VerifyPeerConfirmation(DecodeField(*frame->json, "c"))) {
      const base::Time expires = engine_->offer_->expires;
      if (!is_token && ++engine_->wrong_codes_ % kTriesPerPin == 0) {
        if (engine_->wrong_codes_ >= kMaxTries) {
          engine_->StopPairing();
          Refuse(kReasonLocked);
          return;
        }
        engine_->NewPairingOffer(expires);
      }
      Refuse(kReasonCode);
      return;
    }
    peer_.key = exchange_->key();
    engine_->peers_[peer_.id] = peer_;
    engine_->callbacks_.on_paired.Run(peer_);
    engine_->StopPairing();
    channel_->SendJson(
        base::DictValue().Set("c", Encode(exchange_->confirmation())),
        base::BindOnce(&IncomingSession::OnFinalSent, base::Unretained(this)));
  }

  // Sessions of paired devices.
  void StartSession(const base::DictValue& hello) {
    const std::string id = GetString(hello, "id");
    const auto client_public = DecodeKey(hello, "e");
    const auto client_mac = DecodeKey(hello, "m");
    if (!client_public || !client_mac) {
      Finish();
      return;
    }
    auto it = engine_->peers_.find(id);
    if (it == engine_->peers_.end() ||
        !ConstantTimeEqual(
            SessionHandshake::ClientMac(it->second.key, id,
                                        engine_->device_.id, *client_public),
            *client_mac)) {
      Refuse(kReasonUnpaired);
      return;
    }
    peer_ = it->second;
    SessionHandshake handshake;
    const auto keys = handshake.Derive(
        peer_.key, id, engine_->device_.id, *client_public,
        handshake.public_key(), /*is_client=*/false);
    if (!keys) {
      Finish();
      return;
    }
    base::DictValue reply;
    reply.Set("e", Encode(handshake.public_key()));
    reply.Set("m", Encode(keys->server_mac));
    channel_->SendJson(reply, base::BindOnce(&IncomingSession::OnHelloSent,
                                             base::Unretained(this), *keys));
  }

  void OnHelloSent(SessionHandshake::Keys keys, bool ok) {
    if (!ok) {
      Finish();
      return;
    }
    channel_->Secure(keys.server_to_client, keys.client_to_server);
    channel_->Read(kHandshakeTimeout,
                   base::BindOnce(&IncomingSession::OnRequest,
                                  base::Unretained(this)));
  }

  // From here on, the peer has proven who it is.
  void OnRequest(std::optional<SecureChannel::Frame> frame) {
    if (!frame || !frame->json) {
      Finish();
      return;
    }
    const base::DictValue& request = *frame->json;
    // The rules may have changed since the connection was made.
    auto it = engine_->peers_.find(peer_.id);
    if (it == engine_->peers_.end()) {
      Finish();
      return;
    }
    peer_ = it->second;
    SetEndpoint(request);
    engine_->callbacks_.on_peer_seen.Run(peer_.id, GetName(request),
                                         GetString(request, "k").substr(0, 16),
                                         peer_.last_endpoint);

    const std::string type = GetString(request, "t");
    if (type == "link") {
      const std::string url = GetString(request, "u");
      if (!peer_.allow_links || url.empty()) {
        Refuse(kReasonBlocked);
        return;
      }
      engine_->callbacks_.on_link.Run(peer_.id, url, GetString(request, "d"));
      Acknowledge();
    } else if (type == "text") {
      const std::string text = GetString(request, "x");
      const bool live = request.FindBool("live").value_or(false);
      if (!peer_.allow_clipboard || text.empty() ||
          text.size() > kMaxTextBytes ||
          (live && !engine_->live_clipboard_)) {
        Refuse(kReasonBlocked);
        return;
      }
      engine_->callbacks_.on_text.Run(peer_.id, text, live);
      Acknowledge();
    } else if (type == "tabs") {
      if (!peer_.allow_tabs) {
        Refuse(kReasonBlocked);
        return;
      }
      engine_->callbacks_.on_tabs_request.Run(
          peer_.id, base::BindPostTaskToCurrentDefault(base::BindOnce(
                        &IncomingSession::OnTabs, weak_factory_.GetWeakPtr())));
    } else if (type == "unpair") {
      engine_->peers_.erase(peer_.id);
      engine_->callbacks_.on_unpaired.Run(peer_.id);
      Acknowledge();
    } else if (type == "files") {
      StartFiles(request);
    } else {
      Refuse(kReasonBlocked);
    }
  }

  void OnTabs(std::optional<std::vector<OpenTab>> tabs) {
    if (!tabs) {
      Refuse(kReasonUnavailable);
      return;
    }
    base::ListValue list;
    for (const OpenTab& tab : *tabs) {
      if (list.size() >= kMaxTabs) {
        break;
      }
      if (tab.url.size() > kMaxTabUrlBytes) {
        continue;
      }
      std::string title;
      base::TruncateUTF8ToByteSize(tab.title, kMaxTabTitleBytes, &title);
      list.Append(base::DictValue()
                      .Set("u", tab.url)
                      .Set("d", title)
                      .Set("p", tab.incognito));
    }
    channel_->SendJson(
        base::DictValue().Set("ok", true).Set("tabs", std::move(list)),
        base::BindOnce(&IncomingSession::OnFinalSent, base::Unretained(this)));
  }

  void StartFiles(const base::DictValue& request) {
    const base::ListValue* files = request.FindList("files");
    if (!files || files->empty() || files->size() > kMaxFilesPerTransfer) {
      Finish();
      return;
    }
    if (!peer_.allow_files) {
      Refuse(kReasonBlocked);
      return;
    }
    Transfer transfer;
    for (const auto& value : *files) {
      const base::DictValue* file = value.GetIfDict();
      const double size = file ? file->FindDouble("s").value_or(-1) : -1;
      // 2^53: exactly representable, and far beyond any file system.
      if (!file || size > 9007199254740992.0) {
        Finish();
        return;
      }
      OutgoingFile entry;
      entry.name = GetString(*file, "n");
      entry.mime = GetString(*file, "m");
      entry.size = size < 0 ? -1 : static_cast<int64_t>(size);
      if (entry.size < 0 || transfer.total_bytes < 0 ||
          transfer.total_bytes > INT64_MAX - entry.size) {
        transfer.total_bytes = -1;
      } else {
        transfer.total_bytes += entry.size;
      }
      files_.push_back(std::move(entry));
    }
    transfer.id = engine_->next_incoming_id_--;
    transfer.peer_id = peer_.id;
    transfer.incoming = true;
    transfer.state = TransferState::kWaiting;
    transfer.name = files_.front().name;
    transfer.mime = files_.front().mime;
    transfer.file_count = static_cast<int>(files_.size());
    transfer.time = base::Time::Now();
    transfer_ = transfer;
    // Nothing should arrive before Accept(), but reading notices when the
    // sender gives up.
    ReadData(kApprovalTimeout);
    engine_->callbacks_.on_incoming_files.Run(transfer);
  }

  void OnAcceptSent(bool ok) {
    if (!ok && !finished_) {
      Fail(kErrorConnection);
    }
  }

  void ReadData(base::TimeDelta timeout) {
    channel_->Read(timeout, base::BindOnce(&IncomingSession::OnData,
                                           base::Unretained(this)));
  }

  void OnData(std::optional<SecureChannel::Frame> frame) {
    if (finished_ || transfer_->finished()) {
      return;
    }
    if (transfer_->state == TransferState::kWaiting) {
      Report(TransferState::kCanceled);
      Finish();
      return;
    }
    if (!frame) {
      Fail(kErrorConnection);
      return;
    }
    if (index_ >= files_.size()) {
      Fail(kErrorConnection);
      return;
    }
    const OutgoingFile& file = files_[index_];
    if (!sink_) {
      sink_ = engine_->sink_factory_.Run(directory_, file.name, file.mime);
      if (!sink_) {
        FailDisk();
        return;
      }
    }
    if (frame->data) {
      received_ += frame->data->size();
      if (file.size >= 0 && received_ > file.size) {
        Fail(kErrorConnection);
        return;
      }
      if (!sink_->Write(*frame->data)) {
        FailDisk();
        return;
      }
      transfer_->done_bytes += frame->data->size();
      ReportTransfer(*transfer_, /*force=*/false);
      ReadData(kDataTimeout);
      return;
    }
    if (GetString(*frame->json, "t") != "eof" ||
        (file.size >= 0 && received_ != file.size)) {
      Fail(kErrorConnection);
      return;
    }
    transfer_->path = sink_->Finish();
    sink_.reset();
    if (transfer_->path.empty()) {
      FailDisk();
      return;
    }
    received_ = 0;
    if (++index_ < files_.size()) {
      ReadData(kDataTimeout);
      return;
    }
    Report(TransferState::kDone);
    Acknowledge();
  }

  void Report(TransferState state, const char* error = "") {
    transfer_->state = state;
    transfer_->error = error;
    ReportTransfer(*transfer_, /*force=*/true);
  }

  void Fail(const char* error) {
    Report(TransferState::kFailed, error);
    Finish();
  }

  void FailDisk() {
    Report(TransferState::kFailed, kErrorDisk);
    Finish();
  }

  void SetEndpoint(const base::DictValue& message) {
    const int port = message.FindInt("p").value_or(0);
    if (port > 0 && port <= 65535) {
      peer_.last_endpoint = net::IPEndPoint(channel_->peer().address(),
                                            static_cast<uint16_t>(port));
    }
  }

  void Acknowledge() { SendFinal(base::DictValue().Set("ok", true)); }
  void Refuse(const char* reason) { SendFinal(Refusal(reason)); }
  void SendFinal(const base::DictValue& message) {
    channel_->SendJson(message, base::BindOnce(&IncomingSession::OnFinalSent,
                                               base::Unretained(this)));
  }
  void OnFinalSent(bool ok) { Finish(); }

  std::unique_ptr<SecureChannel> channel_;
  Peer peer_;
  std::unique_ptr<PairingExchange> exchange_;

  std::optional<Transfer> transfer_;
  std::vector<OutgoingFile> files_;  // Only name, type and size are used.
  base::FilePath directory_;
  size_t index_ = 0;
  int64_t received_ = 0;
  std::unique_ptr<FileSink> sink_;
  base::WeakPtrFactory<IncomingSession> weak_factory_{this};
};

// Engine -----------------------------------------------------------------------

Engine::Engine(Callbacks callbacks,
               FileSinkFactory sink_factory,
               Options options)
    : callbacks_(std::move(callbacks)),
      sink_factory_(std::move(sink_factory)),
      options_(options),
      discovery_(callbacks_.on_nearby) {
  // May be created on another sequence than it's used on.
  DETACH_FROM_SEQUENCE(sequence_checker_);
}

Engine::~Engine() {
  Stop();
}

void Engine::Start(const LocalDevice& device) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  device_ = device;
  if (!running_) {
    running_ = true;
    Listen();
  }
  if (tcp_port_) {
    discovery_.Start(device_, tcp_port_, options_.udp_port);
  }
}

void Engine::Stop() {
  if (!running_) {
    return;
  }
  running_ = false;
  StopPairing();
  // Reports the canceled transfers.
  std::vector<int> transfers;
  for (const auto& [session, owned] : sessions_) {
    if (session->transfer_id()) {
      transfers.push_back(session->transfer_id());
    }
  }
  for (int id : transfers) {
    Cancel(id);
  }
  sessions_.clear();
  accept_retry_timer_.Stop();
  server_.reset();
  accepted_.reset();
  tcp_port_ = 0;
  discovery_.Stop();
}

void Engine::Listen() {
  for (const uint16_t port : {options_.tcp_port, uint16_t{0}}) {
    server_ =
        std::make_unique<net::TCPServerSocket>(nullptr, net::NetLogSource());
    const int rv =
        server_->Listen(net::IPEndPoint(net::IPAddress::IPv4AllZeros(), port),
                        /*backlog=*/16, /*ipv6_only=*/std::nullopt);
    net::IPEndPoint local;
    if (rv == net::OK && server_->GetLocalAddress(&local) == net::OK) {
      tcp_port_ = local.port();
      AcceptNext();
      return;
    }
  }
  LOG(ERROR) << "PalmSend can't listen for connections";
  server_.reset();
}

void Engine::AcceptNext() {
  while (server_) {
    const int result = server_->Accept(
        &accepted_,
        base::BindOnce(&Engine::OnAccepted, base::Unretained(this)),
        &accepted_from_);
    if (result == net::ERR_IO_PENDING) {
      return;
    }
    if (result != net::OK) {
      // Typically out of file descriptors. Don't spin.
      accept_retry_timer_.Start(FROM_HERE, base::Seconds(1), this,
                                &Engine::AcceptNext);
      return;
    }
    HandleAccepted();
  }
}

void Engine::OnAccepted(int result) {
  if (result == net::OK) {
    HandleAccepted();
  }
  AcceptNext();
}

void Engine::HandleAccepted() {
  auto socket = std::move(accepted_);
  if (!socket || sessions_.size() >= kMaxSessions ||
      !IsLocalAddress(accepted_from_.address())) {
    return;
  }
  AddSession(std::make_unique<IncomingSession>(this, std::move(socket),
                                               accepted_from_));
}

void Engine::AddSession(std::unique_ptr<Session> session) {
  Session* key = session.get();
  sessions_[key] = std::move(session);
}

void Engine::RemoveSession(Session* session) {
  auto it = sessions_.find(session);
  if (it != sessions_.end()) {
    // The session is usually on the stack.
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(
        FROM_HERE, std::move(it->second));
    sessions_.erase(it);
  }
}

void Engine::SetPeers(std::vector<Peer> peers) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  peers_.clear();
  std::vector<net::IPAddress> addresses;
  for (auto& peer : peers) {
    if (!peer.last_endpoint.address().empty()) {
      addresses.push_back(peer.last_endpoint.address());
    }
    std::string id = peer.id;
    peers_[id] = std::move(peer);
  }
  discovery_.SetKnownAddresses(std::move(addresses));
}

void Engine::SetAnnounceInterval(base::TimeDelta interval) {
  discovery_.SetInterval(interval);
}

void Engine::Refresh() {
  discovery_.Refresh();
}

std::vector<net::IPEndPoint> Engine::EndpointsFor(const Peer& peer) const {
  std::vector<net::IPEndPoint> endpoints;
  auto it = discovery_.devices().find(peer.id);
  if (it != discovery_.devices().end()) {
    endpoints.push_back(it->second.endpoint);
  }
  if (!peer.last_endpoint.address().empty() &&
      !std::ranges::contains(endpoints, peer.last_endpoint)) {
    endpoints.push_back(peer.last_endpoint);
  }
  return endpoints;
}

void Engine::StartPairing() {
  if (!running_) {
    return;
  }
  wrong_codes_ = 0;
  NewPairingOffer(base::Time::Now() + kOfferLifetime);
  offer_timer_.Start(FROM_HERE, kOfferLifetime, this, &Engine::StopPairing);
}

void Engine::StopPairing() {
  offer_timer_.Stop();
  if (offer_) {
    offer_.reset();
    callbacks_.on_pairing_offer.Run(offer_);
  }
}

void Engine::NewPairingOffer(base::Time expires) {
  std::vector<std::string> addresses;
  for (const auto& interface : Discovery::GetInterfaces()) {
    addresses.push_back(interface.address.ToString());
  }
  offer_ = PairingOffer{
      .pin = base::StringPrintf("%06d", base::RandIntInclusive(0, 999999)),
      .token = base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16))),
      .addresses = std::move(addresses),
      .port = tcp_port_,
      .expires = expires};
  callbacks_.on_pairing_offer.Run(offer_);
}

void Engine::Pair(const std::string& id,
                  std::vector<net::IPEndPoint> endpoints,
                  const std::string& code,
                  bool is_token,
                  PairCallback callback) {
  auto it = discovery_.devices().find(id);
  if (it != discovery_.devices().end()) {
    std::erase(endpoints, it->second.endpoint);
    endpoints.insert(endpoints.begin(), it->second.endpoint);
  }
  if (!running_ || id.size() != device_.id.size() || id == device_.id) {
    std::move(callback).Run(PairError::kUnreachable);
    return;
  }
  auto session = std::make_unique<PairSession>(this, id, code, is_token,
                                               std::move(callback));
  session->Start(std::move(endpoints));
  AddSession(std::move(session));
}

void Engine::Unpair(const std::string& peer_id) {
  SendMessage(peer_id, base::DictValue().Set("t", "unpair"),
              base::DoNothing());
  peers_.erase(peer_id);
}

void Engine::SendMessage(const std::string& peer_id,
                         base::DictValue message,
                         SendCallback callback) {
  SendRequest(peer_id, std::move(message),
              base::BindOnce([](SendCallback callback, SendStatus status,
                                base::DictValue) {
                std::move(callback).Run(status);
              }, std::move(callback)));
}

void Engine::SendRequest(const std::string& peer_id,
                         base::DictValue message,
                         ReplyCallback callback) {
  auto it = peers_.find(peer_id);
  if (!running_ || it == peers_.end()) {
    std::move(callback).Run(
        running_ ? SendStatus::kUnpaired : SendStatus::kUnreachable,
        base::DictValue());
    return;
  }
  auto session = std::make_unique<MessageSession>(
      this, it->second, std::move(message), std::move(callback));
  session->Start();
  AddSession(std::move(session));
}

void Engine::SendLink(const std::string& peer_id,
                      const std::string& url,
                      const std::string& title,
                      SendCallback callback) {
  SendMessage(
      peer_id,
      base::DictValue().Set("t", "link").Set("u", url).Set("d", title),
      std::move(callback));
}

void Engine::SendText(const std::string& peer_id,
                      const std::string& text,
                      bool live,
                      SendCallback callback) {
  SendMessage(
      peer_id,
      base::DictValue().Set("t", "text").Set("x", text).Set("live", live),
      std::move(callback));
}

void Engine::GetTabs(const std::string& peer_id, TabsCallback callback) {
  SendRequest(
      peer_id, base::DictValue().Set("t", "tabs"),
      base::BindOnce(
          [](TabsCallback callback, SendStatus status, base::DictValue reply) {
            std::vector<OpenTab> tabs;
            if (const base::ListValue* list = reply.FindList("tabs")) {
              for (const auto& value : *list) {
                const base::DictValue* dict = value.GetIfDict();
                if (!dict || tabs.size() >= kMaxTabs) {
                  break;
                }
                OpenTab tab;
                tab.url = GetString(*dict, "u");
                if (tab.url.empty() || tab.url.size() > kMaxTabUrlBytes) {
                  continue;
                }
                base::TruncateUTF8ToByteSize(GetString(*dict, "d"),
                                             kMaxTabTitleBytes, &tab.title);
                tab.incognito = dict->FindBool("p").value_or(false);
                tabs.push_back(std::move(tab));
              }
            }
            std::move(callback).Run(status, std::move(tabs));
          },
          std::move(callback)));
}

void Engine::SendFiles(int transfer_id,
                       const std::string& peer_id,
                       std::vector<OutgoingFile> files) {
  auto it = peers_.find(peer_id);
  if (!running_ || it == peers_.end() || files.empty() ||
      files.size() > kMaxFilesPerTransfer) {
    Transfer transfer;
    transfer.id = transfer_id;
    transfer.peer_id = peer_id;
    transfer.state = TransferState::kFailed;
    transfer.error = it == peers_.end() ? kReasonUnpaired : kErrorUnreachable;
    transfer.time = base::Time::Now();
    transfer.file_count = static_cast<int>(files.size());
    if (!files.empty()) {
      transfer.name = files.front().name;
    }
    callbacks_.on_transfer.Run(transfer);
    return;
  }
  auto session = std::make_unique<SendFilesSession>(
      this, it->second, transfer_id, std::move(files));
  if (session->Prepare()) {
    session->Start();
    AddSession(std::move(session));
  }
}

void Engine::Accept(int transfer_id, const base::FilePath& directory) {
  for (const auto& [session, owned] : sessions_) {
    if (session->transfer_id() == transfer_id) {
      session->Accept(directory);
      return;
    }
  }
}

void Engine::Cancel(int transfer_id) {
  for (const auto& [session, owned] : sessions_) {
    if (session->transfer_id() == transfer_id) {
      session->Cancel();
      return;
    }
  }
}

}  // namespace palmsend
