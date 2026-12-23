// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <jni.h>
#include <unistd.h>

#include <utility>
#include <vector>

#include "base/android/jni_android.h"
#include "base/android/jni_string.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/memory/ref_counted.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/android/tab_android.h"
#include "chrome/browser/palmsend/palmsend_platform.h"
#include "chrome/browser/palmsend/palmsend_service.h"
#include "chrome/browser/palmsend/palmsend_strings.h"
#include "chrome/browser/ui/android/tab_model/tab_model.h"
#include "chrome/browser/ui/android/tab_model/tab_model_list.h"
#include "chrome/common/webui_url_constants.h"
#include "third_party/jni_zero/default_conversions.h"

// Must come after headers that specialize FromJniType() / ToJniType().
#include "chrome/android/chrome_jni_headers/PalmSendBridge_jni.h"

namespace palmsend {

namespace platform {

namespace {

// Writes to a pending entry in Downloads, or to a folder the user picked.
class ContentFileSink : public FileSink {
 public:
  ContentFileSink(std::string uri, base::ScopedFD fd)
      : uri_(std::move(uri)), file_(std::move(fd)) {}

  ~ContentFileSink() override {
    if (!finished_) {
      file_.Close();
      Java_PalmSendBridge_deleteFile(jni_zero::AttachCurrentThread(), uri_);
    }
  }

  bool Write(base::span<const uint8_t> data) override {
    return file_.WriteAtCurrentPosAndCheck(data);
  }

  base::FilePath Finish() override {
    const bool flushed = file_.Flush();
    file_.Close();
    if (!flushed || !Java_PalmSendBridge_finishFile(
                        jni_zero::AttachCurrentThread(), uri_)) {
      return base::FilePath();
    }
    finished_ = true;
    return base::FilePath(uri_);
  }

