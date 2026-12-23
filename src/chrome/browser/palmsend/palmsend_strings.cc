// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/palmsend/palmsend_strings.h"

#include <vector>

#include "base/strings/string_util.h"
#include "chrome/browser/browser_process.h"

namespace palmsend {

namespace {

const char16_t* Lookup(Str id, bool pl) {
  switch (id) {
    case Str::kTooltip:
      return pl ? u"PalmSend – wyślij na inne urządzenie"
                : u"PalmSend – send to another device";
    case Str::kTooltipNearby:
      return pl ? u"PalmSend – w pobliżu: $1" : u"PalmSend – nearby: $1";
    case Str::kTooltipActive:
      return pl ? u"PalmSend – trwa przesyłanie" : u"PalmSend – transferring";
    case Str::kMenuTitle:
      return pl ? u"Wyślij przez PalmSend" : u"Send with PalmSend";
    case Str::kMenuOffline:
      return pl ? u"$1 (niedostępne)" : u"$1 (offline)";
    case Str::kMenuAddDevice:
      return pl ? u"Połącz nowe urządzenie…" : u"Connect a new device…";
    case Str::kNotifyFiles:
      return pl ? u"$1 chce wysłać plik" : u"$1 wants to send a file";
    case Str::kNotifyFilesBody:
      return u"$1";
    case Str::kNotifyLink:
      return pl ? u"Link z urządzenia $1" : u"Link from $1";
    case Str::kNotifyText:
      return pl ? u"Skopiowano tekst z urządzenia $1" : u"Copied text from $1";
    case Str::kNotifyReceived:
      return pl ? u"Odebrano z urządzenia $1" : u"Received from $1";
    case Str::kNotifyPaired:
      return pl ? u"Połączono z urządzeniem $1" : u"Connected to $1";
    case Str::kNotifySendFailed:
      return pl ? u"Nie udało się wysłać do $1" : u"Couldn’t send to $1";
    case Str::kNotifySendBlocked:
      return pl ? u"$1 nie przyjmuje takich treści"
                : u"$1 doesn’t accept this kind of content";
    case Str::kNotifySent:
      return pl ? u"Wysłano do $1" : u"Sent to $1";
    case Str::kMoreFiles:
      return pl ? u"$1 i jeszcze $2" : u"$1 and $2 more";
    case Str::kAccept:
      return pl ? u"Przyjmij" : u"Accept";
    case Str::kReject:
      return pl ? u"Odrzuć" : u"Decline";
    case Str::kOpen:
      return pl ? u"Otwórz" : u"Open";
    case Str::kServiceTitle:
      return pl ? u"PalmSend jest gotowy" : u"PalmSend is ready";
    case Str::kServiceBody:
      return pl ? u"Odbiera pliki, linki i tekst z Twoich urządzeń"
                : u"Receiving files, links and text from your devices";
    case Str::kServiceTransfer:
      return pl ? u"Przesyłanie: $1" : u"Transferring: $1";
    case Str::kSendClipboard:
      return pl ? u"Wyślij schowek" : u"Send clipboard";
    case Str::kTurnOff:
      return pl ? u"Wyłącz" : u"Turn off";
    case Str::kChooseDevice:
      return pl ? u"Wyślij do…" : u"Send to…";
    case Str::kNoDevices:
      return pl ? u"Najpierw połącz urządzenie w PalmSend"
                : u"Connect a device in PalmSend first";
    case Str::kClipboardEmpty:
      return pl ? u"W schowku nie ma tekstu" : u"There’s no text to send";
    case Str::kChannelRequests:
      return pl ? u"PalmSend: przychodzące" : u"PalmSend: incoming";
    case Str::kChannelService:
      return pl ? u"PalmSend: praca w tle" : u"PalmSend: background";
  }
}

}  // namespace

std::u16string GetString(Str id,
                         std::u16string_view arg1,
                         std::u16string_view arg2) {
  const bool pl = g_browser_process &&
                  g_browser_process->GetApplicationLocale().starts_with("pl");
  return base::ReplaceStringPlaceholders(
      Lookup(id, pl),
      std::vector<std::u16string>{std::u16string(arg1), std::u16string(arg2)},
      nullptr);
}

}  // namespace palmsend
