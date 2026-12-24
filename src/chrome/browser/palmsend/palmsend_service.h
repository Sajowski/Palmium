// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_PALMSEND_PALMSEND_SERVICE_H_
#define CHROME_BROWSER_PALMSEND_PALMSEND_SERVICE_H_

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/threading/sequence_bound.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "components/palmsend/engine.h"
#include "ui/base/clipboard/clipboard_sequence_number_token.h"
#include "url/gurl.h"

class PrefRegistrySimple;

namespace os_crypt_async {
class Encryptor;
}

namespace palmsend {

// The browser side of PalmSend: settings, paired devices, per-device rules and
// Live Clipboard. There is one per browser process, shared by all profiles, as
// other devices should see each Palmium just once. Lives on the UI thread.
class PalmSendService {
 public:
  class Observer : public base::CheckedObserver {
   public:
    virtual void OnPalmSendChanged() = 0;
  };

  enum class Rule { kAsk, kAuto, kBlock };

  struct Target {
    std::string id;
    std::string name;
    std::string kind;
    bool online = false;
  };

  struct Summary {
    bool paired_online = false;
    bool stranger_nearby = false;
    bool active = false;
    double progress = -1;  // 0..1, or -1 if unknown.
    bool needs_attention = false;
    std::u16string nearby_names;
  };

  // Created on first use. Null while shutting down.
  static PalmSendService* Get();
  static void Shutdown();
  static void RegisterLocalStatePrefs(PrefRegistrySimple* registry);

  PalmSendService(const PalmSendService&) = delete;
  PalmSendService& operator=(const PalmSendService&) = delete;

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // Everything chrome://palmsend shows.
  base::DictValue GetState() const;
  Summary GetSummary() const;
  bool HasActiveTransfer() const;
  // Paired devices, reachable ones first.
  std::vector<Target> GetTargets() const;

  void SetEnabled(bool enabled);
  void SetLiveClipboard(bool enabled);
  bool live_clipboard() const;
  void SetBackground(bool enabled);
  // Whether paired devices also see incognito tabs.
  void SetShareIncognitoTabs(bool enabled);
  void SetName(const std::string& name);
  // `what` is "files", "links", "clipboard" or "tabs".
  void SetRule(const std::string& peer_id, const std::string& what, Rule rule);
  // Empty for the default.
  void SetDirectory(const std::string& peer_id, const base::FilePath& path);
  void Unpair(const std::string& peer_id);
  void Refresh();

  void StartPairing();
  void StopPairing();
  using PairCallback = base::OnceCallback<void(PairError)>;
  void PairWithPin(const std::string& id,
                   const std::string& pin,
                   PairCallback callback);
  // `text` is the content of another device's QR code.
  void PairWithQr(const std::string& text, PairCallback callback);
  // The name in a QR code's text; nullopt if it isn't one of ours.
  static std::optional<std::string> GetQrDeviceName(const std::string& text);

  static bool CanSendUrl(const GURL& url);
  void SendLink(const std::string& peer_id,
                const GURL& url,
                const std::u16string& title);
  void SendText(const std::string& peer_id, const std::u16string& text);
  void SendClipboard(const std::string& peer_id);
  void SendFiles(const std::string& peer_id, std::vector<OutgoingFile> files);
  void SendPaths(const std::string& peer_id,
                 const std::vector<base::FilePath>& paths);

  // Asks a paired device for its open tabs. All of them have web URLs.
  using TabsCallback = Engine::TabsCallback;
  void GetRemoteTabs(const std::string& peer_id, TabsCallback callback);

  // Files dropped on the toolbar button, waiting for a device to be chosen.
  void SetPendingFiles(std::vector<base::FilePath> paths);
  void SendPendingFiles(const std::string& peer_id);

  // The page the user came to chrome://palmsend from (Android only, where it
  // isn't shown next to that page).
  void SetSourcePage(const GURL& url, const std::u16string& title);

  void AnswerRequest(int id, bool accept);
  void CancelTransfer(int id);
  void OpenReceived(int id, bool show_in_folder);
  void ClearHistory();

  // Android: whether any window is visible.
  void SetForeground(bool foreground);
  // Android: the clipboard is only readable while focused, so Java reads it.
  void OnLocalClipboardText(const std::u16string& text);

