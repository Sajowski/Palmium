// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_PALMSEND_FILE_SINK_H_
#define COMPONENTS_PALMSEND_FILE_SINK_H_

#include <memory>
#include <string>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"

namespace palmsend {

// Where one incoming file is written. Destroying an unfinished sink discards
// what was written so far.
class FileSink {
 public:
  virtual ~FileSink() = default;
  virtual bool Write(base::span<const uint8_t> data) = 0;
  // Publishes the complete file and returns where it is; empty on failure.
  virtual base::FilePath Finish() = 0;
};

// Runs on the engine's thread. Returns null on failure.
using FileSinkFactory = base::RepeatingCallback<std::unique_ptr<FileSink>(
    const base::FilePath& directory,
    const std::string& name,
    const std::string& mime)>;

// Reduces a name sent by another device to a safe file name: no directories, no
// hidden files, nothing the platform reserves.
base::FilePath SanitizeFileName(const std::string& name);

// Writes to a temporary name in `directory`, then renames without ever
// overwriting an existing file.
std::unique_ptr<FileSink> CreateDiskFileSink(const base::FilePath& directory,
                                             const std::string& name,
                                             const std::string& mime);

}  // namespace palmsend

#endif  // COMPONENTS_PALMSEND_FILE_SINK_H_
