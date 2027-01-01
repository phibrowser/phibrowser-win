// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_space_theme_panel.h"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "base/no_destructor.h"
#include "client/phi_dwrite.h"
#include "client/phi_fluent.h"
#include "client/phi_i18n.h"
#include "client/phi_modal_scope.h"
#include "client/phi_popover.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"

namespace phi_client {

namespace {

// SpaceThemeEditorView's metrics after Mac d8af0a95, in DIP. The editor
// opens COMPACT (contentSize 298 × 240): the preset grid, with a
// "Customize colors" disclosure at its foot. Expanded (advancedContentSize
// 300 × 393) it is the preset strip, the disclosure, the 284 colour field
// with the appearance, harmony and Reset / Save controls over it, and the
// Intensity and Noise sliders.
constexpr int kCompactWidth = 298;
constexpr int kCompactHeight = 240;
constexpr int kAdvancedWidth = 300;
constexpr int kAdvancedHeight = 393;
// Keep a separate close row below both layouts so it never obscures a swatch
// or slider. Closing retains edits, just like Escape and clicking outside.
constexpr int kCloseRowHeight = 36;
// Compact: .padding(.top, 13), the grid's .padding(.horizontal, 13).
constexpr int kCompactPad = 13;
constexpr int kCompactDisclosure = 22;
constexpr int kAdvancedDisclosure = 21;
constexpr int kDisclosureArrow = 36;
constexpr int kCompactSeparatorInset = 16;
constexpr int kGridRowGap = 4;  // LazyVStack(spacing: 4).
// The separator between saved and built-in rows: 1 high, 4 above and below,
// 3 in from each side.
constexpr int kGridSeparatorPadV = 4;
constexpr int kGridSeparatorPadH = 3;
constexpr int kGridWheelStep = 28;
// Expanded: .padding(.horizontal, 8), top 8, bottom 10.
constexpr int kPadding = 8;
constexpr int kField = 284;  // colorFieldSize.
constexpr int kFieldRadius = 12;
constexpr int kFieldTopPadding = 8;
constexpr int kFieldBottomPadding = 12;
constexpr int kEffectsGap = 10;
constexpr int kEffectsHeight = 36;
constexpr int kIntensityWidth = 172;
constexpr int kEffectsSpacing = 6;
constexpr int kEffectThumb = 28;
constexpr int kIntensityTicks = 20;
constexpr int kNoiseTicks = 9;
constexpr double kEffectKeyStep = 0.05;
constexpr int kToolButton = 22;  // In a 1-pt padded group.
constexpr int kToolPad = 1;
// The handles: primary, second, third; their white rim; the grab radius.
constexpr std::array<int, 3> kHandleDiameter = {38, 28, 14};
constexpr int kHandleRim = 2;
constexpr int kHandleHitRadius = 20;
// A press that travels less than this is a click (moves the primary).
constexpr int kClickSlop = 3;
// The transparent dot grid (ThemeEditorPaletteRenderer): six-point pitch,
// one-point dots, black 10 % in light, white 5 % in dark.
constexpr double kGridPitch = 6;
constexpr double kGridDot = 1;
// A click's eased handle transition (timingCurve 0.22, 1, 0.36, 1; 0.3 s).
constexpr int kClickAnimationMs = 300;
constexpr int kAnimationTickMs = 16;

// hits_ keys.
constexpr int kFieldKey = 1;
constexpr int kLightKey = 2;
constexpr int kDarkKey = 3;
constexpr int kHarmonyKey = 10;  // + the harmony's index below.
constexpr int kPreviousKey = 20;
constexpr int kNextKey = 21;
constexpr int kResetKey = 22;
constexpr int kSaveKey = 23;
constexpr int kIntensityKey = 24;
constexpr int kNoiseKey = 25;
constexpr int kDisclosureKey = 26;
constexpr int kGridKey = 27;      // The compact grid's viewport, for wheels.
constexpr int kCloseKey = 28;
constexpr int kPresetKey = 1000;  // + the preset's index.
constexpr int kDeleteKey = 5000;  // + the preset's index.

// The preset strip and grid: seven 24 slots a row.
constexpr int kStripHeight = 24;
constexpr int kStripButton = 24;
constexpr int kStripRowPad = 10;
constexpr int kSwatchesPerPage = 7;
constexpr int kSwatchSlot = 24;
constexpr int kSwatch = 18;  // The colour disc, in its 24 slot.
// A saved swatch's hover frame runs 7 further right, where its delete
// badge sits.
constexpr int kSavedHoverExtra = 7;
constexpr int kDeleteBadge = 10;
// A saved swatch's delete badge takes a click only after this long under
// the pointer, so a quick click on the swatch never deletes it.
constexpr ULONGLONG kDeleteArmMs = 400;

// The Mac's recommendedPalettes (d8af0a95): brand, pastel, muted and
// grayscale solids, four rows of nine, then nine gradients. Each preset
// keeps its catalog colour (ThemePalette(presetColor:)).
constexpr uint32_t kSolidPresets[] = {
    0xF2EAE4, 0xF29BBB, 0xA6729D, 0xF25E6B, 0xFF3C19, 0xF8D558, 0x34E895,
    0x6CBAD9, 0x666789, 0xFEFBFA, 0xFFE9F3, 0xF1D1EC, 0xFFCBD1, 0xFFE0D3,
    0xFFF9E5, 0xDEFDEB, 0xDCF3FC, 0xC5C6E5, 0x4E3A5A, 0x693558, 0x8F4042,
    0xB16D40, 0xD7B35D, 0xCDCCA4, 0x7AA982, 0x226149, 0x26456B, 0xFFFFFF,
    0xE6E6E6, 0xCCCCCC, 0xB2B2B2, 0x808080, 0x666666, 0x333333, 0x1A1A1A,
    0x000000};
struct GradientPreset {
  uint32_t hex;
  PhiThemePalette::Harmony harmony;
};
constexpr GradientPreset kGradientPresets[] = {
    {0xD58B78, PhiThemePalette::Harmony::kAnalogous},
    {0x65A9AF, PhiThemePalette::Harmony::kAnalogous},
    {0x8795C9, PhiThemePalette::Harmony::kAnalogous},
    {0x86AE79, PhiThemePalette::Harmony::kAnalogous},
    {0xC98FA4, PhiThemePalette::Harmony::kAnalogous},
    {0x8993A9, PhiThemePalette::Harmony::kAnalogous},
    {0xC59762, PhiThemePalette::Harmony::kAnalogousThree},
    {0x6AA38E, PhiThemePalette::Harmony::kAnalogousThree},
    {0x7779A9, PhiThemePalette::Harmony::kAnalogousThree},
};
constexpr int kRecommendedCount =
    static_cast<int>(std::size(kSolidPresets) + std::size(kGradientPresets));

const std::vector<PhiThemePalette>& RecommendedPalettes() {
  static const base::NoDestructor<std::vector<PhiThemePalette>> presets([] {
    std::vector<PhiThemePalette> out;
    const auto make = [](uint32_t hex, PhiThemePalette::Harmony harmony) {
      return PhiThemePalette::FromPresetColor(
                 PhiRgb((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF))
          .SettingHarmony(harmony);
    };
    for (uint32_t hex : kSolidPresets) {
      out.push_back(make(hex, PhiThemePalette::Harmony::kSingle));
    }
    for (const GradientPreset& preset : kGradientPresets) {
      out.push_back(make(preset.hex, preset.harmony));
    }
    return out;
  }());
  return *presets;
}

// The harmony controls: split complementary is no longer offered (a saved
// one shows the three-colour button selected until it is pressed).
constexpr std::array<PhiThemePalette::Harmony, 4> kHarmonies = {
    PhiThemePalette::Harmony::kSingle, PhiThemePalette::Harmony::kAnalogous,
    PhiThemePalette::Harmony::kComplementary,
    PhiThemePalette::Harmony::kAnalogousThree};

const char* HarmonyLabelKey(PhiThemePalette::Harmony harmony) {
  switch (harmony) {
    case PhiThemePalette::Harmony::kSingle:
      return "theme.editor.singleColor";
    case PhiThemePalette::Harmony::kAnalogous:
      return "theme.editor.analogousColors";
    case PhiThemePalette::Harmony::kComplementary:
      return "theme.editor.twoColors";
    case PhiThemePalette::Harmony::kSplitComplementary:
    case PhiThemePalette::Harmony::kAnalogousThree:
      return "theme.editor.threeColors";
  }
  return "theme.editor.singleColor";
}

bool HarmonySelected(PhiThemePalette::Harmony shown,
                     PhiThemePalette::Harmony button) {
  return shown == button ||
         (button == PhiThemePalette::Harmony::kAnalogousThree &&
          shown == PhiThemePalette::Harmony::kSplitComplementary);
}

// The dot grid, `size` device pixels square, BGRA over `ground`.
std::vector<uint8_t> RenderGrid(bool dark, COLORREF ground, int size,
                                double scale) {
  std::vector<uint8_t> bgra(static_cast<size_t>(size) * size * 4);
  const double pitch = kGridPitch * scale;
  const double radius = kGridDot * scale;
  const COLORREF ink = dark ? RGB(0xFF, 0xFF, 0xFF) : RGB(0, 0, 0);
  const double strength = dark ? 0.05 : 0.10;
  for (int y = 0; y < size; ++y) {
    const double dy = std::fmod(y + 0.5, pitch) - pitch / 2;
    for (int x = 0; x < size; ++x) {
      const double dx = std::fmod(x + 0.5, pitch) - pitch / 2;
      const double coverage =
          std::clamp(radius + 0.5 - std::hypot(dx, dy), 0.0, 1.0);
      const COLORREF color = PhiBlend(
          ink, ground, static_cast<int>(std::lround(coverage * strength * 255)));
      const size_t at = (static_cast<size_t>(y) * size + x) * 4;
      bgra[at] = GetBValue(color);
      bgra[at + 1] = GetGValue(color);
      bgra[at + 2] = GetRValue(color);
      bgra[at + 3] = 255;
    }
  }
  return bgra;
}

// The Mac's timingCurve(0.22, 1, 0.36, 1): a strong ease-out. Its cubic's
// x-channel is near-linear, so the y-channel over t stands in for it.
double EaseOut(double t) {
  t = std::min(std::max(t, 0.0), 1.0);
  const double u = 1 - t;
  return 3 * u * u * t + 3 * u * t * t + t * t * t;
}

double LerpHue(double from, double to, double t) {
  double delta = to - from;
  if (delta > 0.5) {
    delta -= 1;
  } else if (delta < -0.5) {
    delta += 1;
  }
  return from + delta * t;
}

RECT CircleRect(double cx, double cy, double radius) {
  return {static_cast<int>(std::lround(cx - radius)),
          static_cast<int>(std::lround(cy - radius)),
          static_cast<int>(std::lround(cx + radius)),
          static_cast<int>(std::lround(cy + radius))};
}

struct PointF {
  double x = 0;
  double y = 0;
};

// Flattens a cubic Bezier into `out` (the start point already in it).
void AppendCubic(std::vector<PointF>& out, PointF p1, PointF p2, PointF p3) {
  const PointF p0 = out.back();
  constexpr int kSteps = 12;
  for (int i = 1; i <= kSteps; ++i) {
    const double t = static_cast<double>(i) / kSteps;
    const double u = 1 - t;
    out.push_back({u * u * u * p0.x + 3 * u * u * t * p1.x +
                       3 * u * t * t * p2.x + t * t * t * p3.x,
                   u * u * u * p0.y + 3 * u * u * t * p1.y +
                       3 * u * t * t * p2.y + t * t * t * p3.y});
  }
}

// An antialiased stroke of the polyline `points` (device pixels), `width`
// wide with round joins and caps, blended over whatever is in `bounds`.
void StrokePolyline(HDC dc,
                    const std::vector<PointF>& points,
                    double width,
                    COLORREF ink) {
  if (points.size() < 2) {
    return;
  }
  double left = points[0].x, right = points[0].x;
  double top = points[0].y, bottom = points[0].y;
  for (const PointF& p : points) {
    left = std::min(left, p.x);
    right = std::max(right, p.x);
    top = std::min(top, p.y);
    bottom = std::max(bottom, p.y);
  }
  const double reach = width / 2 + 1;
  const RECT box = {static_cast<int>(std::floor(left - reach)),
                    static_cast<int>(std::floor(top - reach)),
                    static_cast<int>(std::ceil(right + reach)),
                    static_cast<int>(std::ceil(bottom + reach))};
  const int w = box.right - box.left;
  const int h = box.bottom - box.top;
  if (w <= 0 || h <= 0) {
    return;
  }
  std::vector<unsigned char> bgra(static_cast<size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const double px = box.left + x + 0.5;
      const double py = box.top + y + 0.5;
      double nearest = 1e9;
      for (size_t i = 1; i < points.size(); ++i) {
        const PointF a = points[i - 1];
        const PointF b = points[i];
        const double vx = b.x - a.x, vy = b.y - a.y;
        const double length = vx * vx + vy * vy;
        const double t =
            length > 0
                ? std::clamp(((px - a.x) * vx + (py - a.y) * vy) / length,
                             0.0, 1.0)
                : 0.0;
        nearest = std::min(
            nearest, std::hypot(px - (a.x + t * vx), py - (a.y + t * vy)));
      }
      const double coverage =
          std::clamp(width / 2 + 0.5 - nearest, 0.0, 1.0);
      const int alpha = static_cast<int>(coverage * 255 + 0.5);
      const size_t at = (static_cast<size_t>(y) * w + x) * 4;
      bgra[at] = static_cast<unsigned char>(GetBValue(ink) * alpha / 255);
      bgra[at + 1] = static_cast<unsigned char>(GetGValue(ink) * alpha / 255);
      bgra[at + 2] = static_cast<unsigned char>(GetRValue(ink) * alpha / 255);
      bgra[at + 3] = static_cast<unsigned char>(alpha);
    }
  }
  PhiBlendBgra(dc, box, bgra.data(), w, h);
}

// The editor. Its model is the Space's record (or the form's draft), read
// back from the host on every paint so an outside change shows at once;
// the window, the placement, hover, the capture and dismissal are
// PhiPopover's.
class Panel : public PhiPopover {
 public:
  // The Space editor: reads and writes `space_id`'s record through the
  // controller's SpacesHost.
  Panel(PhiShellWindow* controller,
        std::string space_id,
        std::function<void()> on_closed)
      : controller_(controller),
        space_id_(std::move(space_id)),
        on_closed_(std::move(on_closed)) {}

