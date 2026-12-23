// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_WEBUI_PALMSEND_PALMSEND_UI_H_
#define CHROME_BROWSER_UI_WEBUI_PALMSEND_PALMSEND_UI_H_

#include <string_view>

#include "build/build_config.h"
#include "chrome/common/webui_url_constants.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"
#include "content/public/common/url_constants.h"

#if !BUILDFLAG(IS_ANDROID)
#include "chrome/browser/ui/webui/top_chrome/top_chrome_web_ui_controller.h"
#include "chrome/browser/ui/webui/top_chrome/top_chrome_webui_config.h"
#endif

// chrome://palmsend: devices, pairing, rules and transfers, on all platforms.
class PalmSendUI : public content::WebUIController {
 public:
  explicit PalmSendUI(content::WebUI* web_ui);
  PalmSendUI(const PalmSendUI&) = delete;
  PalmSendUI& operator=(const PalmSendUI&) = delete;
  ~PalmSendUI() override;
};

class PalmSendUIConfig : public content::DefaultWebUIConfig<PalmSendUI> {
 public:
  PalmSendUIConfig()
      : DefaultWebUIConfig(content::kChromeUIScheme,
                           chrome::kChromeUIPalmSendHost) {}
};

#if !BUILDFLAG(IS_ANDROID)
// The compact version of the same page in the toolbar button's bubble.
class PalmSendPanelUI : public TopChromeWebUIController {
 public:
  explicit PalmSendPanelUI(content::WebUI* web_ui);
  PalmSendPanelUI(const PalmSendPanelUI&) = delete;
  PalmSendPanelUI& operator=(const PalmSendPanelUI&) = delete;
  ~PalmSendPanelUI() override;

  static constexpr std::string_view GetWebUIName() { return "PalmSend"; }

 private:
  WEB_UI_CONTROLLER_TYPE_DECL();
};

class PalmSendPanelUIConfig
    : public DefaultTopChromeWebUIConfig<PalmSendPanelUI> {
 public:
  PalmSendPanelUIConfig()
      : DefaultTopChromeWebUIConfig(content::kChromeUIScheme,
                                    chrome::kChromeUIPalmSendPanelHost) {}
  bool ShouldAutoResizeHost() override;
};
#endif  // !BUILDFLAG(IS_ANDROID)

#endif  // CHROME_BROWSER_UI_WEBUI_PALMSEND_PALMSEND_UI_H_
