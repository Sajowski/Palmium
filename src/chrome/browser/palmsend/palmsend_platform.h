// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_PALMSEND_PALMSEND_PLATFORM_H_
#define CHROME_BROWSER_PALMSEND_PALMSEND_PLATFORM_H_

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "build/build_config.h"
#include "components/palmsend/file_sink.h"
#include "components/palmsend/types.h"
#include "third_party/skia/include/core/SkColor.h"
#include "url/gurl.h"

// What PalmSend needs from the platform; implemented separately for desktop and
// Android. Everything runs on the UI thread unless noted.
namespace palmsend::platform {

struct Status {
  bool enabled = false;
  bool running = false;
  bool background = false;  // The user wants PalmSend running in background.
  bool transferring = false;
  int progress = -1;  // Percent; -1 if unknown.
  std::string transfer_name;
};

std::string GetDeviceKind();
std::string GetDefaultDeviceName();
base::FilePath GetDefaultDirectory();
// Runs on the engine's thread.
std::unique_ptr<FileSink> CreateSink(const base::FilePath& directory,
                                     const std::string& name,
                                     const std::string& mime);

// Asks for the permissions PalmSend needs; Android only.
void RequestPermissions();

// Whether the system lets us open a tab right now. Android ignores attempts
// made in the background.
bool CanOpenUrl();
void OpenUrl(const GURL& url, bool incognito = false);
// The web pages open in this browser's tabs, or nullopt if it only runs in the
// background and so doesn't know.
std::optional<std::vector<OpenTab>> GetOpenTabs(bool include_incognito);

// What the colors of PalmSend's pages are derived from.
struct ThemeColors {
  SkColor background;
  SkColor text;
  SkColor accent;
};
#if BUILDFLAG(IS_ANDROID)
std::optional<ThemeColors> GetThemeColors();
#endif
void OpenPalmSendPage();
void OpenFile(const base::FilePath& path, const std::string& mime);
void ShowInFolder(const base::FilePath& path);

// Asks about request `id`, a link if `link` is valid; answered through PalmSendService::AnswerRequest().
void ShowRequest(int id,
                 const std::u16string& title,
                 const std::u16string& body,
                 const GURL& link);
void HideRequest(int id);
void ShowInfo(const std::u16string& title, const std::u16string& body);

// Called whenever something in `status` may have changed.
void UpdateStatus(const Status& status);

}  // namespace palmsend::platform

#endif  // CHROME_BROWSER_PALMSEND_PALMSEND_PLATFORM_H_
