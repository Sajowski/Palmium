// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_PALMSEND_SECURE_CHANNEL_H_
#define COMPONENTS_PALMSEND_SECURE_CHANNEL_H_

#include <memory>
#include <optional>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "components/palmsend/crypto.h"
#include "components/palmsend/types.h"
#include "net/base/ip_endpoint.h"

namespace net {
class DrainableIOBuffer;
class IOBufferWithSize;
class StreamSocket;
}  // namespace net

namespace palmsend {

// Length prefixed frames over a TCP connection. A channel starts out in the
// clear, for the handshake only, and refuses anything but small frames until
// Secure() installs the session keys.
//
// Callbacks are always asynchronous and never run after destruction.
class SecureChannel {
 public:
  struct Frame {
    Frame();
    Frame(Frame&&);
    Frame& operator=(Frame&&);
    ~Frame();

    // Exactly one of these is set.
    std::optional<base::DictValue> json;
    std::optional<std::vector<uint8_t>> data;
  };
  // nullopt on any error: disconnected, timed out or tampered with.
  using ReadCallback = base::OnceCallback<void(std::optional<Frame>)>;
  using WriteCallback = base::OnceCallback<void(bool)>;

  static constexpr size_t kChunkSize = 256 * 1024;

  SecureChannel(std::unique_ptr<net::StreamSocket> socket,
                const net::IPEndPoint& peer);
  SecureChannel(const SecureChannel&) = delete;
  SecureChannel& operator=(const SecureChannel&) = delete;
  ~SecureChannel();

  const net::IPEndPoint& peer() const { return peer_; }

  void Secure(const Key& send_key, const Key& receive_key);

  // At most one read and one write may be in progress.
  void Read(base::TimeDelta timeout, ReadCallback callback);
  void SendJson(const base::DictValue& value, WriteCallback callback);
  void SendData(base::span<const uint8_t> data, WriteCallback callback);

 private:
  void SendFrame(uint8_t type,
                 base::span<const uint8_t> payload,
                 WriteCallback callback);
  void DoWrite();
  void OnWritten(int result);
  void FinishWrite(bool ok);

  void DoRead();
  void OnRead(int result);
  // Returns false if reading is finished, one way or the other.
  bool HandleRead(int result);
  void FinishRead(std::optional<Frame> frame);
  std::optional<Frame> ParseFrame();

  std::unique_ptr<net::StreamSocket> socket_;
  const net::IPEndPoint peer_;
  std::unique_ptr<FrameCipher> send_cipher_;
  std::unique_ptr<FrameCipher> receive_cipher_;

  scoped_refptr<net::DrainableIOBuffer> write_buffer_;
  WriteCallback write_callback_;
  base::OneShotTimer write_timer_;

  scoped_refptr<net::IOBufferWithSize> read_buffer_;
  std::vector<uint8_t> frame_;
  std::array<uint8_t, 4> header_ = {};
  size_t header_filled_ = 0;
  size_t frame_size_ = 0;
  ReadCallback read_callback_;
  base::OneShotTimer read_timer_;

  base::WeakPtrFactory<SecureChannel> weak_factory_{this};
};

}  // namespace palmsend

#endif  // COMPONENTS_PALMSEND_SECURE_CHANNEL_H_
