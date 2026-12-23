// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/palmsend/secure_channel.h"

#include <algorithm>
#include <utility>

#include "base/check.h"
#include "base/containers/extend.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/numerics/byte_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/sequenced_task_runner.h"
#include "net/base/io_buffer.h"
#include "net/base/net_errors.h"
#include "net/socket/stream_socket.h"
#include "net/traffic_annotation/network_traffic_annotation.h"

namespace palmsend {

namespace {

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("palmsend", R"(
        semantics {
          sender: "PalmSend"
          description:
            "Sends files, links and clipboard text the user chose to share to "
            "the user's own paired devices on the local network."
          trigger: "The user sends something, or copies text with Live "
            "Clipboard turned on."
          data: "The shared content, end-to-end encrypted."
          destination: OTHER
          destination_other: "A paired device on the local network."
        }
        policy {
          cookies_allowed: NO
          setting: "PalmSend can be turned off in chrome://palmsend."
          policy_exception_justification: "Not implemented."
        })");

constexpr uint8_t kJsonFrame = 0;
constexpr uint8_t kDataFrame = 1;

constexpr size_t kMaxPlainFrame = 8 * 1024;
// Big enough for the largest clipboard text, even when heavily escaped.
constexpr size_t kMaxSecureFrame = 7 * 1024 * 1024;
constexpr base::TimeDelta kWriteTimeout = base::Seconds(60);

}  // namespace

SecureChannel::Frame::Frame() = default;
SecureChannel::Frame::Frame(Frame&&) = default;
SecureChannel::Frame& SecureChannel::Frame::operator=(Frame&&) = default;
SecureChannel::Frame::~Frame() = default;

SecureChannel::SecureChannel(std::unique_ptr<net::StreamSocket> socket,
                             const net::IPEndPoint& peer)
    : socket_(std::move(socket)),
      peer_(peer),
      read_buffer_(base::MakeRefCounted<net::IOBufferWithSize>(64 * 1024)) {}

SecureChannel::~SecureChannel() = default;

void SecureChannel::Secure(const Key& send_key, const Key& receive_key) {
  CHECK(!send_cipher_);
  send_cipher_ = std::make_unique<FrameCipher>(send_key);
  receive_cipher_ = std::make_unique<FrameCipher>(receive_key);
}

void SecureChannel::Read(base::TimeDelta timeout, ReadCallback callback) {
  CHECK(!read_callback_);
  read_callback_ = std::move(callback);
  header_filled_ = 0;
  frame_.clear();
  read_timer_.Start(FROM_HERE, timeout,
                    base::BindOnce(&SecureChannel::FinishRead,
                                   base::Unretained(this), std::nullopt));
  DoRead();
}

void SecureChannel::SendJson(const base::DictValue& value,
                             WriteCallback callback) {
  const std::string json = base::WriteJson(value).value_or("{}");
  SendFrame(kJsonFrame, base::as_byte_span(json), std::move(callback));
}

void SecureChannel::SendData(base::span<const uint8_t> data,
                             WriteCallback callback) {
  CHECK(send_cipher_);
  SendFrame(kDataFrame, data, std::move(callback));
}

void SecureChannel::SendFrame(uint8_t type,
                              base::span<const uint8_t> payload,
                              WriteCallback callback) {
  CHECK(!write_callback_);
  write_callback_ = std::move(callback);

  std::vector<uint8_t> plain;
  plain.reserve(payload.size() + 1);
  plain.push_back(type);
  base::Extend(plain, payload);

  const size_t body_size =
      plain.size() + (send_cipher_ ? FrameCipher::kOverhead : 0);
  auto buffer = base::MakeRefCounted<net::IOBufferWithSize>(4 + body_size);
  auto [header, body] = buffer->span().split_at<4>();
  header.copy_from(base::U32ToBigEndian(static_cast<uint32_t>(body_size)));
  bool ok = body_size <= (send_cipher_ ? kMaxSecureFrame : kMaxPlainFrame);
  if (ok && send_cipher_) {
    ok = send_cipher_->Seal(plain, header, body);
  } else if (ok) {
    body.copy_from(plain);
  }
  if (!ok || !socket_) {
    FinishWrite(false);
    return;
  }
  const size_t total = buffer->span().size();
  write_buffer_ =
      base::MakeRefCounted<net::DrainableIOBuffer>(std::move(buffer), total);
  write_timer_.Start(FROM_HERE, kWriteTimeout,
                     base::BindOnce(&SecureChannel::FinishWrite,
                                    base::Unretained(this), false));
  DoWrite();
}

void SecureChannel::DoWrite() {
  while (write_buffer_ && write_buffer_->BytesRemaining() > 0) {
    const int result = socket_->Write(
        write_buffer_.get(), write_buffer_->BytesRemaining(),
        base::BindOnce(&SecureChannel::OnWritten, weak_factory_.GetWeakPtr()),
        kTrafficAnnotation);
    if (result == net::ERR_IO_PENDING) {
      return;
    }
    if (result <= 0) {
      FinishWrite(false);
      return;
    }
    write_buffer_->DidConsume(result);
  }
  FinishWrite(true);
}

void SecureChannel::OnWritten(int result) {
  if (!write_callback_) {
    return;  // Timed out.
  }
  if (result <= 0) {
    FinishWrite(false);
    return;
  }
  // Only a stalled connection times out, not a slow one.
  write_timer_.Reset();
  write_buffer_->DidConsume(result);
  DoWrite();
}

void SecureChannel::FinishWrite(bool ok) {
  write_timer_.Stop();
  if (!write_callback_) {
    return;
  }
  // Posted so that callers may destroy the channel from the callback, and so
  // that long transfers don't recurse.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<SecureChannel> self,
                        WriteCallback callback, bool ok) {
                       if (self) {
                         std::move(callback).Run(ok);
                       }
                     },
                     weak_factory_.GetWeakPtr(), std::move(write_callback_),
                     ok));
}

