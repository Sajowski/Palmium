// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_PALMSEND_CRYPTO_H_
#define COMPONENTS_PALMSEND_CRYPTO_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "components/palmsend/types.h"
#include "third_party/boringssl/src/include/openssl/aead.h"
#include "third_party/boringssl/src/include/openssl/curve25519.h"

namespace palmsend {

Key HkdfSha256(base::span<const uint8_t> secret,
               base::span<const uint8_t> salt,
               std::string_view info);
Key HmacSha256(base::span<const uint8_t> key, base::span<const uint8_t> data);
bool ConstantTimeEqual(base::span<const uint8_t> a,
                       base::span<const uint8_t> b);

// One password authenticated key exchange (SPAKE2) turning the short code shown
// on one device into a strong key shared by both. An eavesdropper learns
// nothing about the code, and an active attacker can test one guess per run.
class PairingExchange {
 public:
  enum class Role { kInitiator, kResponder };

  PairingExchange(Role role,
                  const std::string& initiator_id,
                  const std::string& responder_id);
  PairingExchange(const PairingExchange&) = delete;
  PairingExchange& operator=(const PairingExchange&) = delete;
  ~PairingExchange();

  // Returns the message for the other side; empty on failure.
  std::vector<uint8_t> Start(std::string_view code);
  // Must be called once, after Start(). The keys are only trustworthy after
  // VerifyPeerConfirmation() has succeeded.
  bool Finish(base::span<const uint8_t> peer_message);

  const Key& confirmation() const { return my_confirmation_; }
  bool VerifyPeerConfirmation(base::span<const uint8_t> confirmation) const;
  const Key& key() const { return key_; }

 private:
  const Role role_;
  bssl::UniquePtr<SPAKE2_CTX> ctx_;
  bool finished_ = false;
  Key my_confirmation_ = {};
  Key peer_confirmation_ = {};
  Key key_ = {};
};

// The key schedule of a session between two paired devices: an ephemeral
// X25519 exchange authenticated by the pairing key, equivalent to Noise NNpsk0.
// Recorded traffic stays unreadable even if the pairing key leaks later.
class SessionHandshake {
 public:
  SessionHandshake();
  SessionHandshake(const SessionHandshake&) = delete;
  SessionHandshake& operator=(const SessionHandshake&) = delete;
  ~SessionHandshake();

  const Key& public_key() const { return public_key_; }

  struct Keys {
    Key client_to_server;
    Key server_to_client;
    Key server_mac;  // Proves to the client that the server knows the PSK.
  };

  // Proof, sent in the first message, that the client knows the pairing key.
  static Key ClientMac(const Key& psk,
                       const std::string& client_id,
                       const std::string& server_id,
                       const Key& client_public);

  std::optional<Keys> Derive(const Key& psk,
                             const std::string& client_id,
                             const std::string& server_id,
                             const Key& client_public,
                             const Key& server_public,
                             bool is_client) const;

 private:
  Key private_key_;
  Key public_key_;
};

// Seals or opens the consecutive frames of one direction of a session. The
// implicit counter nonce makes replayed, dropped or reordered frames fail.
class FrameCipher {
 public:
  explicit FrameCipher(const Key& key);
  FrameCipher(const FrameCipher&) = delete;
  FrameCipher& operator=(const FrameCipher&) = delete;
  ~FrameCipher();

  static constexpr size_t kOverhead = 16;

  // `out` must be `in.size() + kOverhead` long.
  bool Seal(base::span<const uint8_t> in,
            base::span<const uint8_t> aad,
            base::span<uint8_t> out);
  std::optional<std::vector<uint8_t>> Open(base::span<const uint8_t> in,
                                           base::span<const uint8_t> aad);

 private:
  std::array<uint8_t, 12> NextNonce();

  bssl::ScopedEVP_AEAD_CTX ctx_;
  uint64_t counter_ = 0;
};

}  // namespace palmsend

#endif  // COMPONENTS_PALMSEND_CRYPTO_H_
