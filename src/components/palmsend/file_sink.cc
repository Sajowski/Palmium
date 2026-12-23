// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/palmsend/file_sink.h"

#include "base/files/file.h"
#include "base/files/file_util.h"
#include "build/build_config.h"
#include "net/base/filename_util.h"
#include "url/gurl.h"

namespace palmsend {

namespace {

class DiskFileSink : public FileSink {
 public:
  DiskFileSink(const base::FilePath& directory, const base::FilePath& name)
      : target_(directory.Append(name)),
        temporary_(base::GetUniquePath(
            target_.AddExtensionASCII(".palmpart"))),
        file_(temporary_, base::File::FLAG_CREATE | base::File::FLAG_WRITE) {}

  ~DiskFileSink() override {
    if (!finished_ && file_.created()) {
      file_.Close();
      base::DeleteFile(temporary_);
    }
  }

  bool valid() const { return file_.IsValid(); }

  // FileSink:
  bool Write(base::span<const uint8_t> data) override {
    return file_.WriteAtCurrentPosAndCheck(data);
  }

  base::FilePath Finish() override {
    file_.Close();
    const base::FilePath path = base::GetUniquePath(target_);
    if (path.empty() || !base::Move(temporary_, path)) {
      return base::FilePath();
    }
    finished_ = true;
#if BUILDFLAG(IS_WIN)
    // Mark of the Web: Windows warns before running received programs, exactly
    // like for downloads.
    base::WriteFile(base::FilePath(path.value() + L":Zone.Identifier"),
                    "[ZoneTransfer]\r\nZoneId=3\r\n");
#endif
    return path;
  }

 private:
  const base::FilePath target_;
  const base::FilePath temporary_;
  base::File file_;
  bool finished_ = false;
};

}  // namespace

base::FilePath SanitizeFileName(const std::string& name) {
  // Senders on other platforms may use either separator.
  const size_t slash = name.find_last_of("/\\");
  const std::string base_name =
      slash == std::string::npos ? name : name.substr(slash + 1);
  return net::GenerateFileName(GURL(), /*content_disposition=*/std::string(),
                               /*referrer_charset=*/std::string(), base_name,
                               /*mime_type=*/std::string(), "palmsend");
}

std::unique_ptr<FileSink> CreateDiskFileSink(const base::FilePath& directory,
                                             const std::string& name,
                                             const std::string& mime) {
  if (!base::CreateDirectory(directory)) {
    return nullptr;
  }
  auto sink =
      std::make_unique<DiskFileSink>(directory, SanitizeFileName(name));
  return sink->valid() ? std::move(sink) : nullptr;
}

}  // namespace palmsend