 private:
  const std::string uri_;
  base::File file_;
  bool finished_ = false;
};

JNIEnv* Env() {
  return jni_zero::AttachCurrentThread();
}

}  // namespace

std::string GetDeviceKind() {
  return "android";
}

std::string GetDefaultDeviceName() {
  return Java_PalmSendBridge_getDeviceName(Env());
}

base::FilePath GetDefaultDirectory() {
  return base::FilePath();  // Downloads, through MediaStore.
}

std::unique_ptr<FileSink> CreateSink(const base::FilePath& directory,
                                     const std::string& name,
                                     const std::string& mime) {
  std::string uri = Java_PalmSendBridge_createFile(
      Env(), directory.value(), SanitizeFileName(name).value(), mime);
  if (uri.empty()) {
    return nullptr;
  }
  base::ScopedFD fd(Java_PalmSendBridge_openFile(Env(), uri));
  if (!fd.is_valid()) {
    Java_PalmSendBridge_deleteFile(Env(), uri);
    return nullptr;
  }
  return std::make_unique<ContentFileSink>(std::move(uri), std::move(fd));
}

bool CanOpenUrl() {
  return Java_PalmSendBridge_canOpenUrl(Env());
}

void RequestPermissions() {
  Java_PalmSendBridge_requestPermissions(Env());
}

void OpenUrl(const GURL& url, bool incognito) {
  Java_PalmSendBridge_openUrl(Env(), url.spec(), incognito);
}

std::optional<std::vector<OpenTab>> GetOpenTabs(bool include_incognito) {
  std::vector<OpenTab> tabs;
  bool any_window = false;
  TabModelList::ForEachAll([&](TabModel* model) {
    if (model->GetTabModelType() != TabModel::TabModelType::kStandard &&
        model->GetTabModelType() != TabModel::TabModelType::kHeadless) {
      return true;
    }
    any_window = true;
    const bool incognito = model->IsOffTheRecord();
    if (incognito && !include_incognito) {
      return true;
    }
    for (int i = 0; i < model->GetTabCount(); ++i) {
      // Works for tabs which aren't loaded, too.
      if (const TabAndroid* tab = model->GetTabAt(i)) {
        tabs.push_back({tab->GetURL().spec(),
                        base::UTF16ToUTF8(tab->GetTitle()), incognito});
      }
    }
    return true;
  });
  // Once Android has closed the window, only the service is left.
  return any_window ? std::make_optional(std::move(tabs)) : std::nullopt;
}

std::optional<ThemeColors> GetThemeColors() {
  const std::vector<int32_t> colors = Java_PalmSendBridge_getThemeColors(Env());
  if (colors.size() != 3) {
    return std::nullopt;
  }
  return ThemeColors{static_cast<SkColor>(colors[0]),
                     static_cast<SkColor>(colors[1]),
                     static_cast<SkColor>(colors[2])};
}

void OpenPalmSendPage() {
  Java_PalmSendBridge_openUrl(Env(), std::string(chrome::kChromeUIPalmSendURL),
                              /*incognito=*/false);
}

void OpenFile(const base::FilePath& path, const std::string& mime) {
  Java_PalmSendBridge_viewFile(Env(), path.value(), mime);
}

void ShowInFolder(const base::FilePath& path) {}

void ShowRequest(int id,
                 const std::u16string& title,
                 const std::u16string& body,
                 const GURL& link) {
  Java_PalmSendBridge_showRequest(
      Env(), id, title, body, link.is_valid() ? link.spec() : std::string(),
      GetString(link.is_valid() ? Str::kOpen : Str::kAccept),
      GetString(Str::kReject), GetString(Str::kChannelRequests));
}

void HideRequest(int id) {
  Java_PalmSendBridge_hideRequest(Env(), id);
}

void ShowInfo(const std::u16string& title, const std::u16string& body) {
  Java_PalmSendBridge_showInfo(Env(), title, body,
                               GetString(Str::kChannelRequests));
}

void UpdateStatus(const Status& status) {
  Java_PalmSendBridge_updateStatus(
      Env(), status.running, status.background, status.transferring,
      status.progress,
      status.transferring
          ? GetString(Str::kServiceTransfer,
                      base::UTF8ToUTF16(status.transfer_name))
          : GetString(Str::kServiceTitle),
      status.transferring ? std::u16string() : GetString(Str::kServiceBody),
      GetString(Str::kSendClipboard), GetString(Str::kTurnOff),
      GetString(Str::kChannelService));
}

}  // namespace platform

static void JNI_PalmSendBridge_Start(JNIEnv* env, bool foreground) {
  PalmSendService::Get()->SetForeground(foreground);
}

static void JNI_PalmSendBridge_SetForeground(JNIEnv* env, bool foreground) {
  PalmSendService::Get()->SetForeground(foreground);
}

static void JNI_PalmSendBridge_SetSourcePage(JNIEnv* env,
                                             const std::string& url,
                                             const std::u16string& title) {
  PalmSendService::Get()->SetSourcePage(GURL(url), title);
}

static bool JNI_PalmSendBridge_IsLiveClipboardOn(JNIEnv* env) {
  return PalmSendService::Get()->live_clipboard();
}

static void JNI_PalmSendBridge_OnClipboardText(JNIEnv* env,
                                               const std::u16string& text) {
  PalmSendService::Get()->OnLocalClipboardText(text);
}

static void JNI_PalmSendBridge_AnswerRequest(JNIEnv* env,
                                             int32_t id,
                                             bool accept) {
  PalmSendService::Get()->AnswerRequest(id, accept);
}

static void JNI_PalmSendBridge_TurnOffBackground(JNIEnv* env) {
  PalmSendService::Get()->SetBackground(false);
}

static std::vector<std::u16string> JNI_PalmSendBridge_GetTargets(JNIEnv* env) {
  std::vector<std::u16string> result;
  for (const auto& target : PalmSendService::Get()->GetTargets()) {
    const std::u16string name = base::UTF8ToUTF16(target.name);
    result.push_back(base::UTF8ToUTF16(target.id));
    result.push_back(target.online ? name
                                   : GetString(Str::kMenuOffline, name));
  }
  return result;
}

static std::vector<std::u16string> JNI_PalmSendBridge_GetShareStrings(
    JNIEnv* env) {
  return {GetString(Str::kChooseDevice), GetString(Str::kNoDevices),
          GetString(Str::kClipboardEmpty)};
}

static void JNI_PalmSendBridge_Refresh(JNIEnv* env) {
  PalmSendService::Get()->Refresh();
}

static void JNI_PalmSendBridge_SendLink(JNIEnv* env,
                                        const std::string& peer,
                                        const std::string& url,
                                        const std::u16string& title) {
  PalmSendService::Get()->SendLink(peer, GURL(url), title);
}

static void JNI_PalmSendBridge_SendText(JNIEnv* env,
                                        const std::string& peer,
                                        const std::u16string& text) {
  PalmSendService::Get()->SendText(peer, text);
}

static void JNI_PalmSendBridge_SendFiles(
    JNIEnv* env,
    const std::string& peer,
    const std::vector<int32_t>& fds,
    const std::vector<std::string>& names,
    const std::vector<std::string>& mimes,
    const std::vector<int64_t>& sizes) {
  std::vector<OutgoingFile> files;
  for (size_t i = 0; i < fds.size(); ++i) {
    OutgoingFile file;
    file.opened = base::MakeRefCounted<base::RefCountedData<base::File>>(
        base::File(base::ScopedFD(fds[i])));
    file.name = names[i];
    file.mime = mimes[i];
    file.size = sizes[i];
    files.push_back(std::move(file));
  }
  PalmSendService::Get()->SendFiles(peer, std::move(files));
}

}  // namespace palmsend

DEFINE_JNI(PalmSendBridge)