void SecureChannel::DoRead() {
  while (read_callback_) {
    // Never read past the current frame, so nothing needs to be kept for the
    // next Read().
    const size_t wanted = header_filled_ < header_.size()
                              ? header_.size() - header_filled_
                              : frame_size_ - frame_.size();
    const int result = socket_->Read(
        read_buffer_.get(),
        static_cast<int>(std::min(wanted, read_buffer_->span().size())),
        base::BindOnce(&SecureChannel::OnRead, weak_factory_.GetWeakPtr()));
    if (result == net::ERR_IO_PENDING || !HandleRead(result)) {
      return;
    }
  }
}

void SecureChannel::OnRead(int result) {
  if (read_callback_ && HandleRead(result)) {
    DoRead();
  }
}

bool SecureChannel::HandleRead(int result) {
  if (result <= 0) {
    FinishRead(std::nullopt);
    return false;
  }
  if (receive_cipher_) {
    // Strangers have to finish the handshake in time; for paired devices only
    // a stalled connection is an error.
    read_timer_.Reset();
  }
  const auto bytes = read_buffer_->span().first(static_cast<size_t>(result));
  if (header_filled_ < header_.size()) {
    base::span(header_)
        .subspan(header_filled_, bytes.size())
        .copy_from(bytes);
    header_filled_ += bytes.size();
    if (header_filled_ == header_.size()) {
      frame_size_ = base::U32FromBigEndian(header_);
      if (frame_size_ == 0 ||
          frame_size_ > (receive_cipher_ ? kMaxSecureFrame : kMaxPlainFrame)) {
        FinishRead(std::nullopt);
        return false;
      }
    }
    return true;
  }
  base::Extend(frame_, bytes);
  if (frame_.size() < frame_size_) {
    return true;
  }
  FinishRead(ParseFrame());
  return false;
}

std::optional<SecureChannel::Frame> SecureChannel::ParseFrame() {
  std::vector<uint8_t> plain;
  if (receive_cipher_) {
    auto opened = receive_cipher_->Open(frame_, header_);
    if (!opened) {
      return std::nullopt;
    }
    plain = std::move(*opened);
  } else {
    plain = std::move(frame_);
  }
  if (plain.empty()) {
    return std::nullopt;
  }
  const uint8_t type = plain.front();
  Frame frame;
  if (type == kDataFrame && receive_cipher_) {
    plain.erase(plain.begin());
    frame.data = std::move(plain);
    return frame;
  }
  if (type == kJsonFrame) {
    frame.json = base::JSONReader::ReadDict(
        base::as_string_view(base::span(plain).subspan(1u)),
        base::JSON_PARSE_RFC);
    if (frame.json) {
      return frame;
    }
  }
  return std::nullopt;
}

void SecureChannel::FinishRead(std::optional<Frame> frame) {
  read_timer_.Stop();
  if (!read_callback_) {
    return;
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<SecureChannel> self,
                        ReadCallback callback, std::optional<Frame> frame) {
                       if (self) {
                         std::move(callback).Run(std::move(frame));
                       }
                     },
                     weak_factory_.GetWeakPtr(), std::move(read_callback_),
                     std::move(frame)));
}

}  // namespace palmsend
