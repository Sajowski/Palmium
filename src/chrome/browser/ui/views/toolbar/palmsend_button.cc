// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/toolbar/palmsend_button.h"

#include <optional>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/numerics/safe_conversions.h"
#include "base/task/thread_pool.h"
#include "cc/paint/paint_flags.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/palmsend/palmsend_strings.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/bubble/webui_bubble_manager.h"
#include "chrome/browser/ui/webui/palmsend/palmsend_ui.h"
#include "chrome/common/webui_url_constants.h"
#include "chrome/grit/generated_resources.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/base/dragdrop/drag_drop_types.h"
#include "ui/base/dragdrop/drop_target_event.h"
#include "ui/base/dragdrop/mojom/drag_drop_types.mojom.h"
#include "ui/base/dragdrop/os_exchange_data.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer_tree_owner.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/image/canvas_image_source.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "url/gurl.h"

namespace {

using palmsend::GetString;
using palmsend::PalmSendService;
using palmsend::Str;

// The icon with a dot, or inside a ring showing progress.
class StatusImageSource : public gfx::CanvasImageSource {
 public:
  StatusImageSource(int size,
                    SkColor color,
                    SkColor accent,
                    std::optional<SkColor> dot,
                    bool active,
                    double progress)
      : CanvasImageSource(gfx::Size(size, size)),
        color_(color),
        accent_(accent),
        dot_(dot),
        active_(active),
        progress_(progress) {}

  void Draw(gfx::Canvas* canvas) override {
    const int full = size().width();
    // As big as the neighboring icons, which don't reach the edges either.
    const int icon = active_ ? full * 3 / 5 : base::ClampRound(full * 0.84f);
    {
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(gfx::Vector2d((full - icon) / 2, (full - icon) / 2));
      gfx::PaintVectorIcon(canvas, kPalmsendIcon, icon, color_);
    }
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    if (active_) {
      constexpr float kStroke = 1.75f;
      gfx::RectF ring{gfx::SizeF(size())};
      ring.Inset(kStroke / 2);
      flags.setStyle(cc::PaintFlags::kStroke_Style);
      flags.setStrokeWidth(kStroke);
      flags.setColor(SkColorSetA(accent_, 0x50));
      canvas->DrawCircle(ring.CenterPoint(), ring.width() / 2, flags);
      if (progress_ > 0) {
        flags.setColor(accent_);
        flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
        canvas->DrawPath(
            SkPathBuilder()
                .addArc(gfx::RectFToSkRect(ring), -90,
                        static_cast<float>(progress_ * 360))
                .detach(),
            flags);
      }
    } else if (dot_) {
      const float radius = full * 0.14f;
      const gfx::PointF center(full * 0.85f, full * 0.82f);
      // A gap, so that the dot stands out from the icon.
      flags.setBlendMode(SkBlendMode::kClear);
      canvas->DrawCircle(center, radius + 1.25f, flags);
      flags.setBlendMode(SkBlendMode::kSrcOver);
      flags.setColor(*dot_);
      canvas->DrawCircle(center, radius, flags);
    }
  }

 private:
  const SkColor color_;
  const SkColor accent_;
  const std::optional<SkColor> dot_;
  const bool active_;
  const double progress_;
};

std::vector<base::FilePath> KeepFiles(std::vector<base::FilePath> paths) {
  std::erase_if(paths, [](const base::FilePath& path) {
    return !base::PathExists(path) || base::DirectoryExists(path);
  });
  return paths;
}

}  // namespace

PalmSendButton::PalmSendButton(BrowserWindowInterface* browser)
    : ToolbarButton(base::BindRepeating(&PalmSendButton::OnPressed,
                                        base::Unretained(this))),
      browser_(browser),
      bubble_manager_(WebUIBubbleManager::Create<PalmSendPanelUI>(
          browser,
          GURL("chrome://palmsend.top-chrome/"),
          IDS_TASK_MANAGER_PALMSEND)) {
  bubble_manager_->AddObserver(this);
  SetVectorIcon(kPalmsendIcon);
  if (PalmSendService* service = PalmSendService::Get()) {
    observation_.Observe(service);
    summary_ = service->GetSummary();
  }
  GetViewAccessibility().SetName(u"PalmSend");
  SetTooltipText(GetString(Str::kTooltip));
}

PalmSendButton::~PalmSendButton() {
  bubble_manager_->RemoveObserver(this);
}

