// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/webui/palmsend/palmsend_ui.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/palmsend/palmsend_platform.h"
#include "chrome/browser/palmsend/palmsend_service.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/grit/browser_resources.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "ui/gfx/color_utils.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/select_file_policy.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/webui/webui_allowlist.h"
#include "url/gurl.h"
#include "url/origin.h"

#if !BUILDFLAG(IS_ANDROID)
#include "chrome/browser/themes/theme_service.h"
#include "chrome/browser/themes/theme_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/webui/webui_embedding_context.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/base/base_window.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#endif

namespace {

using palmsend::PalmSendService;

// Picks files or a folder. Owns itself, as opening the dialog closes the
// toolbar bubble which asked for it.
class Picker : public ui::SelectFileDialog::Listener {
 public:
  using Callback =
      base::OnceCallback<void(const std::vector<base::FilePath>&)>;

  static void Show(ui::SelectFileDialog::Type type,
                   gfx::NativeWindow window,
                   Callback callback) {
    auto* picker = new Picker(std::move(callback));
    picker->dialog_ = ui::SelectFileDialog::Create(picker, nullptr);
    picker->dialog_->SelectFile(type, std::u16string(), base::FilePath(),
                                nullptr, 0, base::FilePath::StringType(),
                                window);
  }

 private:
  explicit Picker(Callback callback) : callback_(std::move(callback)) {}
  ~Picker() override { dialog_->ListenerDestroyed(); }

  void Done(const std::vector<ui::SelectedFileInfo>& files) {
    std::vector<base::FilePath> paths;
    for (const auto& file : files) {
      paths.push_back(file.local_path.empty() ? file.file_path
                                              : file.local_path);
    }
    std::move(callback_).Run(paths);
    delete this;
  }

  // ui::SelectFileDialog::Listener:
  void FileSelected(const ui::SelectedFileInfo& file, int index) override {
    Done({file});
  }
  void MultiFilesSelected(
      const std::vector<ui::SelectedFileInfo>& files) override {
    Done(files);
  }
  void FileSelectionCanceled() override { delete this; }

  Callback callback_;
  scoped_refptr<ui::SelectFileDialog> dialog_;
};

const char* PairErrorToString(palmsend::PairError error) {
  switch (error) {
    case palmsend::PairError::kNone:
      return "ok";
    case palmsend::PairError::kUnreachable:
      return "unreachable";
    case palmsend::PairError::kNotPairing:
      return "notpairing";
    case palmsend::PairError::kWrongCode:
      return "code";
    case palmsend::PairError::kTooManyTries:
      return "locked";
    case palmsend::PairError::kProtocol:
      return "protocol";
  }
}

const char* SendStatusToString(palmsend::SendStatus status) {
  switch (status) {
    case palmsend::SendStatus::kOk:
      return "ok";
    case palmsend::SendStatus::kUnreachable:
    case palmsend::SendStatus::kFailed:
      return "unreachable";
    case palmsend::SendStatus::kBlocked:
      return "blocked";
    case palmsend::SendStatus::kUnpaired:
      return "unpaired";
    case palmsend::SendStatus::kUnavailable:
      return "unavailable";
  }
}

// The page's CSS variables. All shades are mixed from the few colors every
// theme has, so that any theme works, including ones made by extensions.
base::DictValue BuildTheme(const palmsend::platform::ThemeColors& colors) {
  using color_utils::AlphaBlend;
  const SkColor bg = SkColorSetA(colors.background, SK_AlphaOPAQUE);
  const auto readable = [](SkColor color, SkColor on, float contrast) {
    return color_utils::BlendForMinContrast(color, on, std::nullopt, contrast)
        .color;
  };
  const bool dark = color_utils::IsDark(bg);
  const SkColor text =
      readable(color_utils::GetResultingPaintColor(colors.text, bg), bg, 7);
  const SkColor card = AlphaBlend(text, bg, dark ? 0.07f : 0.04f);
  const SkColor accent = readable(
      color_utils::GetResultingPaintColor(colors.accent, bg), card, 3);
  const SkColor soft = AlphaBlend(accent, bg, 0.18f);
  base::DictValue theme;
  const auto set = [&](const char* name, SkColor color) {
    theme.Set(name, color_utils::SkColorToRgbaString(color));
  };
  set("--bg", bg);
  set("--card", card);
  set("--text", text);
  set("--muted", readable(AlphaBlend(text, card, 0.65f), card, 4.5f));
  set("--line", AlphaBlend(text, bg, 0.18f));
  set("--accent", accent);
  set("--accent-text", readable(readable(accent, card, 4.5f), soft, 4.5f));
  set("--on-accent", color_utils::GetColorWithMaxContrast(accent));
  set("--soft", soft);
  set("--good", readable(SkColorSetRGB(0x34, 0xA8, 0x53), card, 3));
  set("--bad", readable(dark ? SkColorSetRGB(0xFF, 0x9A, 0x91)
                             : SkColorSetRGB(0xB3, 0x26, 0x1E),
                        card, 4.5f));
  theme.Set("color-scheme", dark ? "dark" : "light");
  return theme;
}

class PalmSendHandler : public content::WebUIMessageHandler,
                        public content::WebContentsObserver,
                        public PalmSendService::Observer {
 public:
  // `panel_controller` is set in the toolbar bubble only.
#if BUILDFLAG(IS_ANDROID)
  PalmSendHandler() = default;
#else
  explicit PalmSendHandler(TopChromeWebUIController* panel_controller)
      : panel_controller_(panel_controller) {}
#endif
  ~PalmSendHandler() override {
    if (offering_) {
      if (PalmSendService* service = PalmSendService::Get()) {
        service->StopPairing();
      }
    }
  }

  // content::WebUIMessageHandler:
  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "palmsend", base::BindRepeating(&PalmSendHandler::OnMessage,
                                        base::Unretained(this)));
  }

  void OnJavascriptAllowed() override {
    if (PalmSendService* service = PalmSendService::Get()) {
      observation_.Observe(service);
    }
    Observe(web_ui()->GetWebContents());
  }

  void OnJavascriptDisallowed() override {
    observation_.Reset();
    Observe(nullptr);
  }

  // content::WebContentsObserver:
  void OnColorProviderChanged() override { SendState(); }

  // PalmSendService::Observer:
  void OnPalmSendChanged() override { SendState(); }

 private:
