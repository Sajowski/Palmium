// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/palmsend/crypto.h"

#include "base/check.h"
#include "base/containers/extend.h"
#include "base/numerics/byte_conversions.h"
#include "base/strings/strcat.h"
#include "third_party/boringssl/src/include/openssl/hkdf.h"
#include "third_party/boringssl/src/include/openssl/hmac.h"
#include "third_party/boringssl/src/include/openssl/mem.h"
#include "third_party/boringssl/src/include/openssl/sha2.h"

namespace palmsend {

Key HkdfSha256(base::span<const uint8_t> secret,
               base::span<const uint8_t> salt,
               std::string_view info) {
  Key out;
  const auto info_bytes = base::as_byte_span(info);
  CHECK(HKDF(out.data(), out.size(), EVP_sha256(), secret.data(), secret.size(),
             salt.data(), salt.size(), info_bytes.data(), info_bytes.size()));
  return out;
}

Key HmacSha256(base::span<const uint8_t> key, base::span<const uint8_t> data) {
  Key out;
  unsigned int len = 0;
  CHECK(HMAC(EVP_sha256(), key.data(), key.size(), data.data(), data.size(),
             out.data(), &len));
  CHECK_EQ(len, out.size());
  return out;
}

bool ConstantTimeEqual(base::span<const uint8_t> a,
                       base::span<const uint8_t> b) {
  return a.size() == b.size() &&
         CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

PairingExchange::PairingExchange(Role role,
                                 const std::string& initiator_id,
                                 const std::string& responder_id)
    : role_(role) {
  const auto a = base::as_byte_span(initiator_id);
  const auto b = base::as_byte_span(responder_id);
  const bool initiator = role == Role::kInitiator;
  const auto mine = initiator ? a : b;
  const auto theirs = initiator ? b : a;
  ctx_.reset(SPAKE2_CTX_new(initiator ? spake2_role_alice : spake2_role_bob,
                            mine.data(), mine.size(), theirs.data(),
                            theirs.size()));
  CHECK(ctx_);
}

PairingExchange::~PairingExchange() {
  OPENSSL_cleanse(key_.data(), key_.size());
}

std::vector<uint8_t> PairingExchange::Start(std::string_view code) {
  std::vector<uint8_t> message(SPAKE2_MAX_MSG_SIZE);
  size_t len = 0;
  const auto code_bytes = base::as_byte_span(code);
  if (!SPAKE2_generate_msg(ctx_.get(), message.data(), &len, message.size(),
                           code_bytes.data(), code_bytes.size())) {
    return {};
  }
  message.resize(len);
  return message;
}

bool PairingExchange::Finish(base::span<const uint8_t> peer_message) {
  std::array<uint8_t, SPAKE2_MAX_KEY_SIZE> secret;
  size_t len = 0;
  if (finished_ ||
      !SPAKE2_process_msg(ctx_.get(), secret.data(), &len, secret.size(),
                          peer_message.data(), peer_message.size())) {
    return false;
  }
  finished_ = true;
  const auto ikm = base::span(secret).first(len);
  static constexpr uint8_t kSalt[] = "PalmSend pairing v1";
  const Key initiator = HkdfSha256(ikm, kSalt, "confirm initiator");
  const Key responder = HkdfSha256(ikm, kSalt, "confirm responder");
  key_ = HkdfSha256(ikm, kSalt, "device key");
  OPENSSL_cleanse(secret.data(), secret.size());
  const bool is_initiator = role_ == Role::kInitiator;
  my_confirmation_ = is_initiator ? initiator : responder;
  peer_confirmation_ = is_initiator ? responder : initiator;
  return true;
}

bool PairingExchange::VerifyPeerConfirmation(
    base::span<const uint8_t> confirmation) const {
  return finished_ && ConstantTimeEqual(confirmation, peer_confirmation_);
}

SessionHandshake::SessionHandshake() {
  X25519_keypair(public_key_.data(), private_key_.data());
}

SessionHandshake::~SessionHandshake() {
  OPENSSL_cleanse(private_key_.data(), private_key_.size());
}

// static
Key SessionHandshake::ClientMac(const Key& psk,
                                const std::string& client_id,
                                const std::string& server_id,
                                const Key& client_public) {
  // Ids have a fixed length, so the concatenation is unambiguous.
  std::vector<uint8_t> data;
  base::Extend(data, base::byte_span_from_cstring("PalmSend client v1"));
  base::Extend(data, base::as_byte_span(client_id));
  base::Extend(data, base::as_byte_span(server_id));
  base::Extend(data, base::span(client_public));
  return HmacSha256(psk, data);
}

std::optional<SessionHandshake::Keys> SessionHandshake::Derive(
    const Key& psk,
    const std::string& client_id,
    const std::string& server_id,
    const Key& client_public,
    const Key& server_public,
    bool is_client) const {
  Key shared;
  // Fails for low order points.
  if (!X25519(shared.data(), private_key_.data(),
              is_client ? server_public.data() : client_public.data())) {
    return std::nullopt;
  }
  std::vector<uint8_t> transcript;
  base::Extend(transcript, base::byte_span_from_cstring("PalmSend session v1"));
  base::Extend(transcript, base::as_byte_span(client_id));
  base::Extend(transcript, base::as_byte_span(server_id));
  base::Extend(transcript, base::span(client_public));
  base::Extend(transcript, base::span(server_public));
  const Key salt = HmacSha256(psk, transcript);
  Keys keys;
  keys.client_to_server = HkdfSha256(shared, salt, "client to server");
  keys.server_to_client = HkdfSha256(shared, salt, "server to client");
  keys.server_mac = HkdfSha256(shared, salt, "server confirmation");
  OPENSSL_cleanse(shared.data(), shared.size());
  return keys;
}

FrameCipher::FrameCipher(const Key& key) {
  CHECK(EVP_AEAD_CTX_init(ctx_.get(), EVP_aead_aes_256_gcm(), key.data(),
                          key.size(), kOverhead, nullptr));
}

FrameCipher::~FrameCipher() = default;

std::array<uint8_t, 12> FrameCipher::NextNonce() {
  std::array<uint8_t, 12> nonce = {};
  base::span(nonce).last<8>().copy_from(base::U64ToBigEndian(counter_++));
  return nonce;
}

bool FrameCipher::Seal(base::span<const uint8_t> in,
                       base::span<const uint8_t> aad,
                       base::span<uint8_t> out) {
  const auto nonce = NextNonce();
  size_t len = 0;
  return EVP_AEAD_CTX_seal(ctx_.get(), out.data(), &len, out.size(),
                           nonce.data(), nonce.size(), in.data(), in.size(),
                           aad.data(), aad.size()) &&
         len == in.size() + kOverhead;
}

std::optional<std::vector<uint8_t>> FrameCipher::Open(
    base::span<const uint8_t> in,
    base::span<const uint8_t> aad) {
  if (in.size() < kOverhead) {
    return std::nullopt;
  }
  const auto nonce = NextNonce();
  std::vector<uint8_t> out(in.size());
  size_t len = 0;
  if (!EVP_AEAD_CTX_open(ctx_.get(), out.data(), &len, out.size(), nonce.data(),
                         nonce.size(), in.data(), in.size(), aad.data(),
                         aad.size())) {
    return std::nullopt;
  }
  out.resize(len);
  return out;
}

}  // namespace palmsend
