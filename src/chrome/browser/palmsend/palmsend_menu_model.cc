// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/palmsend/palmsend_menu_model.h"

#include "base/memory/ptr_util.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/palmsend/palmsend_platform.h"
#include "chrome/browser/palmsend/palmsend_service.h"
#include "chrome/browser/palmsend/palmsend_strings.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_id.h"

namespace palmsend {

namespace {
constexpr size_t kMaxDevices =
    IDC_PALMSEND_DEVICE_LAST - IDC_PALMSEND_DEVICE_FIRST + 1;
}  // namespace

// static
std::unique_ptr<ui::SimpleMenuModel> PalmSendMenuModel::AddTo(
    ui::SimpleMenuModel* menu,
    Links links) {
  std::erase_if(links, [](const auto& link) {
    return !PalmSendService::CanSendUrl(link.first);
  });
  if (links.empty() || !PalmSendService::Get()) {
    return nullptr;
  }
  auto model = base::WrapUnique(new PalmSendMenuModel(std::move(links)));
  menu->AddSubMenu(IDC_PALMSEND_MENU, GetString(Str::kMenuTitle), model.get());
  menu->SetIcon(menu->GetItemCount() - 1,
                ui::ImageModel::FromVectorIcon(kPalmsendIcon,
                                               ui::kColorMenuIcon, 16));
  return model;
}

PalmSendMenuModel::PalmSendMenuModel(Links links)
    : ui::SimpleMenuModel(this), links_(std::move(links)) {
  for (const auto& target : PalmSendService::Get()->GetTargets()) {
    if (devices_.size() == kMaxDevices) {
      break;
    }
    const std::u16string name = base::UTF8ToUTF16(target.name);
    // Offline devices stay enabled: discovery doesn't work on every network,
    // while the last known address might.
    AddItem(IDC_PALMSEND_DEVICE_FIRST + static_cast<int>(devices_.size()),
            target.online ? name : GetString(Str::kMenuOffline, name));
    devices_.push_back(target.id);
  }
  if (!devices_.empty()) {
    AddSeparator(ui::NORMAL_SEPARATOR);
  }
  AddItem(IDC_PALMSEND_ADD_DEVICE, GetString(Str::kMenuAddDevice));
}

PalmSendMenuModel::~PalmSendMenuModel() = default;

void PalmSendMenuModel::ExecuteCommand(int command_id, int event_flags) {
  if (command_id == IDC_PALMSEND_ADD_DEVICE) {
    platform::OpenPalmSendPage();
    return;
  }
  const size_t index = command_id - IDC_PALMSEND_DEVICE_FIRST;
  PalmSendService* service = PalmSendService::Get();
  if (!service || index >= devices_.size()) {
    return;
  }
  for (const auto& [url, title] : links_) {
    service->SendLink(devices_[index], url, title);
  }
}

}  // namespace palmsend
