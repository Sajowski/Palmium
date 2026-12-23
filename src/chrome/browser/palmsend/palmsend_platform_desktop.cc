// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/notifications/notification_display_service.h"
#include "chrome/browser/notifications/notification_display_service_factory.h"
#include "chrome/browser/palmsend/palmsend_platform.h"
#include "chrome/browser/palmsend/palmsend_service.h"
#include "chrome/browser/palmsend/palmsend_strings.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/prefs/incognito_mode_prefs.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/singleton_tabs.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/webui_url_constants.h"
#include "components/policy/core/common/policy_pref_names.h"
#include "content/public/browser/web_contents.h"
#include "net/base/network_interfaces.h"
#include "ui/base/models/image_model.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/message_center/public/cpp/notification.h"
#include "ui/message_center/public/cpp/notification_delegate.h"

namespace palmsend::platform {

namespace {

// Links from other devices open in a regular profile's window.
Profile* GetProfile() {
  Profile* profile = ProfileManager::GetLastUsedProfileIfLoaded();
  return profile ? profile->GetOriginalProfile() : nullptr;
}

std::string RequestNotificationId(int id) {
  return "palmsend-request-" + base::NumberToString(id);
}

void Display(const std::string& id,
             const std::u16string& title,
             const std::u16string& body,
             message_center::RichNotificationData data,
             base::RepeatingCallback<void(std::optional<int>)> on_click) {
  Profile* profile = GetProfile();
  if (!profile) {
    return;
  }
  message_center::Notification notification(
      message_center::NOTIFICATION_TYPE_SIMPLE, id, title, body,
      ui::ImageModel(), u"PalmSend", GURL(chrome::kChromeUIPalmSendURL),
      message_center::NotifierId(message_center::NotifierType::SYSTEM_COMPONENT,
                                 "palmsend"),
      data,
      base::MakeRefCounted<message_center::HandleNotificationClickDelegate>(
          std::move(on_click)));
  NotificationDisplayServiceFactory::GetForProfile(profile)->Display(
      NotificationHandler::Type::TRANSIENT, notification, nullptr);
}

}  // namespace

std::string GetDeviceKind() {
#if BUILDFLAG(IS_WIN)
  return "windows";
#else
  return "linux";
#endif
}

std::string GetDefaultDeviceName() {
  static const base::NoDestructor<std::string> name(net::GetHostName());
  return name->empty() ? "Palmium" : *name;
}

base::FilePath GetDefaultDirectory() {
  if (Profile* profile = GetProfile()) {
    return DownloadPrefs::FromBrowserContext(profile)->DownloadPath();
  }
  base::FilePath path;
  base::PathService::Get(chrome::DIR_DEFAULT_DOWNLOADS, &path);
  return path;
}

std::unique_ptr<FileSink> CreateSink(const base::FilePath& directory,
                                     const std::string& name,
                                     const std::string& mime) {
  return CreateDiskFileSink(directory, name, mime);
}

void RequestPermissions() {}

bool CanOpenUrl() {
  return true;
}

void OpenUrl(const GURL& url, bool incognito) {
  Profile* profile = GetProfile();
  if (!profile) {
    return;
  }
  if (incognito) {
    // Never falls back to a regular tab, which would end up in the history.
    if (IncognitoModePrefs::GetAvailability(profile) ==
        policy::IncognitoModeAvailability::kDisabled) {
      return;
    }
    profile = profile->GetPrimaryOTRProfile(/*create_if_needed=*/true);
  }
  NavigateParams params(profile, url, ui::PAGE_TRANSITION_LINK);
  params.disposition = ui::mojom::WindowOpenDisposition::kNewForegroundTab;
  Navigate(&params);
}

std::optional<std::vector<OpenTab>> GetOpenTabs(bool include_incognito) {
  std::vector<OpenTab> tabs;
  // The most recently used window first.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [&](BrowserWindowInterface* browser) {
        // Includes guest windows.
        const bool incognito = browser->GetProfile()->IsOffTheRecord();
        if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
            (incognito && !include_incognito)) {
          return true;
        }
        const TabStripModel* model = browser->GetTabStripModel();
        for (int i = 0; i < model->count(); ++i) {
          content::WebContents* contents = model->GetWebContentsAt(i);
          tabs.push_back({contents->GetLastCommittedURL().spec(),
                          base::UTF16ToUTF8(contents->GetTitle()), incognito});
        }
        return true;
      });
  return tabs;
}

void OpenPalmSendPage() {
  if (Profile* profile = GetProfile()) {
    ShowSingletonTab(profile, GURL(chrome::kChromeUIPalmSendURL));
  }
}

void OpenFile(const base::FilePath& path, const std::string& mime) {
  if (Profile* profile = GetProfile()) {
    platform_util::OpenItem(profile, path, platform_util::OPEN_FILE,
                            platform_util::OpenOperationCallback());
  }
}

void ShowInFolder(const base::FilePath& path) {
  if (Profile* profile = GetProfile()) {
    platform_util::ShowItemInFolder(profile, path);
  }
}

void ShowRequest(int id,
                 const std::u16string& title,
                 const std::u16string& body,
                 const GURL& link) {
  const bool is_link = link.is_valid();
  message_center::RichNotificationData data;
  data.never_timeout = !is_link;
  if (is_link) {
    data.buttons.emplace_back(GetString(Str::kOpen));
  } else {
    data.buttons.emplace_back(GetString(Str::kAccept));
    data.buttons.emplace_back(GetString(Str::kReject));
  }
  Display(RequestNotificationId(id), title, body, std::move(data),
          base::BindRepeating(
              [](int id, bool is_link, std::optional<int> button) {
                PalmSendService* service = PalmSendService::Get();
                if (!service) {
                  return;
                }
                if (button || is_link) {
                  service->AnswerRequest(id, button.value_or(0) == 0);
                } else {
                  // Clicking a file request isn't consent yet.
                  OpenPalmSendPage();
                }
              },
              id, is_link));
}

void HideRequest(int id) {
  if (Profile* profile = GetProfile()) {
    NotificationDisplayServiceFactory::GetForProfile(profile)->Close(
        NotificationHandler::Type::TRANSIENT, RequestNotificationId(id));
  }
}

void ShowInfo(const std::u16string& title, const std::u16string& body) {
  Display("palmsend-info", title, body, message_center::RichNotificationData(),
          base::BindRepeating(
              [](std::optional<int> button) { OpenPalmSendPage(); }));
}

void UpdateStatus(const Status& status) {}

}  // namespace palmsend::platform
