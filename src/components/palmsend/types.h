// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_PALMSEND_TYPES_H_
#define COMPONENTS_PALMSEND_TYPES_H_

#include <stdint.h>

#include <array>
#include <string>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "net/base/ip_endpoint.h"

namespace palmsend {

// UDP discovery port and preferred TCP port.
inline constexpr uint16_t kDefaultPort = 47820;
inline constexpr int kProtocolVersion = 1;
inline constexpr size_t kMaxTextBytes = 1024 * 1024;
inline constexpr size_t kMaxFilesPerTransfer = 2000;
inline constexpr size_t kMaxTabs = 500;
inline constexpr size_t kMaxTabUrlBytes = 4096;
inline constexpr size_t kMaxTabTitleBytes = 256;

using Key = std::array<uint8_t, 32>;

// How this installation presents itself to other devices.
struct LocalDevice {
  std::string id;    // 32 lowercase hex characters.
  std::string name;  // User visible.
  std::string kind;  // "linux", "windows", "android".
};

// A paired device, as known by the engine.
struct Peer {
  Peer();
  Peer(const Peer&);
  Peer& operator=(const Peer&);
  ~Peer();

  std::string id;
  std::string name;
  std::string kind;
  Key key = {};
  // What this peer may send us. Anything else is refused before any payload is
  // accepted.
  bool allow_files = true;
  bool allow_links = true;
  bool allow_clipboard = true;
  // Whether this peer may see which tabs are open here.
  bool allow_tabs = true;
  // Last address a session succeeded with; a fallback for networks which drop
  // multicast.
  net::IPEndPoint last_endpoint;
};

// A tab open on some device.
struct OpenTab {
  std::string url;
  std::string title;
  bool incognito = false;
};

struct NearbyDevice {
  NearbyDevice();
  NearbyDevice(const NearbyDevice&);
  NearbyDevice& operator=(const NearbyDevice&);
  ~NearbyDevice();

  std::string id;
  std::string name;
  std::string kind;
  net::IPEndPoint endpoint;
  base::TimeTicks expires;
};

struct OutgoingFile {
  OutgoingFile();
  OutgoingFile(const OutgoingFile&);
  OutgoingFile(OutgoingFile&&);
  OutgoingFile& operator=(const OutgoingFile&);
  OutgoingFile& operator=(OutgoingFile&&);
  ~OutgoingFile();

  // A path or, on Android, a content:// URI.
  base::FilePath path;
  // Set instead of `path` when access can't be left for later, such as for
  // files shared by another Android app.
  scoped_refptr<base::RefCountedData<base::File>> opened;
  std::string name;
  std::string mime;
  int64_t size = -1;  // Filled in by the engine; -1 if the source can't tell.
};

enum class TransferState {
  kConnecting,
  kWaiting,  // For the receiving user's approval.
  kActive,
  kDone,
  kRejected,
  kCanceled,
  kFailed,
};

struct Transfer {
  Transfer();
  Transfer(const Transfer&);
  Transfer& operator=(const Transfer&);
  ~Transfer();

  bool finished() const { return state >= TransferState::kDone; }

  int id = 0;
  std::string peer_id;
  bool incoming = false;
  TransferState state = TransferState::kConnecting;
  std::string name;  // Of the first file.
  int file_count = 1;
  int64_t total_bytes = 0;  // -1 if unknown.
  int64_t done_bytes = 0;
  // Incoming only: where the (last) file ended up.
  base::FilePath path;
  std::string mime;
  std::string error;  // Machine readable, see engine.cc.
  base::Time time;
};

enum class PairError {
  kNone,
  kUnreachable,
  kNotPairing,   // The other device isn't showing a code.
  kWrongCode,
  kTooManyTries,
  kProtocol,
};

}  // namespace palmsend

#endif  // COMPONENTS_PALMSEND_TYPES_H_
