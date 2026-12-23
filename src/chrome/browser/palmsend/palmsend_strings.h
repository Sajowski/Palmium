// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_PALMSEND_PALMSEND_STRINGS_H_
#define CHROME_BROWSER_PALMSEND_PALMSEND_STRINGS_H_

#include <string>
#include <string_view>

namespace palmsend {

enum class Str {
  kTooltip,
  kTooltipNearby,       // $1: device names
  kTooltipActive,
  kMenuTitle,
  kMenuOffline,         // $1: device name
  kMenuAddDevice,
  kNotifyFiles,         // $1: device name
  kNotifyFilesBody,     // $1: file name(s)
  kNotifyLink,          // $1: device name
  kNotifyText,          // $1: device name
  kNotifyReceived,      // $1: device name
  kNotifyPaired,        // $1: device name
  kNotifySendFailed,    // $1: device name
  kNotifySendBlocked,   // $1: device name
  kNotifySent,          // $1: device name
  kMoreFiles,           // $1: file name, $2: number of others
  kAccept,
  kReject,
  kOpen,
  kServiceTitle,
  kServiceBody,
  kServiceTransfer,
  kSendClipboard,
  kTurnOff,
  kChooseDevice,
  kNoDevices,
  kClipboardEmpty,
  kChannelRequests,
  kChannelService,
};

// PalmSend's texts for native UI, in Polish or English depending on the browser
// language. (Not in .grd files, as those are regenerated on every Chromium
// update.)
std::u16string GetString(Str id,
                         std::u16string_view arg1 = {},
                         std::u16string_view arg2 = {});

}  // namespace palmsend

#endif  // CHROME_BROWSER_PALMSEND_PALMSEND_STRINGS_H_