#if !BUILDFLAG(IS_ANDROID)
  BrowserWindowInterface* GetBrowserWindow() {
    return webui::GetBrowserWindowInterface(web_ui()->GetWebContents());
  }
#endif

  gfx::NativeWindow GetWindow() {
#if !BUILDFLAG(IS_ANDROID)
    // The dialog has to outlive the bubble.
    if (BrowserWindowInterface* browser = GetBrowserWindow()) {
      return browser->GetWindow()->GetNativeWindow();
    }
#endif
    return web_ui()->GetWebContents()->GetTopLevelNativeWindow();
  }

  // The tab the bubble was opened over.
  content::WebContents* GetSourceTab() {
#if !BUILDFLAG(IS_ANDROID)
    if (panel_controller_) {
      if (BrowserWindowInterface* browser = GetBrowserWindow()) {
        if (tabs::TabInterface* tab = browser->GetActiveTabInterface()) {
          return tab->GetContents();
        }
      }
    }
#endif
    return nullptr;
  }

  std::optional<palmsend::platform::ThemeColors> GetThemeColors() {
#if BUILDFLAG(IS_ANDROID)
    return palmsend::platform::GetThemeColors();
#else
    // The window's own colors. The bubble's contents belong to no profile.
    content::WebContents* contents = web_ui()->GetWebContents();
    Profile* profile = Profile::FromWebUI(web_ui());
    if (panel_controller_) {
      BrowserWindowInterface* browser = GetBrowserWindow();
      if (!browser || !GetSourceTab()) {
        return std::nullopt;
      }
      contents = GetSourceTab();
      profile = browser->GetProfile();
    }
    const ui::ColorProvider& colors = contents->GetColorProvider();
    const ThemeService* themes = ThemeServiceFactory::GetForProfile(profile);
    // Only the parts of the window which a theme from an extension can paint
    // have its colors.
    const bool from_extension = themes && themes->UsingExtensionTheme();
    return palmsend::platform::ThemeColors{
        color_utils::GetResultingPaintColor(
            colors.GetColor(kColorToolbar),
            colors.GetColor(ui::kColorFrameActive)),
        colors.GetColor(kColorToolbarText),
        from_extension ? colors.GetColor(kColorToolbarButtonIcon)
                       : colors.GetColor(ui::kColorSysPrimary)};
#endif
  }

  void SendState() {
    PalmSendService* service = PalmSendService::Get();
    if (!service || !IsJavascriptAllowed()) {
      return;
    }
    base::DictValue state = service->GetState();
    if (content::WebContents* tab = GetSourceTab()) {
      if (PalmSendService::CanSendUrl(tab->GetLastCommittedURL())) {
        state.Set("page",
                  base::DictValue()
                      .Set("url", tab->GetLastCommittedURL().spec())
                      .Set("title", tab->GetTitle()));
      }
    }
    if (const auto colors = GetThemeColors()) {
      state.Set("theme", BuildTheme(*colors));
    }
    CallJavascriptFunction("palmsend.onState", state);
  }

  void OnPairResult(palmsend::PairError error) {
    if (IsJavascriptAllowed()) {
      CallJavascriptFunction("palmsend.onPairResult",
                             base::Value(PairErrorToString(error)));
    }
  }

  void OnTabs(std::string peer_id,
              palmsend::SendStatus status,
              std::vector<palmsend::OpenTab> tabs) {
    if (!IsJavascriptAllowed()) {
      return;
    }
    base::ListValue list;
    for (const auto& tab : tabs) {
      list.Append(base::DictValue()
                      .Set("url", tab.url)
                      .Set("title", tab.title)
                      .Set("incognito", tab.incognito));
    }
    CallJavascriptFunction("palmsend.onTabs", base::Value(peer_id),
                           base::Value(SendStatusToString(status)), list);
  }

  void OnMessage(const base::ListValue& args) {
    PalmSendService* service = PalmSendService::Get();
    if (!service || args.empty() || !args[0].is_string()) {
      return;
    }
    const std::string& action = args[0].GetString();
    const auto text = [&](size_t i) {
      return i < args.size() && args[i].is_string() ? args[i].GetString()
                                                    : std::string();
    };
    const auto number = [&](size_t i) {
      return i < args.size() ? args[i].GetIfInt().value_or(0) : 0;
    };
    const auto flag = [&](size_t i) {
      return i < args.size() && args[i].GetIfBool().value_or(false);
    };

    if (action == "ready") {
      AllowJavascript();
      service->Refresh();
      SendState();
    } else if (action == "shown") {
#if !BUILDFLAG(IS_ANDROID)
      if (panel_controller_ && panel_controller_->embedder()) {
        panel_controller_->embedder()->ShowUI();
      }
#endif
    } else if (action == "openPage") {
      palmsend::platform::OpenPalmSendPage();
      Close();
    } else if (action == "permissions") {
      palmsend::platform::RequestPermissions();
    } else if (action == "setEnabled") {
      service->SetEnabled(flag(1));
    } else if (action == "setLive") {
      service->SetLiveClipboard(flag(1));
    } else if (action == "setBackground") {
      service->SetBackground(flag(1));
    } else if (action == "setIncognitoTabs") {
      service->SetShareIncognitoTabs(flag(1));
    } else if (action == "getTabs") {
      service->GetRemoteTabs(text(1),
                             base::BindOnce(&PalmSendHandler::OnTabs,
                                            weak_factory_.GetWeakPtr(),
                                            text(1)));
    } else if (action == "openTab") {
      const GURL url(text(1));
      if (PalmSendService::CanSendUrl(url)) {
        palmsend::platform::OpenUrl(url, flag(2));
        Close();
      }
    } else if (action == "setName") {
      service->SetName(text(1));
    } else if (action == "setRule") {
      const std::string rule = text(3);
      service->SetRule(text(1), text(2),
                       rule == "auto"    ? PalmSendService::Rule::kAuto
                       : rule == "block" ? PalmSendService::Rule::kBlock
                                         : PalmSendService::Rule::kAsk);
    } else if (action == "chooseDirectory") {
      Picker::Show(
          ui::SelectFileDialog::SELECT_FOLDER, GetWindow(),
          base::BindOnce(
              [](std::string peer, const std::vector<base::FilePath>& paths) {
                PalmSendService* service = PalmSendService::Get();
                if (service && !paths.empty()) {
                  service->SetDirectory(peer, paths.front());
                }
              },
              text(1)));
    } else if (action == "resetDirectory") {
      service->SetDirectory(text(1), base::FilePath());
    } else if (action == "unpair") {
      service->Unpair(text(1));
    } else if (action == "startPairing") {
      offering_ = true;
      service->StartPairing();
    } else if (action == "stopPairing") {
      offering_ = false;
      service->StopPairing();
    } else if (action == "pairPin") {
      service->PairWithPin(text(1), text(2),
                           base::BindOnce(&PalmSendHandler::OnPairResult,
                                          weak_factory_.GetWeakPtr()));
    } else if (action == "pairQr") {
      service->PairWithQr(text(1),
                          base::BindOnce(&PalmSendHandler::OnPairResult,
                                         weak_factory_.GetWeakPtr()));
    } else if (action == "sendPage") {
      if (content::WebContents* tab = GetSourceTab()) {
        service->SendLink(text(1), tab->GetLastCommittedURL(),
                          tab->GetTitle());
      } else {
        const base::DictValue state = service->GetState();
        if (const base::DictValue* page = state.FindDict("page")) {
          service->SendLink(text(1), GURL(*page->FindString("url")),
                            base::UTF8ToUTF16(*page->FindString("title")));
        }
      }
    } else if (action == "sendUrl") {
      service->SendLink(text(1), GURL(text(2)), std::u16string());
    } else if (action == "sendClipboard") {
      service->SendClipboard(text(1));
    } else if (action == "sendFiles") {
      Picker::Show(
          ui::SelectFileDialog::SELECT_OPEN_MULTI_FILE, GetWindow(),
          base::BindOnce(
              [](std::string peer, const std::vector<base::FilePath>& paths) {
                if (PalmSendService* service = PalmSendService::Get()) {
                  service->SendPaths(peer, paths);
                }
              },
              text(1)));
    } else if (action == "sendPending") {
      service->SendPendingFiles(text(1));
    } else if (action == "clearPending") {
      service->SetPendingFiles({});
    } else if (action == "answer") {
      service->AnswerRequest(number(1), flag(2));
    } else if (action == "cancel") {
      service->CancelTransfer(number(1));
    } else if (action == "open") {
      service->OpenReceived(number(1), /*show_in_folder=*/false);
    } else if (action == "showInFolder") {
      service->OpenReceived(number(1), /*show_in_folder=*/true);
    } else if (action == "clearHistory") {
      service->ClearHistory();
    }
  }

  void Close() {
#if !BUILDFLAG(IS_ANDROID)
    if (panel_controller_ && panel_controller_->embedder()) {
      panel_controller_->embedder()->CloseUI();
    }
#endif
  }

