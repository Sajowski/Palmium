// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_PALMSEND_ENGINE_H_
#define COMPONENTS_PALMSEND_ENGINE_H_

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/timer/timer.h"
#include "components/palmsend/discovery.h"
#include "components/palmsend/file_sink.h"
#include "components/palmsend/types.h"

namespace net {
class StreamSocket;
class TCPServerSocket;
}  // namespace net

namespace palmsend {

// The code currently offered to devices which want to pair.
struct PairingOffer {
  std::string pin;    // 6 digits, to be typed.
  std::string token;  // 128 random bits, for the QR code.
  // Where this device can be reached, also for the QR code.
  std::vector<std::string> addresses;
  uint16_t port = 0;
  base::Time expires;
};

enum class SendStatus {
  kOk,
  kUnreachable,
  kBlocked,
  kUnpaired,
  kFailed,
  kUnavailable,  // Tabs only: the browser isn't open there.
};

// The whole protocol: finds devices, pairs with them, and exchanges links, text
// and files. Lives on one sequence with an IO message pump which may block on
// disk access; every callback runs there too.
class Engine {
 public:
  struct Callbacks {
    Callbacks();
    Callbacks(Callbacks&&);
    Callbacks& operator=(Callbacks&&);
    ~Callbacks();

    base::RepeatingCallback<void(const std::vector<NearbyDevice>&)> on_nearby;
    // Null when pairing has ended.
    base::RepeatingCallback<void(const std::optional<PairingOffer>&)>
        on_pairing_offer;
    // A device has been paired, by either side.
    base::RepeatingCallback<void(const Peer&)> on_paired;
    // `peer_id` proved its identity; its details may have changed.
    base::RepeatingCallback<void(const std::string& peer_id,
                                 const std::string& name,
                                 const std::string& kind,
                                 const net::IPEndPoint& endpoint)>
        on_peer_seen;
    base::RepeatingCallback<void(const std::string& peer_id)> on_unpaired;
    base::RepeatingCallback<void(const Transfer&)> on_transfer;
    // Answer with Accept() or Cancel().
    base::RepeatingCallback<void(const Transfer&)> on_incoming_files;
    base::RepeatingCallback<void(const std::string& peer_id,
                                 const std::string& url,
                                 const std::string& title)>
        on_link;
    base::RepeatingCallback<
        void(const std::string& peer_id, const std::string& text, bool live)>
        on_text;
    // A peer which is allowed to wants to see the open tabs. Answer nullopt if
    // they aren't available, at any time and on any sequence.
    base::RepeatingCallback<void(
        const std::string& peer_id,
        base::OnceCallback<void(std::optional<std::vector<OpenTab>>)>)>
        on_tabs_request;
  };

  struct Options {
    uint16_t tcp_port = kDefaultPort;  // Falls back to any free port.
    uint16_t udp_port = kDefaultPort;
  };

  using SendCallback = base::OnceCallback<void(SendStatus)>;
  using PairCallback = base::OnceCallback<void(PairError)>;
  using TabsCallback =
      base::OnceCallback<void(SendStatus, std::vector<OpenTab>)>;

  Engine(Callbacks callbacks, FileSinkFactory sink_factory, Options options);
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;
  ~Engine();

  // Starting again applies changes to `device`.
  void Start(const LocalDevice& device);
  void Stop();
  bool running() const { return running_; }
  uint16_t tcp_port() const { return tcp_port_; }

  void SetPeers(std::vector<Peer> peers);
  void SetLiveClipboard(bool enabled) { live_clipboard_ = enabled; }
  void SetAnnounceInterval(base::TimeDelta interval);
  void Refresh();

  void StartPairing();
  void StopPairing();
  // Pairs with the device `id` using the PIN it shows or the token from its QR
  // code. `endpoints` are tried after the discovered one.
  void Pair(const std::string& id,
            std::vector<net::IPEndPoint> endpoints,
            const std::string& code,
            bool is_token,
            PairCallback callback);
  // Tells the peer, if it's reachable.
  void Unpair(const std::string& peer_id);

  void SendLink(const std::string& peer_id,
                const std::string& url,
                const std::string& title,
                SendCallback callback);
  void SendText(const std::string& peer_id,
                const std::string& text,
                bool live,
                SendCallback callback);
  // Asks which tabs are open on the peer.
  void GetTabs(const std::string& peer_id, TabsCallback callback);
  // `transfer_id` is chosen by the caller and must be positive.
  void SendFiles(int transfer_id,
                 const std::string& peer_id,
                 std::vector<OutgoingFile> files);
  void Accept(int transfer_id, const base::FilePath& directory);
  void Cancel(int transfer_id);

 private:
  class Session;
  class Connector;
  class OutgoingSession;
  class MessageSession;
  class SendFilesSession;
  class PairSession;
  class IncomingSession;

  void Listen();
  void AcceptNext();
  void OnAccepted(int result);
  void HandleAccepted();
  void AddSession(std::unique_ptr<Session> session);
  void RemoveSession(Session* session);
  std::vector<net::IPEndPoint> EndpointsFor(const Peer& peer) const;
  void NewPairingOffer(base::Time expires);
  void SendMessage(const std::string& peer_id,
                   base::DictValue message,
                   SendCallback callback);
  using ReplyCallback = base::OnceCallback<void(SendStatus, base::DictValue)>;
  void SendRequest(const std::string& peer_id,
                   base::DictValue message,
                   ReplyCallback callback);

  SEQUENCE_CHECKER(sequence_checker_);

  const Callbacks callbacks_;
  const FileSinkFactory sink_factory_;
  const Options options_;
  LocalDevice device_;
  bool running_ = false;
  bool live_clipboard_ = false;
  uint16_t tcp_port_ = 0;
  std::map<std::string, Peer> peers_;
  Discovery discovery_;

  std::unique_ptr<net::TCPServerSocket> server_;
  std::unique_ptr<net::StreamSocket> accepted_;
  net::IPEndPoint accepted_from_;
  base::OneShotTimer accept_retry_timer_;

  std::optional<PairingOffer> offer_;
  int wrong_codes_ = 0;
  base::OneShotTimer offer_timer_;

  int next_incoming_id_ = -1;  // Counts down; outgoing ids are positive.
  std::map<Session*, std::unique_ptr<Session>> sessions_;

  base::WeakPtrFactory<Engine> weak_factory_{this};
};

}  // namespace palmsend

#endif  // COMPONENTS_PALMSEND_ENGINE_H_
