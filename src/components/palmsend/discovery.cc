// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/palmsend/discovery.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "build/build_config.h"
#include "net/base/io_buffer.h"
#include "net/base/net_errors.h"
#include "net/log/net_log_source.h"
#include "net/socket/udp_server_socket.h"

namespace palmsend {

namespace {

constexpr int kMaxPacket = 1024;
constexpr size_t kMaxInterfaces = 8;
// Bounds the memory a hostile network can make us use.
constexpr size_t kMaxDevices = 64;
constexpr base::TimeDelta kMaxInterval = base::Seconds(60);

net::IPAddress MulticastGroup() {
  return net::IPAddress(239, 255, 47, 82);
}

net::IPAddress BroadcastAddress(const net::NetworkInterface& interface) {
  net::IPAddressBytes bytes = interface.address.bytes();
  for (size_t i = 0; i < bytes.size(); ++i) {
    for (size_t bit = 0; bit < 8; ++bit) {
      if (i * 8 + bit >= interface.prefix_length) {
        bytes[i] |= static_cast<uint8_t>(0x80 >> bit);
      }
    }
  }
  return net::IPAddress(bytes);
}

bool IsValidId(const std::string& id) {
  return id.size() == 32 && std::ranges::all_of(id, [](char c) {
           return base::IsHexDigit(c) && !base::IsAsciiUpper(c);
         });
}

}  // namespace

struct Discovery::Socket {
  std::unique_ptr<net::UDPServerSocket> socket;
  net::IPAddress broadcast;
  scoped_refptr<net::IOBufferWithSize> buffer =
      base::MakeRefCounted<net::IOBufferWithSize>(kMaxPacket);
  net::IPEndPoint from;
  bool sending = false;
};

Discovery::Discovery(ChangedCallback on_changed)
    : on_changed_(std::move(on_changed)) {}

Discovery::~Discovery() {
  Stop();
}

// static
std::vector<net::NetworkInterface> Discovery::GetInterfaces() {
  net::NetworkInterfaceList list;
  net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES);
  std::erase_if(list, [](const net::NetworkInterface& i) {
    return !i.address.IsIPv4() || i.address.IsLoopback() ||
           i.prefix_length >= 31;
  });
  if (list.size() > kMaxInterfaces) {
    list.resize(kMaxInterfaces);
  }
  return list;
}

void Discovery::Start(const LocalDevice& device,
                      uint16_t tcp_port,
                      uint16_t udp_port) {
  Stop();
  device_ = device;
  tcp_port_ = tcp_port;
  udp_port_ = udp_port;
  running_ = true;
  UpdateSockets();
  Announce(/*query=*/true, /*goodbye=*/false);
  SetInterval(interval_);
  expire_timer_.Start(FROM_HERE, base::Seconds(2), this,
                      &Discovery::ExpireDevices);
}

void Discovery::Stop() {
  if (!running_) {
    return;
  }
  Announce(/*query=*/false, /*goodbye=*/true);
  running_ = false;
  announce_timer_.Stop();
  expire_timer_.Stop();
  reply_timer_.Stop();
  sockets_.clear();
  bound_.clear();
  if (!devices_.empty()) {
    devices_.clear();
    NotifyChanged();
  }
}

void Discovery::SetInterval(base::TimeDelta interval) {
  interval_ = interval;
  if (running_) {
    announce_timer_.Start(FROM_HERE, interval_, this, &Discovery::OnTick);
  }
}

void Discovery::Refresh() {
  if (running_) {
    UpdateSockets();
    Announce(/*query=*/true, /*goodbye=*/false);
  }
}

void Discovery::SetKnownAddresses(std::vector<net::IPAddress> addresses) {
  known_addresses_ = std::move(addresses);
}

void Discovery::OnTick() {
  UpdateSockets();
  Announce(/*query=*/false, /*goodbye=*/false);
}

// Networks come and go (Wi-Fi, VPNs, sleep), so sockets are recreated whenever
// the set of interfaces has changed.
void Discovery::UpdateSockets() {
  const auto interfaces = GetInterfaces();
  std::vector<std::pair<uint32_t, net::IPAddress>> wanted;
  for (const auto& interface : interfaces) {
    wanted.emplace_back(interface.interface_index, interface.address);
  }
  if (wanted == bound_ && !sockets_.empty()) {
    return;
  }
  bound_ = std::move(wanted);
  sockets_.clear();
  for (const auto& interface : interfaces) {
    auto entry = std::make_unique<Socket>();
    entry->broadcast = BroadcastAddress(interface);
    entry->socket =
        std::make_unique<net::UDPServerSocket>(nullptr, net::NetLogSource());
#if BUILDFLAG(IS_WIN)
    entry->socket->UseNonBlockingIO();
#endif
    entry->socket->AllowAddressSharingForMulticast();
    entry->socket->AllowBroadcast();
    if (interface.interface_index) {
      entry->socket->SetMulticastInterface(interface.interface_index);
    }
    int rv = entry->socket->Listen(
        net::IPEndPoint(net::IPAddress::IPv4AllZeros(), udp_port_));
    if (rv != net::OK) {
      VLOG(1) << "PalmSend discovery bind failed: " << net::ErrorToString(rv);
      continue;
    }
    // Broadcast still works if joining the group doesn't.
    rv = entry->socket->JoinGroup(MulticastGroup());
    VLOG_IF(1, rv != net::OK)
        << "PalmSend multicast join failed: " << net::ErrorToString(rv);
    entry->socket->SetMulticastLoopbackMode(true);
    entry->socket->SetMulticastTimeToLive(1);
    sockets_.push_back(std::move(entry));
  }
  // StartReceive() can handle packets synchronously, but never touches
  // `sockets_`.
  for (auto& socket : sockets_) {
    StartReceive(socket.get());
  }
}