 private:
  struct PairedDevice {
    PairedDevice();
    PairedDevice(const PairedDevice&);
    PairedDevice& operator=(const PairedDevice&);
    ~PairedDevice();

    Peer peer;
    Rule files = Rule::kAsk;
    Rule links = Rule::kAsk;
    bool clipboard = true;
    bool tabs = true;
    base::FilePath directory;
  };

  // Something waiting for the user's decision.
  struct Request {
    std::string peer_id;
    bool is_link = false;
    GURL url;
    std::string title;
    int file_count = 0;
    int64_t bytes = 0;
  };

  struct HistoryEntry {
    Transfer transfer;
    std::string kind;  // "files", "link" or "text".
    std::string url;
  };

  PalmSendService();
  ~PalmSendService();

  void OnEncryptor(scoped_refptr<os_crypt_async::Encryptor> encryptor);
  void LoadPeers();
  void SavePeers();
  // Starts or stops the engine as settings and visibility require.
  void ApplyState();
  void PushPeers();
  LocalDevice GetLocalDevice() const;
  void NotifyChanged();
  void FlushChanged();

  void OnNearby(const std::vector<NearbyDevice>& devices);
  void OnPairingOffer(const std::optional<PairingOffer>& offer);
  void OnPaired(const Peer& peer);
  void OnPeerSeen(const std::string& peer_id,
                  const std::string& name,
                  const std::string& kind,
                  const net::IPEndPoint& endpoint);
  void OnUnpaired(const std::string& peer_id);
  void OnTransfer(const Transfer& transfer);
  void OnIncomingFiles(const Transfer& transfer);
  void OnLink(const std::string& peer_id,
              const std::string& url,
              const std::string& title);
  void OnText(const std::string& peer_id, const std::string& text, bool live);
  void OnTabsRequest(
      const std::string& peer_id,
      base::OnceCallback<void(std::optional<std::vector<OpenTab>>)> callback);
  void OnRemoteTabs(std::string peer_id,
                    TabsCallback callback,
                    SendStatus status,
                    std::vector<OpenTab> tabs);
  void OnSent(std::string peer_id, int history_id, SendStatus status);

  bool IsOnline(const std::string& peer_id) const;
  // Records that a paired device has just answered.
  void MarkContact(const std::string& peer_id);
  std::u16string DeviceName(const std::string& peer_id) const;
  int AddHistory(HistoryEntry entry);
  HistoryEntry* FindHistory(int id);

  void UpdateClipboardWatch();
  void PollClipboard();
  void OnClipboardRead(std::u16string text);
  void SendLiveText();
  void OnLiveTextSent(std::string peer_id, uint64_t generation,
                      SendStatus status);
  void PairImpl(const std::string& id,
                std::vector<net::IPEndPoint> endpoints,
                const std::string& code,
                bool is_token,
                PairCallback callback);

  base::Thread thread_{"PalmSend"};
  base::SequenceBound<Engine> engine_;
  scoped_refptr<os_crypt_async::Encryptor> encryptor_;
  bool running_ = false;
  bool foreground_ = true;

  std::map<std::string, PairedDevice> peers_;
  std::vector<NearbyDevice> nearby_;
  // When each paired device last answered. Some networks block discovery while
  // direct connections work.
  std::map<std::string, base::TimeTicks> last_contact_;
  base::OneShotTimer contact_timer_;
  std::optional<PairingOffer> offer_;
  std::map<int, Request> requests_;
  std::vector<HistoryEntry> history_;  // Newest first.
  int next_id_ = 1;
  std::vector<base::FilePath> pending_files_;
  GURL source_url_;
  std::u16string source_title_;

  base::RepeatingTimer clipboard_timer_;
  std::optional<ui::ClipboardSequenceNumberToken> clipboard_sequence_;
  // The last copied text, kept for a while so that a device which was asleep
  // still gets it.
  std::u16string live_text_;
  base::TimeTicks live_text_time_;
  uint64_t live_generation_ = 0;
  std::set<std::string> live_sent_to_;
  // The last text received, which must not be echoed back.
  std::u16string received_text_;

  base::OneShotTimer changed_timer_;
  base::ObserverList<Observer> observers_;
  base::WeakPtrFactory<PalmSendService> weak_factory_{this};
};

}  // namespace palmsend

#endif  // CHROME_BROWSER_PALMSEND_PALMSEND_SERVICE_H_