#if !BUILDFLAG(IS_ANDROID)
  // Owns the WebUI, and so `this`.
  const raw_ptr<TopChromeWebUIController> panel_controller_;
#endif
  bool offering_ = false;
  base::ScopedObservation<PalmSendService, PalmSendService::Observer>
      observation_{this};
  base::WeakPtrFactory<PalmSendHandler> weak_factory_{this};
};

void SetUpDataSource(content::WebUI* web_ui, const char* host) {
  content::WebUIDataSource* source = content::WebUIDataSource::CreateAndAdd(
      web_ui->GetWebContents()->GetBrowserContext(), host);
  source->AddResourcePath("palmsend.js", IDR_PALMSEND_JS);
  source->AddResourcePath("palmsend.css", IDR_PALMSEND_CSS);
  source->AddResourcePath("jsqr.js", IDR_PALMSEND_JSQR_JS);
  source->SetDefaultResource(IDR_PALMSEND_HTML);
}

}  // namespace

PalmSendUI::PalmSendUI(content::WebUI* web_ui) : WebUIController(web_ui) {
  SetUpDataSource(web_ui, chrome::kChromeUIPalmSendHost);
  // For scanning QR codes. Android still asks for the system permission.
  WebUIAllowlist::GetOrCreate(web_ui->GetWebContents()->GetBrowserContext())
      ->RegisterAutoGrantedPermission(
          url::Origin::Create(GURL(chrome::kChromeUIPalmSendURL)),
          ContentSettingsType::MEDIASTREAM_CAMERA);
#if BUILDFLAG(IS_ANDROID)
  web_ui->AddMessageHandler(std::make_unique<PalmSendHandler>());
#else
  web_ui->AddMessageHandler(std::make_unique<PalmSendHandler>(nullptr));
#endif
}

PalmSendUI::~PalmSendUI() = default;

#if !BUILDFLAG(IS_ANDROID)
PalmSendPanelUI::PalmSendPanelUI(content::WebUI* web_ui)
    : TopChromeWebUIController(web_ui, /*enable_chrome_send=*/true) {
  SetUpDataSource(web_ui, chrome::kChromeUIPalmSendPanelHost);
  web_ui->AddMessageHandler(std::make_unique<PalmSendHandler>(this));
}

PalmSendPanelUI::~PalmSendPanelUI() = default;

WEB_UI_CONTROLLER_TYPE_IMPL(PalmSendPanelUI)

bool PalmSendPanelUIConfig::ShouldAutoResizeHost() {
  return true;
}
#endif