void Discovery::Announce(bool query, bool goodbye) {
  base::DictValue packet;
  packet.Set("palmsend", kProtocolVersion);
  packet.Set("id", device_.id);
  if (goodbye) {
    packet.Set("bye", true);
  } else {
    packet.Set("n", device_.name);
    packet.Set("k", device_.kind);
    packet.Set("p", tcp_port_);
    packet.Set("i", static_cast<int>(interval_.InSeconds()));
    if (query) {
      packet.Set("q", true);
    }
  }
  const std::string json = base::WriteJson(packet).value_or("");
  if (json.empty() || json.size() > static_cast<size_t>(kMaxPacket)) {
    return;
  }
  const auto send = [&](Socket& socket, const net::IPAddress& address) {
    if (socket.sending) {
      // UDP sends are practically always synchronous. Losing one is harmless.
      return;
    }
    auto buffer = base::MakeRefCounted<net::IOBufferWithSize>(json.size());
    buffer->span().copy_from(base::as_byte_span(json));
    const int result = socket.socket->SendTo(
        buffer.get(), static_cast<int>(json.size()),
        net::IPEndPoint(address, udp_port_),
        // Dropped along with `socket`.
        base::BindOnce([](Socket* socket, int) { socket->sending = false; },
                       base::Unretained(&socket)));
    socket.sending = result == net::ERR_IO_PENDING;
  };
  for (auto& socket : sockets_) {
    send(*socket, MulticastGroup());
    send(*socket, socket->broadcast);
  }
  if (!sockets_.empty()) {
    for (const auto& address : known_addresses_) {
      send(*sockets_.front(), address);
    }
  }
}

void Discovery::StartReceive(Socket* socket) {
  // Bounded, so that a flood can't starve the thread.
  for (int i = 0; i < 32; ++i) {
    const int result = socket->socket->RecvFrom(
        socket->buffer.get(), kMaxPacket, &socket->from,
        base::BindOnce(&Discovery::OnReceived, base::Unretained(this),
                       base::Unretained(socket)));
    if (result == net::ERR_IO_PENDING) {
      return;
    }
    if (result > 0) {
      HandlePacket(*socket, result);
    }
  }
  // Drop this socket's traffic until the next tick recreates it.
  bound_.clear();
}

void Discovery::OnReceived(Socket* socket, int result) {
  if (result > 0) {
    HandlePacket(*socket, result);
  }
  StartReceive(socket);
}

void Discovery::HandlePacket(const Socket& socket, int size) {
  if (socket.from.address().IsPubliclyRoutable()) {
    return;
  }
  auto packet = base::JSONReader::ReadDict(
      base::as_string_view(
          socket.buffer->span().first(static_cast<size_t>(size))),
      base::JSON_PARSE_RFC);
  if (!packet || !packet->FindInt("palmsend")) {
    return;
  }
  const std::string* id = packet->FindString("id");
  if (!id || !IsValidId(*id) || *id == device_.id) {
    return;
  }
  if (packet->FindBool("bye").value_or(false)) {
    // Only from where the device actually is.
    auto it = devices_.find(*id);
    if (it != devices_.end() &&
        it->second.endpoint.address() == socket.from.address()) {
      devices_.erase(it);
      NotifyChanged();
    }
    return;
  }
  const std::string* name = packet->FindString("n");
  const std::string* kind = packet->FindString("k");
  const int port = packet->FindInt("p").value_or(0);
  if (!name || !kind || port <= 0 || port > 65535) {
    return;
  }
  auto it = devices_.find(*id);
  const bool is_new = it == devices_.end();
  if (is_new && devices_.size() >= kMaxDevices) {
    return;
  }

  NearbyDevice device;
  device.id = *id;
  base::TruncateUTF8ToByteSize(*name, 64, &device.name);
  device.kind = kind->substr(0, 16);
  device.endpoint =
      net::IPEndPoint(socket.from.address(), static_cast<uint16_t>(port));
  const base::TimeDelta interval =
      std::clamp(base::Seconds(packet->FindInt("i").value_or(5)),
                 base::Seconds(1), kMaxInterval);
  device.expires = base::TimeTicks::Now() + interval * 3 + base::Seconds(2);

  const bool changed = is_new || it->second.name != device.name ||
                       it->second.kind != device.kind ||
                       it->second.endpoint != device.endpoint;
  devices_[device.id] = std::move(device);
  if (changed) {
    NotifyChanged();
  }
  // Answer newcomers at once, but at most once a second.
  if ((is_new || packet->FindBool("q").value_or(false)) &&
      !reply_timer_.IsRunning()) {
    const base::TimeDelta wait =
        last_reply_.is_null()
            ? base::TimeDelta()
            : std::max(base::TimeDelta(), last_reply_ + base::Seconds(1) -
                                              base::TimeTicks::Now());
    reply_timer_.Start(FROM_HERE, wait, base::BindOnce(
                                            [](Discovery* self) {
                                              self->last_reply_ =
                                                  base::TimeTicks::Now();
                                              self->Announce(false, false);
                                            },
                                            base::Unretained(this)));
  }
}

void Discovery::ExpireDevices() {
  const auto now = base::TimeTicks::Now();
  if (std::erase_if(devices_, [&](const auto& entry) {
        return entry.second.expires < now;
      })) {
    NotifyChanged();
  }
}

void Discovery::NotifyChanged() {
  std::vector<NearbyDevice> list;
  for (const auto& [id, device] : devices_) {
    list.push_back(device);
  }
  on_changed_.Run(list);
}

}  // namespace palmsend