void PalmSendButton::UpdateIcon() {
  const ui::ColorProvider* colors = GetColorProvider();
  if (!colors) {
    return;
  }
  const SkColor accent = colors->GetColor(ui::kColorSysPrimary);
  std::optional<SkColor> dot;
  if (summary_.needs_attention) {
    dot = colors->GetColor(ui::kColorSysError);
  } else if (summary_.paired_online) {
    dot = accent;
  } else if (summary_.stranger_nearby) {
    dot = colors->GetColor(ui::kColorSysOutline);
  }
  for (const ButtonState state :
       {STATE_NORMAL, STATE_HOVERED, STATE_PRESSED, STATE_DISABLED}) {
    SetImageModel(state,
                  ui::ImageModel::FromImageSkia(
                      gfx::CanvasImageSource::MakeImageSkia<StatusImageSource>(
                          GetIconSize(), GetForegroundColor(state), accent,
                          dot, summary_.active, summary_.progress)));
  }
}

void PalmSendButton::OnPalmSendChanged() {
  summary_ = PalmSendService::Get()->GetSummary();
  SetTooltipText(summary_.active ? GetString(Str::kTooltipActive)
                 : summary_.nearby_names.empty()
                     ? GetString(Str::kTooltip)
                     : GetString(Str::kTooltipNearby, summary_.nearby_names));
  UpdateIcon();
}

bool PalmSendButton::OnMousePressed(const ui::MouseEvent& event) {
  // The press itself may have just closed the bubble, by taking its focus.
  ignore_press_ =
      bubble_manager_->GetBubbleWidget() ||
      base::TimeTicks::Now() - bubble_closed_ < base::Milliseconds(150);
  return ToolbarButton::OnMousePressed(event);
}

void PalmSendButton::OnPressed() {
  if (bubble_manager_->GetBubbleWidget()) {
    bubble_manager_->CloseBubble();
  } else if (!ignore_press_) {
    ShowBubble();
  }
  ignore_press_ = false;
}

void PalmSendButton::ShowBubble() {
  bubble_manager_->ShowBubble(this);
}

void PalmSendButton::BeforeBubbleWidgetShowed(views::Widget* widget) {
  bubble_observation_.Reset();
  bubble_observation_.Observe(widget);
}

void PalmSendButton::OnWidgetDestroying(views::Widget* widget) {
  bubble_observation_.Reset();
  bubble_closed_ = base::TimeTicks::Now();
}

bool PalmSendButton::GetDropFormats(
    int* formats,
    std::set<ui::ClipboardFormatType>* format_types) {
  *formats = ui::OSExchangeData::FILE_NAME;
  return true;
}

bool PalmSendButton::CanDrop(const ui::OSExchangeData& data) {
  return data.HasFile();
}

void PalmSendButton::OnDragEntered(const ui::DropTargetEvent& event) {
  SetState(STATE_HOVERED);
}

int PalmSendButton::OnDragUpdated(const ui::DropTargetEvent& event) {
  return ui::DragDropTypes::DRAG_COPY;
}

void PalmSendButton::OnDragExited() {
  SetState(STATE_NORMAL);
}

views::View::DropCallback PalmSendButton::GetDropCallback(
    const ui::DropTargetEvent& event) {
  return base::BindOnce(&PalmSendButton::OnDrop, weak_factory_.GetWeakPtr());
}

void PalmSendButton::OnDrop(
    const ui::DropTargetEvent& event,
    ui::mojom::DragOperation& output_drag_op,
    std::unique_ptr<ui::LayerTreeOwner> drag_image_layer_owner) {
  SetState(STATE_NORMAL);
  std::vector<base::FilePath> paths;
  for (const auto& file : event.data().GetFilenames().value_or(
           std::vector<ui::FileInfo>())) {
    paths.push_back(file.path);
  }
  output_drag_op = ui::mojom::DragOperation::kCopy;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING},
      base::BindOnce(&KeepFiles, std::move(paths)),
      base::BindOnce(
          [](base::WeakPtr<PalmSendButton> self,
             std::vector<base::FilePath> files) {
            PalmSendService* service = PalmSendService::Get();
            if (!self || !service || files.empty()) {
              return;
            }
            // With just one device around there's nothing to choose.
            const auto targets = service->GetTargets();
            if (!targets.empty() && targets[0].online &&
                (targets.size() == 1 || !targets[1].online)) {
              service->SendPaths(targets[0].id, files);
            } else {
              service->SetPendingFiles(std::move(files));
            }
            self->ShowBubble();
          },
          weak_factory_.GetWeakPtr()));
}

BEGIN_METADATA(PalmSendButton)
END_METADATA