  // The draft editor: edits `editor.palette` in place and reports.
  Panel(PhiShellWindow* controller, PhiThemeDraftEditor editor)
      : controller_(controller),
        draft_(true),
        editor_(std::move(editor)),
        on_closed_(std::move(editor_.on_closed)) {}

  ~Panel() override = default;

  bool Open(HWND owner, const RECT& anchor_screen, bool beside) {
    if (!owner) {
      return false;
    }
    ClassSpec spec;
    spec.name = L"PhiSpaceThemePanel";
    Options options;
    placement_.anchor = anchor_screen;
    if (beside) {
      // The create form's popover: to the row's right (arrowEdge .trailing).
      placement_.side = PhiPopoverSide::kRightTop;
      placement_.gap_dip = 8;
    } else {
      placement_.side = PhiPopoverSide::kBelow;
      // A point anchor (a menu click) hangs the panel off its left edge; an
      // anchor WIDER than the panel — a window's caption band — centres it
      // there instead, which is the Mac's nearTrigger / windowTop pair.
      placement_.align = PhiPopoverAlign::kCenterIfWider;
      placement_.gap_dip = 4;
    }
    SIZE probe = {1, 1};
    if (!CreatePopover(spec, owner, probe, placement_, options)) {
      return false;
    }
    FocusSelectedPreset();
    BuildLayout();
    Reposition(placement_, PanelSize());
    Show();
    return true;
  }

 protected:
  PhiPalette QueryPalette() const override {
    return controller_ ? controller_->CurrentPalette()
                       : PhiResolvePalette(PhiThemeById("pure"),
                                           PhiAppearance::kSystem);
  }

