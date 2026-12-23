// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_TOOLBAR_PALMSEND_BUTTON_H_
#define CHROME_BROWSER_UI_VIEWS_TOOLBAR_PALMSEND_BUTTON_H_

#include <memory>
#include <set>

#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "chrome/browser/palmsend/palmsend_service.h"
#include "chrome/browser/ui/views/bubble/webui_bubble_manager_observer.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

class BrowserWindowInterface;
class WebUIBubbleManager;

// The permanent PalmSend button. Shows a dot when a device is nearby and a ring
// with the progress of transfers. Files can be dropped on it.
class PalmSendButton : public ToolbarButton,
                       public WebUIBubbleManagerObserver,
                       public views::WidgetObserver,
                       public palmsend::PalmSendService::Observer {
  METADATA_HEADER(PalmSendButton, ToolbarButton)

 public:
  explicit PalmSendButton(BrowserWindowInterface* browser);
  PalmSendButton(const PalmSendButton&) = delete;
  PalmSendButton& operator=(const PalmSendButton&) = delete;
  ~PalmSendButton() override;

  // ToolbarButton:
  void UpdateIcon() override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool GetDropFormats(int* formats,
                      std::set<ui::ClipboardFormatType>* format_types) override;
  bool CanDrop(const ui::OSExchangeData& data) override;
  void OnDragEntered(const ui::DropTargetEvent& event) override;
  int OnDragUpdated(const ui::DropTargetEvent& event) override;
  void OnDragExited() override;
  views::View::DropCallback GetDropCallback(
      const ui::DropTargetEvent& event) override;

  // WebUIBubbleManagerObserver:
  void BeforeBubbleWidgetShowed(views::Widget* widget) override;

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override;

  // palmsend::PalmSendService::Observer:
  void OnPalmSendChanged() override;

 private:
  void OnPressed();
  void ShowBubble();
  void OnDrop(const ui::DropTargetEvent& event,
              ui::mojom::DragOperation& output_drag_op,
              std::unique_ptr<ui::LayerTreeOwner> drag_image_layer_owner);

  const raw_ptr<BrowserWindowInterface> browser_;
  std::unique_ptr<WebUIBubbleManager> bubble_manager_;
  palmsend::PalmSendService::Summary summary_;
  base::TimeTicks bubble_closed_;
  // Pressing the button while the bubble is open only closes it.
  bool ignore_press_ = false;
  base::ScopedObservation<palmsend::PalmSendService,
                          palmsend::PalmSendService::Observer>
      observation_{this};
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      bubble_observation_{this};
  base::WeakPtrFactory<PalmSendButton> weak_factory_{this};
};

#endif  // CHROME_BROWSER_UI_VIEWS_TOOLBAR_PALMSEND_BUTTON_H_
