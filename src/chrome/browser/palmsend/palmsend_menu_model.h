// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_PALMSEND_PALMSEND_MENU_MODEL_H_
#define CHROME_BROWSER_PALMSEND_PALMSEND_MENU_MODEL_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ui/menus/simple_menu_model.h"
#include "url/gurl.h"

namespace palmsend {

// "Send with PalmSend" in context menus: one item per paired device.
class PalmSendMenuModel : public ui::SimpleMenuModel,
                          public ui::SimpleMenuModel::Delegate {
 public:
  using Links = std::vector<std::pair<GURL, std::u16string>>;

  // Adds the submenu to `menu` and returns it; the caller keeps it alive. Null,
  // with nothing added, if none of `links` can be sent.
  static std::unique_ptr<ui::SimpleMenuModel> AddTo(ui::SimpleMenuModel* menu,
                                                    Links links);

  PalmSendMenuModel(const PalmSendMenuModel&) = delete;
  PalmSendMenuModel& operator=(const PalmSendMenuModel&) = delete;
  ~PalmSendMenuModel() override;

  // ui::SimpleMenuModel::Delegate:
  void ExecuteCommand(int command_id, int event_flags) override;

 private:
  explicit PalmSendMenuModel(Links links);

  const Links links_;
  std::vector<std::string> devices_;
};

}  // namespace palmsend

#endif  // CHROME_BROWSER_PALMSEND_PALMSEND_MENU_MODEL_H_