  void OnDpiChanged(UINT) override {
    BuildLayout();
    const SIZE size = PanelSize();
    ::SetWindowPos(hwnd(), nullptr, 0, 0, size.cx, size.cy,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  }

  void OnHover(int now, int) override {
    // Which swatch the pointer is over (the swatch or its badge), and
    // since when: the badge shows at once and arms after a moment.
    int preset = -1;
    if (now >= 0 && now < static_cast<int>(hits().size())) {
      const int key = hits()[static_cast<size_t>(now)].key;
      if (key >= kDeleteKey) {
        preset = key - kDeleteKey;
      } else if (key >= kPresetKey) {
        preset = key - kPresetKey;
      }
    }
    if (preset != hovered_preset_) {
      hovered_preset_ = preset;
      hovered_since_ = ::GetTickCount64();
    }
    Invalidate();
  }

  void OnWheel(int delta, POINT) override {
    if (advanced_) {
      return;
    }
    // The compact grid scrolls (ScrollView, indicators hidden).
    const int before = grid_scroll_;
    grid_scroll_ -= delta * Scaled(kGridWheelStep) / WHEEL_DELTA;
    ClampGridScroll();
    if (grid_scroll_ != before) {
      RebuildHits();
      Invalidate();
    }
  }

  LRESULT OnMessage(UINT message,
                    WPARAM wparam,
                    LPARAM lparam,
                    bool* handled) override {
    // A drag owns the pointer: no hover churn while a handle is held.
    if (message == WM_MOUSEMOVE && dragging_) {
      *handled = true;
      Drag({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
      return 0;
    }
    if (message == WM_LBUTTONUP && dragging_) {
      *handled = true;
      EndDrag({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
      return 0;
    }
    return PhiPopover::OnMessage(message, wparam, lparam, handled);
  }

  void OnMouseDown(int hit, POINT client_pt) override {
    close_key_focused_ = false;
    if (hit < 0) {
      return;
    }
    const int key = hits()[static_cast<size_t>(hit)].key;
    if (key == kCloseKey) {
      OnDismiss();
      return;
    }
    if (key == kFieldKey) {
      BeginDrag(client_pt, DragKind::kField);
      return;
    }
    if (key == kIntensityKey || key == kNoiseKey) {
      BeginDrag(client_pt, key == kIntensityKey ? DragKind::kIntensity
                                                : DragKind::kNoise);
      return;
    }
    if (key == kDisclosureKey) {
      SetAdvanced(!advanced_);
      return;
    }
    if (key == kLightKey || key == kDarkKey) {
      // The app-wide appearance, as the Mac's ThemeManager choice.
      if (ChromePrefsHost* prefs =
              controller_ ? controller_->prefs_host() : nullptr) {
        prefs->RequestAppearance(key == kDarkKey ? PhiAppearance::kDark
                                                 : PhiAppearance::kLight);
      }
      RebuildHits();
      Invalidate();
      return;
    }
    if (key >= kHarmonyKey && key < kHarmonyKey + 4) {
      const PhiThemePalette before = Current();
      const PhiThemePalette::Harmony harmony =
          kHarmonies[static_cast<size_t>(key - kHarmonyKey)];
      if (before.harmony != harmony) {
        Edit(before, before.SettingHarmony(harmony));
      }
      return;
    }
    if (key == kPreviousKey || key == kNextKey) {
      // No wrap: the strip stops at its first and last page.
      preset_page_ = std::clamp(preset_page_ + (key == kNextKey ? 1 : -1), 0,
                                PageCount() - 1);
      hovered_preset_ = -1;
      RebuildHits();
      Invalidate();
      return;
    }
    if (key == kResetKey && unedited_) {
      const PhiThemePalette original = *unedited_;
      unedited_.reset();
      Select(original);
      return;
    }
    if (key == kSaveKey && unedited_) {
      SavePalette();
      return;
    }
    if (key >= kDeleteKey) {
      const int index = key - kDeleteKey;
      if (index == hovered_preset_ &&
          ::GetTickCount64() - hovered_since_ >= kDeleteArmMs) {
        RemoveSavedPalette(index);
      } else {
        // An unarmed badge is still the swatch under it.
        SelectPreset(index);
      }
      return;
    }
    if (key >= kPresetKey) {
      SelectPreset(key - kPresetKey);
    }
  }

  bool OnKey(WPARAM virtual_key) override {
    // This popover's palette uses arrow keys. Tab gives keyboard users a
    // visible target for the close button without changing those controls.
    if (virtual_key == VK_TAB) {
      close_key_focused_ = !close_key_focused_;
      Invalidate();
      return true;
    }
    if (close_key_focused_ &&
        (virtual_key == VK_RETURN || virtual_key == VK_SPACE)) {
      OnDismiss();
      return true;
    }
    // The focused handle's arrow keys: one degree of hue either way.
    if (advanced_ && (virtual_key == VK_LEFT || virtual_key == VK_RIGHT)) {
      const PhiThemePalette before = Current();
      Edit(before, before.RotatingHue(virtual_key == VK_LEFT ? -1.0 / 360
                                                             : 1.0 / 360));
      return true;
    }
    // Up and Down: the Intensity slider (the Mac's slider takes ± 0.05).
    if (advanced_ && (virtual_key == VK_UP || virtual_key == VK_DOWN)) {
      const PhiThemePalette before = Current();
      Edit(before, before.SettingOpacity(
                       before.opacity + (virtual_key == VK_UP
                                             ? kEffectKeyStep
                                             : -kEffectKeyStep)));
      return true;
    }
    return PhiPopover::OnKey(virtual_key);
  }

  // The pointer is let go by the system (Alt+Tab, another window's
  // SetCapture): the edit so far is kept, as the Mac's onDisappear keeps
  // a drag's palette, and the drag ends.
  void OnCaptureLost() override {
    if (!dragging_) {
      return;
    }
    const bool moved = drag_index_ >= 0 || drag_kind_ != DragKind::kField;
    const PhiThemePalette palette = drag_palette_;
    dragging_ = false;
    capture_.Release();  // A no-op once the system took it; re-entry is guarded.
    if (moved) {
      Edit(press_palette_, palette);
    }
    if (dismiss_pending_) {
      dismiss_pending_ = false;
      PhiPopover::OnDismiss();
    }
  }

  // Focus can leave mid-drag (the shell repaint behind steals activation);
  // the dismissal is deferred to the end of the drag instead of dropped.
  void OnDismiss() override {
    if (dragging_) {
      dismiss_pending_ = true;
      return;
    }
    PhiPopover::OnDismiss();
  }

  void OnTimerFired(UINT_PTR id) override {
    if (id != animation_.id()) {
      return;
    }
    if (::GetTickCount64() - animation_start_ >= kClickAnimationMs) {
      animation_.Stop();
      animating_ = false;
    }
    Invalidate();
  }

  void OnNcDestroy() override {
    // The form's "Color ›" row toggles: a click that closed this must not
    // reopen it on the way down.
    RecordClose(owner());
    if (on_closed_) {
      std::function<void()> callback = std::move(on_closed_);
      on_closed_ = std::function<void()>();
      callback();
    }
  }

  void Paint(HDC dc, const RECT&) override {
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    // The Mac's popover material: the flyout ground, which does not move
    // with the Space tint the editor is changing.
    const PhiPalette chrome = QueryPalette();
    const COLORREF ground = chrome.flyout;
    HBRUSH brush = ::CreateSolidBrush(ground);
    ::FillRect(dc, &rc, brush);
    ::DeleteObject(brush);

    const PhiThemePalette shown = Displayed();
    if (advanced_) {
      PaintStrip(dc, chrome);
      PaintDisclosure(dc, chrome);
      PaintField(dc, shown, chrome);
      PaintFieldControls(dc, shown, chrome);
      PaintEffectSlider(dc, chrome, /*noise=*/false, shown.opacity);
      PaintEffectSlider(dc, chrome, /*noise=*/true, shown.noise);
    } else {
      PaintGrid(dc, chrome);
      PaintDisclosure(dc, chrome);
    }
    const RECT close = CloseRect();
    if (Hovered(kCloseKey)) {
      PhiFillRoundRectAA(dc, close, Scaled(5), Wash(chrome, 26));
    }
    PhiDrawIconGlyph(dc, close, fluent::kClose, Scaled(10), chrome.ink);
    if (close_key_focused_ && ::GetFocus() == hwnd()) {
      PhiStrokeRoundRectAA(dc, close, Scaled(5), chrome.ink,
                           std::max(1, Scaled(1)));
    }
  }

 private:
  bool close_key_focused_ = false;
  enum class DragKind { kField, kIntensity, kNoise };

  SIZE PanelSize() const {
    return advanced_ ? SIZE{Scaled(kAdvancedWidth), Scaled(kAdvancedHeight + kCloseRowHeight)}
                     : SIZE{Scaled(kCompactWidth), Scaled(kCompactHeight + kCloseRowHeight)};
  }

  RECT CloseRect() const {
    const int width = Scaled(advanced_ ? kAdvancedWidth : kCompactWidth);
    const int top = Scaled(advanced_ ? kAdvancedHeight : kCompactHeight);
    return {width - Scaled(36), top, width - Scaled(4),
            top + Scaled(32)};
  }

  // The Mac resizes the panel about its top centre (onResize).
  void SetAdvanced(bool advanced) {
    if (dragging_) {
      dragging_ = false;
      capture_.Release();
      Edit(press_palette_, drag_palette_);
    }
    hovered_preset_ = -1;
    if (advanced) {
      FocusSelectedPreset();
    }
    RECT before = {};
    ::GetWindowRect(hwnd(), &before);
    advanced_ = advanced;
    const SIZE size = PanelSize();
    const int left = (before.left + before.right) / 2 - size.cx / 2;
    RECT target = {left, before.top, left + size.cx, before.top + size.cy};
    // Stay on the monitor's work area.
    MONITORINFO monitor = {sizeof(monitor)};
    if (::GetMonitorInfoW(
            ::MonitorFromWindow(hwnd(), MONITOR_DEFAULTTONEAREST), &monitor)) {
      const RECT& work = monitor.rcWork;
      const int dx = std::max<int>(work.left - target.left,
                                   std::min<int>(0, work.right - target.right));
      const int dy = std::max<int>(work.top - target.top,
                                   std::min<int>(0, work.bottom - target.bottom));
      ::OffsetRect(&target, dx, dy);
    }
    MoveTo(target);
    RebuildHits();
    Invalidate();
  }

  // --- The model --------------------------------------------------------------

  // The record being edited: the drag's palette while one runs, else the
  // draft or the host's record, else the Mac's seed from the Space's
  // resolved overlay colour at full brightness.
  PhiThemePalette Current() const {
    if (dragging_) {
      return drag_palette_;
    }
    if (draft_) {
      return editor_.palette ? *editor_.palette : Seed();
    }
    SpacesHost* spaces = controller_ ? controller_->spaces_host() : nullptr;
    if (spaces) {
      if (std::optional<PhiThemePalette> stored = spaces->SpacePalette(space_id_)) {
        return *stored;
      }
    }
    return Seed();
  }

  PhiThemePalette Seed() const {
    const bool dark = QueryPalette().dark;
    const PhiTheme& theme = PhiThemeById(BaseThemeId());
    return PhiThemePalette::FromColor(dark ? theme.dark.overlay
                                           : theme.light.overlay,
                                     dark)
        .SettingBrightness(1);
  }

  // The Mac's resolvedThemeId: the Space's pin, else the app-wide theme.
  std::string BaseThemeId() const {
    if (draft_) {
      return editor_.base_theme_id;
    }
    SpacesHost* spaces = controller_ ? controller_->spaces_host() : nullptr;
    ChromePrefsHost* prefs = controller_ ? controller_->prefs_host() : nullptr;
    if (!spaces || !prefs) {
      return std::string("pure");
    }
    const std::string pinned = spaces->SpaceThemeId(space_id_);
    return pinned.empty() ? prefs->ThemeId() : pinned;
  }

  // What the handles show: mid-animation, the eased blend from the click's
  // start towards the committed record.
  PhiThemePalette Displayed() const {
    const PhiThemePalette target = Current();
    if (!animating_) {
      return target;
    }
    const double t = EaseOut(
        static_cast<double>(::GetTickCount64() - animation_start_) /
        kClickAnimationMs);
    PhiThemePalette shown = target;
    shown.hue = LerpHue(animation_from_.hue, target.hue, t);
    shown.hue -= std::floor(shown.hue);
    shown.saturation = animation_from_.saturation +
                       (target.saturation - animation_from_.saturation) * t;
    return shown;
  }

  // A persisted edit: the host's record (one write, fanned out to every
  // window of the Space), or the draft's binding.
  void Commit(const PhiThemePalette& palette) {
    if (draft_) {
      editor_.palette = palette;
      if (editor_.on_change) {
        editor_.on_change(palette);
      }
    } else if (SpacesHost* spaces =
                   controller_ ? controller_->spaces_host() : nullptr) {
      spaces->SetSpacePalette(space_id_, palette);
    }
    RebuildHits();
    Invalidate();
  }

  // A pointer move: the windows follow without a write.
  void Preview(const PhiThemePalette& palette) {
    if (draft_) {
      editor_.palette = palette;
      if (editor_.on_change) {
        editor_.on_change(palette);
      }
    } else if (SpacesHost* spaces =
                   controller_ ? controller_->spaces_host() : nullptr) {
      spaces->PreviewSpacePalette(space_id_, palette);
    }
    Invalidate();
  }

  // A manual edit (a handle, a harmony, a slider, an arrow key): the first
  // one remembers the palette it started from, for Reset and Save; coming
  // back to that palette forgets it again.
  void Edit(const PhiThemePalette& before, const PhiThemePalette& after) {
    if (after != before && !unedited_) {
      unedited_ = before;
    }
    if (unedited_ && after == *unedited_) {
      unedited_.reset();
    }
    Commit(after);
  }

  // A swatch or Reset: the handles ease over to the palette.
  void Select(const PhiThemePalette& palette) {
    const PhiThemePalette from = Current();
    Commit(palette);
    if (palette != from) {
      StartAnimation(from);
    }
  }

  void StartAnimation(const PhiThemePalette& from) {
    animation_from_ = from;
    animation_start_ = ::GetTickCount64();
    animating_ = true;
    if (!animation_.valid()) {
      animation_ = NewTimer();
    }
    animation_.Start(kAnimationTickMs, /*coalescable=*/true);
  }

  // A built-in swatch keeps the current Intensity and Noise
  // (applyingCurrentEffects); a saved one is applied as it was saved.
  PhiThemePalette Applied(int index, const PhiThemePalette& current) const {
    const std::vector<PhiThemePalette> presets = Presets();
    if (index < 0 || index >= static_cast<int>(presets.size())) {
      return current;
    }
    const PhiThemePalette& preset = presets[static_cast<size_t>(index)];
    return index < kRecommendedCount
               ? preset.SettingOpacity(current.opacity)
                     .SettingNoise(current.noise)
               : preset;
  }

  void SelectPreset(int index) {
    if (index < 0 || index >= static_cast<int>(Presets().size())) {
      return;
    }
    unedited_.reset();
    Select(Applied(index, Current()));
  }

  std::vector<PhiThemePalette> SavedPalettes() const {
    SpacesHost* spaces = controller_ ? controller_->spaces_host() : nullptr;
    return spaces ? spaces->SavedThemePalettes()
                  : std::vector<PhiThemePalette>();
  }

  // The recommendations, then the saved colours.
  std::vector<PhiThemePalette> Presets() const {
    std::vector<PhiThemePalette> presets = RecommendedPalettes();
    const std::vector<PhiThemePalette> saved = SavedPalettes();
    presets.insert(presets.end(), saved.begin(), saved.end());
    return presets;
  }

  int PageCount() const {
    const int count =
        kRecommendedCount + static_cast<int>(SavedPalettes().size());
    return std::max(1, (count + kSwatchesPerPage - 1) / kSwatchesPerPage);
  }

  // The strip's page showing the current palette, when a swatch holds it.
  void FocusSelectedPreset() {
    const std::vector<PhiThemePalette> presets = Presets();
    const PhiThemePalette current = Current();
    for (size_t i = 0; i < presets.size(); ++i) {
      if (Applied(static_cast<int>(i), current) == current) {
        preset_page_ = static_cast<int>(i) / kSwatchesPerPage;
        return;
      }
    }
  }

  void SavePalette() {
    SpacesHost* spaces = controller_ ? controller_->spaces_host() : nullptr;
    if (!spaces) {
      return;
    }
    std::vector<PhiThemePalette> saved = spaces->SavedThemePalettes();
    saved.push_back(Current());
    spaces->SetSavedThemePalettes(saved);
    unedited_.reset();
    preset_page_ = (kRecommendedCount + static_cast<int>(saved.size()) - 1) /
                   kSwatchesPerPage;
    hovered_preset_ = -1;
    RebuildHits();
    Invalidate();
  }

  void RemoveSavedPalette(int index) {
    SpacesHost* spaces = controller_ ? controller_->spaces_host() : nullptr;
    const int saved_index = index - kRecommendedCount;
    if (!spaces || saved_index < 0) {
      return;
    }
    std::vector<PhiThemePalette> saved = spaces->SavedThemePalettes();
    if (saved_index >= static_cast<int>(saved.size())) {
      return;
    }
    saved.erase(saved.begin() + saved_index);
    spaces->SetSavedThemePalettes(saved);
    preset_page_ = std::min(preset_page_, PageCount() - 1);
    hovered_preset_ = -1;
    ClampGridScroll();
    RebuildHits();
    Invalidate();
  }

  // --- Geometry: compact ----------------------------------------------------------

  // One row of the compact grid: up to seven preset indices, or the
  // separator between the saved and the built-in swatches.
  struct GridRow {
    std::vector<int> indices;
    bool separator = false;
    int top = 0;  // Content y, before the scroll.
    int height = 0;
  };

  // The saved colours newest first, the separator, then the built-ins.
  std::vector<GridRow> GridRows() const {
    std::vector<GridRow> rows;
    const int saved = static_cast<int>(SavedPalettes().size());
    const auto chunk = [&](const std::vector<int>& indices) {
      for (size_t i = 0; i < indices.size(); i += kSwatchesPerPage) {
        GridRow row;
        row.indices.assign(
            indices.begin() + static_cast<ptrdiff_t>(i),
            indices.begin() + static_cast<ptrdiff_t>(std::min(
                                  indices.size(), i + kSwatchesPerPage)));
        row.height = Scaled(kSwatchSlot);
        rows.push_back(std::move(row));
      }
    };
    if (saved > 0) {
      std::vector<int> indices;
      for (int i = kRecommendedCount + saved - 1; i >= kRecommendedCount; --i) {
        indices.push_back(i);
      }
      chunk(indices);
      GridRow separator;
      separator.separator = true;
      separator.height = Scaled(1) + 2 * Scaled(kGridSeparatorPadV);
      rows.push_back(separator);
    }
    std::vector<int> built_in;
    for (int i = 0; i < kRecommendedCount; ++i) {
      built_in.push_back(i);
    }
    chunk(built_in);
    int y = 0;
    for (GridRow& row : rows) {
      row.top = y;
      y += row.height + Scaled(kGridRowGap);
    }
    return rows;
  }

  RECT GridViewport() const {
    return {Scaled(kCompactPad), Scaled(kCompactPad),
            Scaled(kCompactWidth) - Scaled(kCompactPad),
            Scaled(kCompactHeight) - Scaled(kCompactDisclosure)};
  }

  int GridContentHeight() const {
    const std::vector<GridRow> rows = GridRows();
    return rows.empty() ? 0 : rows.back().top + rows.back().height;
  }

  void ClampGridScroll() {
    const RECT viewport = GridViewport();
    grid_scroll_ = std::clamp(
        grid_scroll_, 0,
        std::max(0, GridContentHeight() -
                        static_cast<int>(viewport.bottom - viewport.top)));
  }

  // Slot `slot` of a row spanning [left, right): seven 24 slots with equal
  // spacers between them.
  RECT RowSlot(int left, int right, int top, int slot) const {
    const int side = Scaled(kSwatchSlot);
    const int gap = (right - left - kSwatchesPerPage * side) /
                    (kSwatchesPerPage - 1);
    const int x = left + slot * (side + gap);
    return {x, top, x + side, top + side};
  }

  RECT DisclosureRect() const {
    if (advanced_) {
      const int top = Scaled(kPadding) + Scaled(kStripHeight);
      return {Scaled(kPadding), top, Scaled(kAdvancedWidth) - Scaled(kPadding),
              top + Scaled(kAdvancedDisclosure)};
    }
    return {0, Scaled(kCompactHeight) - Scaled(kCompactDisclosure),
            Scaled(kCompactWidth), Scaled(kCompactHeight)};
  }

  // --- Geometry: expanded -----------------------------------------------------------

  RECT StripRect() const {
    return {Scaled(kPadding), Scaled(kPadding),
            Scaled(kAdvancedWidth) - Scaled(kPadding),
            Scaled(kPadding) + Scaled(kStripHeight)};
  }

  RECT StripButton(bool next) const {
    const RECT strip = StripRect();
    const int side = Scaled(kStripButton);
    return next ? RECT{strip.right - side, strip.top, strip.right, strip.bottom}
                : RECT{strip.left, strip.top, strip.left + side, strip.bottom};
  }

  RECT StripSlot(int slot) const {
    const RECT strip = StripRect();
    const int side = Scaled(kStripButton);
    return RowSlot(strip.left + side + Scaled(kStripRowPad),
                   strip.right - side - Scaled(kStripRowPad), strip.top, slot);
  }

  RECT FieldRect() const {
    const int top = DisclosureRect().bottom;
    return {Scaled(kPadding), top, Scaled(kPadding) + Scaled(kField),
            top + Scaled(kField)};
  }

  // The handles' travel: the field inset by the grab radius across and by
  // the control rows plus that radius top and bottom (the larger margin on
  // both ends keeps the centre fixed).
  RECT TravelRect() const {
    const RECT field = FieldRect();
    const int dx = Scaled(kHandleHitRadius);
    const int dy = Scaled(kFieldBottomPadding) + Scaled(24) +
                   Scaled(kHandleHitRadius) + Scaled(4);
    return {field.left + dx, field.top + dy, field.right - dx,
            field.bottom - dy};
  }

  PointF HandleCenter(const PhiThemePalette& palette, int index) const {
    const RECT travel = TravelRect();
    const PhiThemePalette::Point p = palette.HandlePosition(index);
    return {travel.left + p.x * (travel.right - travel.left),
            travel.top + p.y * (travel.bottom - travel.top)};
  }

  PhiThemePalette::Point UnitPoint(POINT pt) const {
    const RECT travel = TravelRect();
    return {static_cast<double>(pt.x - travel.left) /
                std::max<LONG>(1, travel.right - travel.left),
            static_cast<double>(pt.y - travel.top) /
                std::max<LONG>(1, travel.bottom - travel.top)};
  }

  RECT AppearanceGroup() const {
    const RECT field = FieldRect();
    const int width = 2 * Scaled(kToolButton) + 2 * Scaled(kToolPad);
    const int left = (field.left + field.right) / 2 - width / 2;
    const int top = field.top + Scaled(kFieldTopPadding);
    return {left, top, left + width,
            top + Scaled(kToolButton) + 2 * Scaled(kToolPad)};
  }

  RECT HarmonyGroup() const {
    const RECT field = FieldRect();
    const int width = 4 * Scaled(kToolButton) + 2 * Scaled(kToolPad);
    const int left = (field.left + field.right) / 2 - width / 2;
    const int bottom = field.bottom - Scaled(kFieldBottomPadding);
    return {left, bottom - Scaled(kToolButton) - 2 * Scaled(kToolPad),
            left + width, bottom};
  }

  // Reset then Save at the field's top trailing corner, 2 apart.
  RECT EditButton(bool save) const {
    const RECT field = FieldRect();
    const int side = Scaled(kStripButton);
    const int right = field.right - Scaled(kFieldTopPadding) -
                      (save ? 0 : side + Scaled(2));
    const int top = field.top + Scaled(kFieldTopPadding);
    return {right - side, top, right, top + side};
  }

  RECT ToolButton(const RECT& group, int index) const {
    const int button = Scaled(kToolButton);
    const int left = group.left + Scaled(kToolPad) + index * button;
    const int top = (group.top + group.bottom) / 2 - button / 2;
    return {left, top, left + button, top + button};
  }

  RECT EffectRect(bool noise) const {
    const int top = FieldRect().bottom + Scaled(kEffectsGap);
    const int left = Scaled(kPadding);
    const int split = left + Scaled(kIntensityWidth);
    return noise ? RECT{split + Scaled(kEffectsSpacing), top,
                        Scaled(kAdvancedWidth) - Scaled(kPadding),
                        top + Scaled(kEffectsHeight)}
                 : RECT{left, top, split, top + Scaled(kEffectsHeight)};
  }

  // The thumb's centre travels the slider inset by half its height.
  double EffectValue(bool noise, POINT pt) const {
    const RECT rect = EffectRect(noise);
    const double inset = (rect.bottom - rect.top) / 2.0;
    const double travel = (rect.right - rect.left) - 2 * inset;
    return std::clamp((pt.x - rect.left - inset) / std::max(1.0, travel), 0.0,
                      1.0);
  }

  double EffectThumbX(bool noise, double value) const {
    const RECT rect = EffectRect(noise);
    const double inset = (rect.bottom - rect.top) / 2.0;
    return rect.left + inset + value * ((rect.right - rect.left) - 2 * inset);
  }

  // THE layout pass: the hits for the current mode.
  void BuildLayout() { RebuildHits(); }

  // `badge_slot`: the whole slot, when the badge may be offered (null for
  // a swatch the grid's edge cuts).
  void AddPresetHit(const RECT& slot,
                    int index,
                    const PhiThemePalette& current,
                    const RECT* badge_slot) {
    const PhiThemePalette applied = Applied(index, current);
    std::wstring name =
        PhiStrF("theme.editor.presetColor", {std::to_wstring(index + 1)});
    const bool dark = QueryPalette().dark;
    for (int i = 0; i < applied.color_count(); ++i) {
      const PhiColor color = SwatchColor(applied, i, dark);
      wchar_t hex[8];
      std::swprintf(hex, std::size(hex), L"#%02X%02X%02X",
                    static_cast<unsigned>(PhiRed(color)),
                    static_cast<unsigned>(PhiGreen(color)),
                    static_cast<unsigned>(PhiBlue(color)));
      name += i ? L" → " : L" · ";
      name += hex;
    }
    AddHit(slot, kPresetKey + index, name, PhiHitRole::kToggle,
           applied == current);
    // The badge after its swatch: the later hit is the one on top, and the
    // badge sits past the swatch's trailing edge, in its hover frame.
    if (index >= kRecommendedCount && badge_slot) {
      AddHit(DeleteBadge(*badge_slot), kDeleteKey + index,
             std::wstring(PhiStr("theme.editor.deleteColor")),
             PhiHitRole::kButton);
    }
  }

  RECT DeleteBadge(const RECT& slot) const {
    const int badge = Scaled(kDeleteBadge);
    const int right = slot.right + Scaled(kSavedHoverExtra);
    return {right - badge, slot.bottom - badge, right, slot.bottom};
  }

  void RebuildHits() {
    ClearHits();
    const PhiThemePalette palette = Current();
    AddHit(CloseRect(), kCloseKey,
           std::wstring(PhiStr("accountDataExport.closeButton")),
           PhiHitRole::kButton);
    AddHit(DisclosureRect(), kDisclosureKey,
           std::wstring(PhiStr(advanced_ ? "theme.editor.collapse"
                                         : "theme.editor.customize")),
           PhiHitRole::kButton);
    if (!advanced_) {
      const RECT viewport = GridViewport();
      AddHit(viewport, kGridKey, std::wstring(), PhiHitRole::kGroup);
      for (const GridRow& row : GridRows()) {
        if (row.separator) {
          continue;
        }
        const int top = viewport.top + row.top - grid_scroll_;
        if (top + row.height <= viewport.top || top >= viewport.bottom) {
          continue;
        }
        for (size_t slot = 0; slot < row.indices.size(); ++slot) {
          RECT cell = RowSlot(viewport.left, viewport.right, top,
                              static_cast<int>(slot));
          // A row cut by the viewport's edge takes clicks only where it
          // shows, so it never covers the disclosure below.
          RECT visible = {};
          if (::IntersectRect(&visible, &cell, &viewport)) {
            AddPresetHit(visible, row.indices[slot], palette,
                         ::EqualRect(&visible, &cell) ? &cell : nullptr);
          }
        }
      }
      return;
    }
    // The field is ONE hit: the handles are found from the press point
    // (BeginDrag), as on the Mac. Per-handle hits would name them for a
    // screen reader but also raise the base's tooltip ("Color 1") under
    // the pointer on every click, which the Mac's handles never do.
    AddHit(FieldRect(), kFieldKey, std::wstring(), PhiHitRole::kGroup);
    AddHit(EffectRect(false), kIntensityKey,
           std::wstring(PhiStr("theme.editor.intensity")),
           PhiHitRole::kSlider);
    AddHit(EffectRect(true), kNoiseKey,
           std::wstring(PhiStr("theme.editor.noise")), PhiHitRole::kSlider);
    const bool dark = QueryPalette().dark;
    const RECT appearance = AppearanceGroup();
    AddHit(ToolButton(appearance, 0), kLightKey,
           std::wstring(PhiStr("themes.appearance.lightOption")),
           PhiHitRole::kToggle, /*selected=*/!dark);
    AddHit(ToolButton(appearance, 1), kDarkKey,
           std::wstring(PhiStr("themes.appearance.darkOption")),
           PhiHitRole::kToggle, /*selected=*/dark);
    const RECT harmony = HarmonyGroup();
    for (size_t i = 0; i < kHarmonies.size(); ++i) {
      AddHit(ToolButton(harmony, static_cast<int>(i)),
             kHarmonyKey + static_cast<int>(i),
             std::wstring(PhiStr(HarmonyLabelKey(kHarmonies[i]))),
             PhiHitRole::kToggle,
             HarmonySelected(palette.harmony, kHarmonies[i]));
    }
    if (unedited_) {
      AddHit(EditButton(false), kResetKey,
             std::wstring(PhiStr("theme.editor.reset")), PhiHitRole::kButton);
      AddHit(EditButton(true), kSaveKey,
             std::wstring(PhiStr("theme.editor.save")), PhiHitRole::kButton);
    }
    const int pages = PageCount();
    preset_page_ = std::clamp(preset_page_, 0, pages - 1);
    if (preset_page_ > 0) {
      AddHit(StripButton(false), kPreviousKey,
             std::wstring(PhiStr("theme.editor.previousColors")),
             PhiHitRole::kButton);
    }
    if (preset_page_ + 1 < pages) {
      AddHit(StripButton(true), kNextKey,
             std::wstring(PhiStr("theme.editor.nextColors")),
             PhiHitRole::kButton);
    }
    const int count = static_cast<int>(Presets().size());
    for (int slot = 0; slot < kSwatchesPerPage; ++slot) {
      const int index = preset_page_ * kSwatchesPerPage + slot;
      if (index >= count) {
        break;
      }
      const RECT cell = StripSlot(slot);
      AddPresetHit(cell, index, palette, &cell);
    }
  }

  // --- The drags --------------------------------------------------------------------

  void BeginDrag(POINT pt, DragKind kind) {
    animating_ = false;
    animation_.Stop();
    press_palette_ = Current();
    drag_palette_ = press_palette_;
    press_pt_ = pt;
    drag_kind_ = kind;
    drag_index_ = -1;
    gesture_moved_ = false;
    previewed_ = false;
    dragging_ = true;
    capture_ = BeginCapture();
    if (kind != DragKind::kField) {
      // The slider's value follows the press at once (minimumDistance 0).
      Drag(pt);
    }
  }

  void Drag(POINT pt) {
    PhiThemePalette next = drag_palette_;
    if (drag_kind_ == DragKind::kIntensity) {
      next = press_palette_.SettingOpacity(EffectValue(false, pt));
    } else if (drag_kind_ == DragKind::kNoise) {
      next = press_palette_.SettingNoise(EffectValue(true, pt));
    } else {
      if (std::hypot(pt.x - press_pt_.x, pt.y - press_pt_.y) >=
          Scaled(kClickSlop)) {
        gesture_moved_ = true;
      }
      if (drag_index_ < 0) {
        if (!gesture_moved_) {
          return;
        }
        // The handle nearest the PRESS within the grab radius; a drag that
        // starts on none moves nothing.
        double best = Scaled(kHandleHitRadius) + 0.5;
        for (int i = 0; i < press_palette_.color_count(); ++i) {
          const PointF c = HandleCenter(press_palette_, i);
          const double distance = std::hypot(c.x - press_pt_.x,
                                             c.y - press_pt_.y);
          if (distance <= best) {
            best = distance;
            drag_index_ = i;
          }
        }
        if (drag_index_ < 0) {
          return;
        }
        drag_origin_ = press_palette_.HandlePosition(drag_index_);
      }
      const RECT travel = TravelRect();
      const PhiThemePalette::Point point = {
          drag_origin_.x + static_cast<double>(pt.x - press_pt_.x) /
                               std::max<LONG>(1, travel.right - travel.left),
          drag_origin_.y + static_cast<double>(pt.y - press_pt_.y) /
                               std::max<LONG>(1, travel.bottom - travel.top)};
      next = press_palette_.MovingHandle(drag_index_, point,
                                         /*snap_to_center=*/true);
    }
    if (next == drag_palette_) {
      return;
    }
    drag_palette_ = next;
    previewed_ = true;
    Preview(next);
  }

  void EndDrag(POINT pt) {
    if (!dragging_) {
      return;
    }
    const PhiThemePalette from = press_palette_;
    PhiThemePalette result = drag_palette_;
    bool click = false;
    if (drag_kind_ == DragKind::kField) {
      Drag(pt);
      result = drag_palette_;
      if (drag_index_ < 0 && !gesture_moved_) {
        // A click places the PRIMARY handle, with an eased transition.
        click = true;
        result = press_palette_.MovingHandle(0, UnitPoint(pt),
                                             /*snap_to_center=*/true);
      }
    }
    dragging_ = false;
    capture_.Release();
    if (result != from) {
      Edit(from, result);
    } else if (previewed_) {
      // Previews ran and came back to the start: land the record again.
      Commit(from);
    }
    if (click && result != from) {
      StartAnimation(from);
    }
    if (dismiss_pending_ || ::GetActiveWindow() != hwnd()) {
      dismiss_pending_ = false;
      PhiPopover::OnDismiss();
    }
  }

  // --- Paint --------------------------------------------------------------------------

  COLORREF Wash(const PhiPalette& chrome, int alpha) const {
    return PhiBlend(chrome.ink, chrome.flyout, alpha);
  }

  // A button's wash: selected ink 6 % (dark: white 20 %), hovered 4 %.
  COLORREF ButtonWash(const PhiPalette& chrome, bool selected,
                      bool hovered) const {
    if (selected) {
      return Wash(chrome, chrome.dark ? 51 : 15);
    }
    return hovered ? Wash(chrome, 10) : chrome.flyout;
  }

  bool Hovered(int key) const {
    const int index = hovered();
    return index >= 0 && index < static_cast<int>(hits().size()) &&
           hits()[static_cast<size_t>(index)].key == key;
  }

  void FillRect(HDC dc, const RECT& r, COLORREF color) const {
    HBRUSH brush = ::CreateSolidBrush(color);
    ::FillRect(dc, &r, brush);
    ::DeleteObject(brush);
  }

  // One preset swatch in its 24 slot: the palette as the sidebar lays it
  // (the primary, its accents fading in), an 18 disc with a faint rim; a
  // ring round the slot when selected; the delete badge on a hovered saved
  // colour.
  // The tooltip and accessible name describe the same stops as the disc.
  static PhiColor SwatchColor(const PhiThemePalette& applied, int index,
                              bool dark) {
    return applied.color_count() > 1 ? applied.ResolvedColor(index, dark)
                                     : applied.SelectionColor(0, dark);
  }

  void PaintSwatch(HDC dc, const PhiPalette& chrome, const RECT& cell,
                   int index, const PhiThemePalette& current) {
    const bool dark = chrome.dark;
    const PhiThemePalette applied = Applied(index, current);
    const int disc = Scaled(kSwatch);
    const int cx = (cell.left + cell.right) / 2;
    const int cy = (cell.top + cell.bottom) / 2;
    const RECT swatch = {cx - disc / 2, cy - disc / 2, cx - disc / 2 + disc,
                         cy - disc / 2 + disc};
    const int count = std::clamp(applied.color_count(), 1, 3);
    std::array<PhiColor, 3> colors = {};
    for (int i = 0; i < 3; ++i) {
      colors[static_cast<size_t>(i)] =
          SwatchColor(applied, std::min(i, count - 1), dark);
    }
    for (int y = swatch.top; y < swatch.bottom; ++y) {
      const double position =
          disc > 1 ? static_cast<double>(y - swatch.top) / (disc - 1) : 0;
      FillRect(dc, {swatch.left, y, swatch.right, y + 1},
               PhiNavigationPaletteAt(colors, count, position));
    }
    PhiKnockOutRoundRectAA(dc, swatch, disc / 2, chrome.flyout);
    PhiStrokeEllipseAA(dc, swatch, Wash(chrome, dark ? 77 : 26), 1);
    if (applied == current) {
      PhiStrokeEllipseAA(dc, cell, Wash(chrome, dark ? 77 : 46), 1);
    }
    if (index >= kRecommendedCount && index == hovered_preset_) {
      // The Mac's theme-editor-remove: a small disc with a bar.
      const RECT badge = DeleteBadge(cell);
      PhiFillEllipseAA(dc, badge, dark ? RGB(0, 0, 0) : RGB(255, 255, 255));
      PhiStrokeEllipseAA(dc, badge, Wash(chrome, 26), 1);
      const int mid = (badge.top + badge.bottom) / 2;
      const int inset = (badge.right - badge.left) / 4;
      FillRect(dc,
               {badge.left + inset, mid, badge.right - inset,
                mid + std::max(1, Scaled(1))},
               dark ? RGB(255, 255, 255) : RGB(0, 0, 0));
    }
  }

  void PaintGrid(HDC dc, const PhiPalette& chrome) {
    const RECT viewport = GridViewport();
    const PhiThemePalette current = Current();
    const int saved_dc = ::SaveDC(dc);
    // The last slot's delete badge reaches past the grid's trailing edge.
    ::IntersectClipRect(dc, viewport.left, viewport.top,
                        viewport.right + Scaled(kSavedHoverExtra),
                        viewport.bottom);
    for (const GridRow& row : GridRows()) {
      const int top = viewport.top + row.top - grid_scroll_;
      if (top + row.height <= viewport.top || top >= viewport.bottom) {
        continue;
      }
      if (row.separator) {
        const int y = top + Scaled(kGridSeparatorPadV);
        FillRect(dc,
                 {viewport.left + Scaled(kGridSeparatorPadH), y,
                  viewport.right - Scaled(kGridSeparatorPadH),
                  y + std::max(1, Scaled(1))},
                 Wash(chrome, 26));
        continue;
      }
      for (size_t slot = 0; slot < row.indices.size(); ++slot) {
        PaintSwatch(dc, chrome,
                    RowSlot(viewport.left, viewport.right, top,
                            static_cast<int>(slot)),
                    row.indices[slot], current);
      }
    }
    ::RestoreDC(dc, saved_dc);
  }

  // The disclosure: an arrow between two hairlines (ink 10 %), pointing
  // down to customise, up to go back to the presets; the up arrow shows
  // only under the pointer.
  void PaintDisclosure(HDC dc, const PhiPalette& chrome) {
    const RECT r = DisclosureRect();
    const bool hovered = Hovered(kDisclosureKey);
    const bool arrow = !advanced_ || hovered;
    const int inset = advanced_ ? 0 : Scaled(kCompactSeparatorInset);
    const int mid_x = (r.left + r.right) / 2;
    const int mid_y = (r.top + r.bottom) / 2;
    const int half_gap = arrow ? Scaled(kDisclosureArrow) / 2 : 0;
    const COLORREF line = Wash(chrome, 26);
    const int thickness = std::max(1, Scaled(1));
    FillRect(dc, {r.left + inset, mid_y, mid_x - half_gap, mid_y + thickness},
             line);
    FillRect(dc, {mid_x + half_gap, mid_y, r.right - inset, mid_y + thickness},
             line);
    if (!arrow) {
      return;
    }
    // theme-editor-expand: a 16-pt chevron "<" turned to point down (−90°)
    // or up (+90°), stroked 1.2.
    const double unit = Scaled(100) / 100.0;
    const auto turned = [&](double x, double y) {
      const double dx = x - 8, dy = y - 8;
      // −90° (counter-clockwise on screen) for down; +90° for up.
      const double rx = advanced_ ? -dy : dy;
      const double ry = advanced_ ? dx : -dx;
      return PointF{mid_x + rx * unit, mid_y + ry * unit};
    };
    StrokePolyline(dc,
                   {turned(10.9088, 3), turned(5.81766, 8.09117),
                    turned(10.9088, 13.1823)},
                   1.2 * unit, chrome.ink);
  }

  const std::vector<uint8_t>& GridBitmap(bool dark, COLORREF ground,
                                         int size) {
    // For the process: the grid depends on the appearance, the ground and
    // the size only.
    static base::NoDestructor<std::vector<Grid>> cache;
    std::vector<Grid>& grids = *cache;
    for (const Grid& grid : grids) {
      if (grid.dark == dark && grid.size == size && grid.ground == ground) {
        return grid.bgra;
      }
    }
    if (grids.size() >= 4) {
      grids.erase(grids.begin());
    }
    grids.push_back(
        {dark, ground, size, RenderGrid(dark, ground, size, Scaled(100) / 100.0)});
    return grids.back().bgra;
  }

  void PaintField(HDC dc, const PhiThemePalette& palette,
                  const PhiPalette& chrome) {
    const bool dark = chrome.dark;
    const RECT field = FieldRect();
    const int size = field.right - field.left;
    const std::vector<uint8_t>& bgra = GridBitmap(dark, chrome.flyout, size);
    PhiDrawBgra(dc, field, bgra.data(), size, size);
    PhiKnockOutRoundRectAA(dc, field, Scaled(kFieldRadius), chrome.flyout);
    // The handles, the primary first so the smaller linked ones sit on top,
    // each the selected HSL colour (before the backdrop compositing) under
    // a 2-pt white rim.
    for (int i = 0; i < palette.color_count(); ++i) {
      const PointF c = HandleCenter(palette, i);
      const double radius = Scaled(kHandleDiameter[static_cast<size_t>(i)]) / 2.0;
      const RECT dot = CircleRect(c.x, c.y, radius);
      PhiFillEllipseAA(dc, dot, palette.SelectionColor(i, dark));
      PhiStrokeEllipseAA(dc, dot, RGB(0xFF, 0xFF, 0xFF), Scaled(kHandleRim));
    }
  }

  void PaintFieldControls(HDC dc, const PhiThemePalette& palette,
                          const PhiPalette& chrome) {
    const bool dark = chrome.dark;
    if (unedited_) {
      for (const bool is_save : {false, true}) {
        const RECT button = EditButton(is_save);
        if (Hovered(is_save ? kSaveKey : kResetKey)) {
          PhiFillEllipseAA(dc, button, ButtonWash(chrome, false, true));
        }
        PhiDrawIconGlyph(dc, button, is_save ? fluent::kSave : fluent::kUndo,
                         Scaled(13), chrome.ink);
      }
    }
    const RECT appearance = AppearanceGroup();
    for (int i = 0; i < 2; ++i) {
      const bool selected = (i == 1) == dark;
      const int key = i == 0 ? kLightKey : kDarkKey;
      const RECT button = ToolButton(appearance, i);
      const COLORREF wash = ButtonWash(chrome, selected, Hovered(key));
      if (wash != chrome.flyout) {
        PhiFillEllipseAA(dc, button, wash);
      }
      // Glyph ink: full when selected, 30 % otherwise.
      const COLORREF ink = PhiBlend(chrome.ink, wash, selected ? 255 : 77);
      if (i == 0) {
        PaintSun(dc, button, ink);
      } else {
        PaintMoon(dc, button, ink, wash);
      }
    }
    const RECT harmony = HarmonyGroup();
    for (size_t i = 0; i < kHarmonies.size(); ++i) {
      const bool selected = HarmonySelected(palette.harmony, kHarmonies[i]);
      const int key = kHarmonyKey + static_cast<int>(i);
      const RECT button = ToolButton(harmony, static_cast<int>(i));
      const COLORREF wash = ButtonWash(chrome, selected, Hovered(key));
      if (wash != chrome.flyout) {
        PhiFillEllipseAA(dc, button, wash);
      }
      PaintHarmonyGlyph(dc, button, kHarmonies[i], chrome.ink, wash, dark);
    }
  }

  // ThemeEditorEffectSlider: a capsule outline (ink 6 %), evenly spaced
  // tick dots (ink 30 %, hidden under the thumb, swelling near it while
  // dragged) and a 28 thumb: Intensity's drop on a 6 % disc, Noise's
  // grain disc.
  void PaintEffectSlider(HDC dc, const PhiPalette& chrome, bool noise,
                         double value) {
    const RECT rect = EffectRect(noise);
    PhiStrokeCapsuleAA(dc, rect, Wash(chrome, 15), 1);
    const double thumb_x = EffectThumbX(noise, value);
    const double cy = (rect.top + rect.bottom) / 2.0;
    const int ticks = noise ? kNoiseTicks : kIntensityTicks;
    const bool active =
        dragging_ && drag_kind_ == (noise ? DragKind::kNoise
                                          : DragKind::kIntensity);
    const double unit = Scaled(100) / 100.0;
    for (int tick = 0; tick < ticks; ++tick) {
      const double x = EffectThumbX(noise, static_cast<double>(tick) /
                                               (ticks - 1));
      const double distance = std::fabs(x - thumb_x);
      const double visible =
          std::clamp((distance - kEffectThumb * unit / 2) / (4 * unit), 0.0,
                     1.0);
      if (visible <= 0) {
        continue;
      }
      double scale = 1;
      if (active) {
        const double proximity =
            std::clamp((44 * unit - distance) / (30 * unit), 0.0, 1.0);
        scale += 0.55 * proximity * proximity * (3 - 2 * proximity);
      }
      PhiFillEllipseAA(
          dc, CircleRect(x, cy, std::max(1.0, unit * scale)),
          PhiBlend(chrome.ink, chrome.flyout,
                   static_cast<int>(std::lround(77 * visible))));
    }
    const double radius = kEffectThumb * unit / 2;
    PhiFillEllipseAA(dc, CircleRect(thumb_x, cy, radius), Wash(chrome, 15));
    // The 22 (Intensity) and 28 (Noise) icon boxes, centred on the thumb.
    if (!noise) {
      const double ox = thumb_x - 11 * unit;
      const double oy = cy - 11 * unit;
      const auto at = [&](double x, double y) {
        return PointF{ox + x * unit, oy + y * unit};
      };
      std::vector<PointF> drop = {at(14.7334, 11.9617)};
      AppendCubic(drop, at(14.7334, 14.567), at(13.1664, 16), at(11.2334, 16));
      AppendCubic(drop, at(9.3004, 16), at(7.7334, 14.567),
                  at(7.7334, 11.9617));
      AppendCubic(drop, at(7.7334, 9.35634), at(11.2334, 5), at(11.2334, 5));
      AppendCubic(drop, at(11.2334, 5), at(14.7334, 9.35634),
                  at(14.7334, 11.9617));
      StrokePolyline(dc, drop, 1.2 * unit, chrome.ink);
      return;
    }
    const double ox = thumb_x - 14 * unit;
    const double oy = cy - 14 * unit;
    const RECT ring =
        CircleRect(ox + 13.6 * unit, oy + 14 * unit, 6 * unit + 0.6 * unit);
    PhiStrokeEllipseAA(dc, ring, chrome.ink,
                       std::max(1, static_cast<int>(std::lround(1.2 * unit))));
    constexpr std::array<std::pair<double, double>, 9> kGrain = {{
        {12.05, 13.75}, {14.05, 15.75}, {12.05, 17.75},
        {9.05, 13.75},  {11.05, 15.75}, {15.05, 13.75},
        {17.05, 15.75}, {15.05, 17.75}, {18.05, 13.75},
    }};
    for (const auto& [x, y] : kGrain) {
      PhiFillEllipseAA(dc,
                       CircleRect(ox + x * unit, oy + y * unit,
                                  std::max(0.75 * unit, 0.75)),
                       chrome.ink);
    }
  }

  void PaintStrip(HDC dc, const PhiPalette& chrome) {
    const int pages = PageCount();
    // The paging chevrons, dimmed at the end they cannot pass.
    const auto chevron = [&](bool next) {
      const bool live = next ? preset_page_ + 1 < pages : preset_page_ > 0;
      const RECT button = StripButton(next);
      const int key = next ? kNextKey : kPreviousKey;
      if (live && Hovered(key)) {
        PhiFillEllipseAA(dc, button, ButtonWash(chrome, false, true));
      }
      PhiDrawIconGlyph(dc, button,
                       next ? fluent::kChevronRight : fluent::kChevronLeft,
                       Scaled(10), Wash(chrome, live ? 255 : 77));
    };
    chevron(false);
    chevron(true);
    const int count = static_cast<int>(Presets().size());
    const PhiThemePalette current = Current();
    for (int slot = 0; slot < kSwatchesPerPage; ++slot) {
      const int index = preset_page_ * kSwatchesPerPage + slot;
      if (index >= count) {
        break;
      }
      PaintSwatch(dc, chrome, StripSlot(slot), index, current);
    }
  }

  // Device-pixel position of a 22-grid glyph point inside `button`.
  double Gx(const RECT& button, double x) const {
    return button.left + x * (button.right - button.left) / kToolButton;
  }
  double Gy(const RECT& button, double y) const {
    return button.top + y * (button.bottom - button.top) / kToolButton;
  }
  double Gs(const RECT& button, double v) const {
    return v * (button.right - button.left) / kToolButton;
  }

  // theme-editor-sun: a 3-radius disc with eight short rays at radius ~6.
  void PaintSun(HDC dc, const RECT& button, COLORREF ink) const {
    const double cx = Gx(button, 11), cy = Gy(button, 11);
    PhiFillEllipseAA(dc, CircleRect(cx, cy, Gs(button, 3)), ink);
    const double ray = std::max(1.0, Gs(button, 0.7));
    for (int i = 0; i < 8; ++i) {
      const double a = i * 3.14159265358979323846 / 4;
      PhiFillEllipseAA(dc,
                       CircleRect(cx + std::cos(a) * Gs(button, 6.1),
                                  cy + std::sin(a) * Gs(button, 6.1), ray),
                       ink);
    }
  }

  // theme-editor-moon: a 5.5-radius disc bitten by a circle up and right.
  void PaintMoon(HDC dc, const RECT& button, COLORREF ink,
                 COLORREF wash) const {
    PhiFillEllipseAA(dc, CircleRect(Gx(button, 11), Gy(button, 11),
                                    Gs(button, 5.5)),
                     ink);
    PhiFillEllipseAA(dc, CircleRect(Gx(button, 14.2), Gy(button, 7.9),
                                    Gs(button, 4.45)),
                     wash);
  }

  // theme-editor-one-ring / count-two / analogous / count-three: a faint
  // 7-radius ring (ink 10 % light, white 30 % dark), the linked colours
  // as 1.5-radius dots joined by hairlines of the ring's ink. The
  // three-colour mark (d8af0a95) is a triangle at (11, 4), (4.5, 10.5) and
  // (17.5, 10.5).
  void PaintHarmonyGlyph(HDC dc, const RECT& button,
                         PhiThemePalette::Harmony harmony, COLORREF ink,
                         COLORREF wash, bool dark) const {
    const COLORREF faint = PhiBlend(ink, wash, dark ? 77 : 26);
    PhiStrokeEllipseAA(dc, CircleRect(Gx(button, 11), Gy(button, 11),
                                      Gs(button, 7)),
                       faint, std::max(1, Scaled(1)));
    std::vector<PointF> dots;
    switch (harmony) {
      case PhiThemePalette::Harmony::kSingle:
        dots = {{11, 11}};
        break;
      case PhiThemePalette::Harmony::kAnalogous:
        dots = {{5.5, 6.5}, {16.5, 6.5}};
        break;
      case PhiThemePalette::Harmony::kComplementary:
        dots = {{11, 4}, {11, 18}};
        break;
      case PhiThemePalette::Harmony::kSplitComplementary:
      case PhiThemePalette::Harmony::kAnalogousThree:
        dots = {{11, 4}, {4.5, 10.5}, {17.5, 10.5}};
        break;
    }
    if (dots.size() > 1) {
      std::vector<PointF> line;
      for (const PointF& d : dots) {
        line.push_back({Gx(button, d.x), Gy(button, d.y)});
      }
      if (dots.size() > 2) {
        line.push_back(line.front());
      }
      StrokePolyline(dc, line, std::max(1.0, Gs(button, 1)), faint);
    }
    for (const PointF& d : dots) {
      PhiFillEllipseAA(dc, CircleRect(Gx(button, d.x), Gy(button, d.y),
                                      Gs(button, 1.5)),
                       ink);
    }
  }

  struct Grid {
    bool dark = false;
    COLORREF ground = 0;
    int size = 0;
    std::vector<uint8_t> bgra;
  };

  // The controller outlives the panel (it owns the shell that owns it).
  RAW_PTR_EXCLUSION PhiShellWindow* const controller_;
  const std::string space_id_;
  const bool draft_ = false;
  PhiThemeDraftEditor editor_;
  std::function<void()> on_closed_;
  Placement placement_;
  // Compact (the preset grid) or expanded (the full editor).
  bool advanced_ = false;
  int grid_scroll_ = 0;
  // The drag.
  Capture capture_;
  bool dragging_ = false;
  DragKind drag_kind_ = DragKind::kField;
  bool gesture_moved_ = false;
  bool previewed_ = false;
  int drag_index_ = -1;
  PhiThemePalette::Point drag_origin_;
  POINT press_pt_ = {};
  PhiThemePalette press_palette_;
  PhiThemePalette drag_palette_;
  bool dismiss_pending_ = false;
  // The preset strip's page, the palette a manual edit started from (Reset
  // and Save show while it is set), and the swatch under the pointer with
  // when it got there.
  int preset_page_ = 0;
  std::optional<PhiThemePalette> unedited_;
  int hovered_preset_ = -1;
  ULONGLONG hovered_since_ = 0;
  // A click's handle transition.
  Timer animation_;
  bool animating_ = false;
  ULONGLONG animation_start_ = 0;
  PhiThemePalette animation_from_;
};

}  // namespace

void PhiOpenSpaceThemePanel(PhiShellWindow* controller,
                            const RECT& anchor_screen,
                            const std::string& space_id,
                            std::function<void()> on_closed) {
  if (!controller || !controller->shell_hwnd() || space_id.empty() ||
      !controller->spaces_host()) {
    if (on_closed) {
      on_closed();
    }
    return;
  }
  Panel* panel = new Panel(controller, space_id, std::move(on_closed));
  panel->DeleteWhenDestroyed();
  if (!panel->Open(controller->shell_hwnd(), anchor_screen, /*beside=*/false)) {
    delete panel;
  }
}

bool PhiOpenSpaceThemePanelBeside(PhiShellWindow* controller,
                                  HWND owner,
                                  const RECT& anchor_screen,
                                  const std::string& space_id) {
  if (!controller || !owner || space_id.empty() ||
      !controller->spaces_host()) {
    return false;
  }
  Panel* panel = new Panel(controller, space_id, std::function<void()>());
  panel->DeleteWhenDestroyed();
  if (!panel->Open(owner, anchor_screen, /*beside=*/true)) {
    delete panel;
    return false;
  }
  return true;
}

void PhiShowSpaceThemePanel(PhiShellWindow* controller,
                            const RECT& anchor_screen,
                            const std::string& space_id) {
  bool done = false;
  PhiOpenSpaceThemePanel(controller, anchor_screen, space_id,
                         [&done] { done = true; });
  if (done) {
    return;  // The panel never opened.
  }
  // A pipe verb that tore the controller down mid-loop would leave the
  // panel's back-pointer dangling; the coordinator defers them while a
  // modal scope is open. Unlike the loop this replaced, nothing lives on
  // this frame but the flag.
  PhiModalScope modal;
  MSG msg;
  while (!done && ::GetMessageW(&msg, nullptr, 0, 0)) {
    ::TranslateMessage(&msg);
    ::DispatchMessageW(&msg);
  }
}

PhiPopover* PhiOpenSpaceThemeDraftPanel(PhiShellWindow* controller,
                                        HWND owner,
                                        const RECT& anchor_screen,
                                        PhiThemeDraftEditor editor) {
  std::function<void()> on_closed = editor.on_closed;
  if (!owner) {
    if (on_closed) {
      on_closed();
    }
    return nullptr;
  }
  Panel* panel = new Panel(controller, std::move(editor));
  panel->DeleteWhenDestroyed();
  if (!panel->Open(owner, anchor_screen, /*beside=*/true)) {
    delete panel;
    if (on_closed) {
      on_closed();
    }
    return nullptr;
  }
  return panel;
}

}  // namespace phi_client
