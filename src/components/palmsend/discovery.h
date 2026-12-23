// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_PALMSEND_DISCOVERY_H_
#define COMPONENTS_PALMSEND_DISCOVERY_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "components/palmsend/types.h"
#include "net/base/network_interfaces.h"

namespace net {
class IOBufferWithSize;
class UDPServerSocket;
}  // namespace net

namespace palmsend {

// Announces this device on every local IPv4 network and keeps track of the
// other devices doing the same. Announcements go to a multicast group and, for
// access points which filter multicast, to the subnet's broadcast address.
//
// Announcements are not authenticated: they only say where to try connecting.
class Discovery {
 public:
  using ChangedCallback =
      base::RepeatingCallback<void(const std::vector<NearbyDevice>&)>;

  explicit Discovery(ChangedCallback on_changed);
  Discovery(const Discovery&) = delete;
  Discovery& operator=(const Discovery&) = delete;
  ~Discovery();

  void Start(const LocalDevice& device, uint16_t tcp_port, uint16_t udp_port);
  void Stop();

  // How often to announce. Longer in the background, to save battery.
  void SetInterval(base::TimeDelta interval);
  // Asks everyone to announce themselves right now.
  void Refresh();
  // Extra addresses to announce to: where paired devices were last seen.
  void SetKnownAddresses(std::vector<net::IPAddress> addresses);

  const std::map<std::string, NearbyDevice>& devices() const {
    return devices_;
  }

  // The device's current LAN addresses.
  static std::vector<net::NetworkInterface> GetInterfaces();

 private:
  struct Socket;

  void UpdateSockets();
  void OnTick();
  void Announce(bool query, bool goodbye);
  void StartReceive(Socket* socket);
  void OnReceived(Socket* socket, int result);
  void HandlePacket(const Socket& socket, int size);
  void ExpireDevices();
  void NotifyChanged();

  const ChangedCallback on_changed_;
  LocalDevice device_;
  uint16_t tcp_port_ = 0;
  uint16_t udp_port_ = 0;
  bool running_ = false;
  base::TimeDelta interval_ = base::Seconds(5);
  std::vector<std::pair<uint32_t, net::IPAddress>> bound_;
  std::vector<std::unique_ptr<Socket>> sockets_;
  std::vector<net::IPAddress> known_addresses_;
  std::map<std::string, NearbyDevice> devices_;
  base::TimeTicks last_reply_;
  base::OneShotTimer reply_timer_;
  base::RepeatingTimer announce_timer_;
  base::RepeatingTimer expire_timer_;
  base::WeakPtrFactory<Discovery> weak_factory_{this};
};

}  // namespace palmsend

#endif  // COMPONENTS_PALMSEND_DISCOVERY_H_
