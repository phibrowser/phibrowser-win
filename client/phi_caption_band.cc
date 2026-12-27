// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_caption_band.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#include <shellapi.h>
#include <windowsx.h>

#include "base/auto_reset.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "client/phi_animator.h"
#include "client/phi_backdrop.h"
#include "client/phi_dwrite.h"
#include "client/phi_util.h"
#include "client/phi_fluent.h"

namespace phi_client {

namespace {

void DrawGlyph(HDC dc, const RECT& r, const wchar_t* glyph, COLORREF ink) {
  if (r.right <= r.left) {
    return;
  }
  ::SetTextColor(dc, ink);
  PhiDrawTextAA(dc, glyph, -1, const_cast<RECT*>(&r),
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// An auto-hide taskbar on `edge` of `monitor` (ABE_*). It only slides out
// when the pointer reaches the screen edge over a window that does not
// cover the monitor exactly; a maximized window that does reads as
// fullscreen to the shell.
bool HasAutoHideAppBar(UINT edge, const RECT& monitor) {
  APPBARDATA bar = {sizeof(bar)};
  bar.uEdge = edge;
  bar.rc = monitor;
  return ::SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar) != 0;
}

}  // namespace

PhiCaptionBand::PhiCaptionBand(PhiCaptionShell* shell) : shell_(shell) {}

PhiCaptionBand::~PhiCaptionBand() {
  if (::IsWindow(island_)) ::DestroyWindow(island_);
  if (::IsWindow(notch_)) ::DestroyWindow(notch_);
}

void PhiCaptionBand::Install(HWND shell_hwnd) {
  shell_hwnd_ = shell_hwnd;
}

void PhiCaptionBand::InvalidateBand() {
  if (!shell_hwnd_) {
    return;
  }
  // Performance's buttons are the drawer's alone: repaint it, not the
  // shell's band (a full chrome paint per hover change).
  if (island_ && ::IsWindowVisible(island_) &&
      shell_->CaptionRects().mode == PhiLayoutMode::kPerformance) {
    PaintIsland();
    return;
  }
  const RECT band = shell_->CaptionRects().title_bar;
  ::InvalidateRect(shell_hwnd_, &band, FALSE);
}

void PhiCaptionBand::SetCaptionHot(int code) {
  if (hot_caption_ == code) {
    return;
  }
  hot_caption_ = code;
  InvalidateBand();
}

void PhiCaptionBand::SetCaptionPressed(int code) {
  if (pressed_caption_ == code) return;
  pressed_caption_ = code;
  InvalidateBand();
}

void PhiCaptionBand::SetActive(bool active) {
  if (active_ == active) return;
  active_ = active;
  InvalidateBand();
}

// --- Performance's window-button drawer (PHI-2238) -------------------------
//
// The three buttons in a shaped, layered CHILD of the shell at the window's
// top-right corner, above the page: part of the browser window, clipped by
// it (its top-right is the window's own rounded corner) and never outside
// it. At rest it is pushed up out of the client area but for its lip
// (kPerformanceDrawerLip), with a grip in the theme's accent; the pointer on
// the lip (or a tap on it) pulls it down, and it goes back shortly after the
// pointer leaves. Its ground is the sidebar's: with the sidebar on the OS
// backdrop, that tint at its alpha over the acrylic's neutral — what the
// glass reads as on a plain desktop, as the floating sidebar paints it (a
// child cannot blur what is behind the window). It answers HTCLIENT
// everywhere and handles its own presses.

namespace {
constexpr UINT_PTR kDrawerSlideTimer = 1;
constexpr UINT_PTR kDrawerCloseTimer = 2;
constexpr UINT_PTR kDrawerWatchTimer = 3;
constexpr double kDrawerSlideMs = 140.0;
constexpr UINT kDrawerCloseDelayMs = 450;

bool AnimationsOn() {
  return PhiAnimationsEnabled();
}

// The drawer's ground: the sidebar's, as the glass reads on a plain desktop
// while the sidebar stands on the OS backdrop.
COLORREF DrawerGround(const PhiPalette& p, bool glass) {
  if (!glass) return p.ground_top;
  const int alpha = PhiBackdropTintAlpha(p.dark ? 0 : 0xFFFFFF);
  const COLORREF g = p.ground_top;
  const COLORREF n = p.flyout;
  const auto mix = [&](int a, int b) {
    return (a * alpha + b * (255 - alpha) + 127) / 255;
  };
  return RGB(mix(GetRValue(g), GetRValue(n)), mix(GetGValue(g), GetGValue(n)),
             mix(GetBValue(g), GetBValue(n)));
}

void FireCaptionButton(HWND hwnd, int pressed);
}  // namespace

RECT PhiCaptionBand::DrawerRect() {
  const auto rects = shell_->CaptionRects();
  return RECT{rects.caption_min.left, rects.caption_min.top,
              rects.caption_close.right, rects.caption_close.bottom};
}

void PhiCaptionBand::SyncIsland() {
  SyncNotch();
  const auto rects = shell_->CaptionRects();
  if (rects.mode != PhiLayoutMode::kPerformance ||
      ::IsRectEmpty(&rects.caption_close) || shell_->CaptionShellFullscreen()) {
    if (island_) ::ShowWindow(island_, SW_HIDE);
    if (drawer_pinned_) {
      // Back to the lip for the next time the drawer shows.
      drawer_pinned_ = false;
      drawer_open_ = false;
      drawer_t_ = 0.0;
    }
    return;
  }
  if (!island_) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = IslandProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PhiCaptionIsland";
    ::RegisterClassW(&wc);
    island_ = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE,
        wc.lpszClassName, L"Window controls", WS_CHILD,
        0, 0, 0, 0, shell_hwnd_, nullptr, wc.hInstance, this);
    if (island_) ::SetTimer(island_, kDrawerWatchTimer, 100, nullptr);
  }
  if (!island_) return;
  if (rects.drawer_pinned != drawer_pinned_) {
    // The Sidecar pane opened or closed: out over the band above it, or
    // back to the lip unless the pointer is on the drawer.
    drawer_pinned_ = rects.drawer_pinned;
    if (drawer_pinned_) {
      SetDrawerOpen(true);
    } else if (!PointerOnIsland() && !pressed_caption_) {
      SetDrawerOpen(false);
    }
  }
  // Called from every chrome paint, window move and resize step: the layer
  // is only drawn again when something it shows has changed.
  PaintIsland(/*only_if_changed=*/true);
  PlaceIsland(/*show=*/true);
}

void PhiCaptionBand::PlaceIsland(bool show) {
  if (!island_) return;
  const RECT r = DrawerRect();
  const int height = r.bottom - r.top;
  const int lip =
      std::min(height, shell_->CaptionScaled(shell_metrics::kPerformanceDrawerLip));
  // Closed, the drawer stands above the client area but for its lip; the
  // window clips the rest.
  const int hidden = height - lip;
  const int top = r.top - static_cast<int>(hidden * (1.0 - drawer_t_) + 0.5);
  ::SetWindowPos(island_, HWND_TOP, r.left, top, r.right - r.left, height,
                 SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0));
}

void PhiCaptionBand::SetDrawerOpen(bool open) {
  ::KillTimer(island_, kDrawerCloseTimer);
  if (drawer_open_ == open) return;
  drawer_open_ = open;
  if (!open) hot_caption_ = 0;
  PaintIsland();  // The grip goes as the drawer comes out, and back.
  if (!AnimationsOn()) {
    drawer_t_ = open ? 1.0 : 0.0;
    PlaceIsland(false);
    return;
  }
  slide_from_ = drawer_t_;
  slide_start_ = ::GetTickCount64();
  ::SetTimer(island_, kDrawerSlideTimer, 10, nullptr);
}

void PhiCaptionBand::StepDrawer() {
  const double elapsed =
      static_cast<double>(::GetTickCount64() - slide_start_);
  const double target = drawer_open_ ? 1.0 : 0.0;
  double k = std::min(1.0, elapsed / kDrawerSlideMs);
  k = 1.0 - (1.0 - k) * (1.0 - k) * (1.0 - k);  // Ease out.
  drawer_t_ = slide_from_ + (target - slide_from_) * k;
  if (k >= 1.0) {
    drawer_t_ = target;
    ::KillTimer(island_, kDrawerSlideTimer);
  }
  PlaceIsland(false);
}

POINT PhiCaptionBand::IslandToShell(HWND island, LPARAM lp) const {
  POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  ::MapWindowPoints(island, shell_hwnd_, &pt, 1);
  return pt;
}

bool PhiCaptionBand::PointerOnIsland() const {
  // The drawer's part inside the client area: what the pointer can be on.
  POINT pt = {};
  RECT r = {};
  RECT client = {};
  if (!island_ || !::GetCursorPos(&pt) || !::GetWindowRect(island_, &r) ||
      !::GetClientRect(shell_hwnd_, &client)) {
    return false;
  }
  ::MapWindowPoints(shell_hwnd_, nullptr, reinterpret_cast<POINT*>(&client), 2);
  RECT shown = {};
  return ::IntersectRect(&shown, &r, &client) && ::PtInRect(&shown, pt);
}

void PhiCaptionBand::ScheduleDrawerClose() {
  if (drawer_open_ && !drawer_pinned_) {
    ::SetTimer(island_, kDrawerCloseTimer, kDrawerCloseDelayMs, nullptr);
  }
}

void PhiCaptionBand::PaintIsland(bool only_if_changed) {
  if (!island_) return;
  const RECT r = DrawerRect();
  const int width = r.right - r.left;
  const int height = r.bottom - r.top;
  if (width <= 0 || height <= 0) return;
  const auto p = shell_->CaptionPalette();
  const COLORREF ground = DrawerGround(p, shell_->CaptionBackdrop());
  const int radius = shell_->CaptionScaled(8);
  const int lip =
      std::min(height, shell_->CaptionScaled(shell_metrics::kPerformanceDrawerLip));
  // Everything the layer is drawn from (PaintButtons included): its size,
  // the buttons' places inside it, the colours, the glyph font, and which
  // button is hot. The drawer's place in the window is PlaceIsland's.
  const PhiCaptionRects rects = shell_->CaptionRects();
  const std::vector<int64_t> key = {
      island_ ? reinterpret_cast<int64_t>(island_) : 0,
      width,
      height,
      radius,
      lip,
      static_cast<int64_t>(ground),
      static_cast<int64_t>(p.label),
      static_cast<int64_t>(p.ink),
      static_cast<int64_t>(p.hover),
      static_cast<int64_t>(p.accent),
      static_cast<int64_t>(rects.mode),
      rects.title_bar.right > rects.title_bar.left,
      rects.caption_min.left - r.left,
      rects.caption_min.right - r.left,
      rects.caption_min.top - r.top,
      rects.caption_min.bottom - r.top,
      rects.caption_max.left - r.left,
      rects.caption_max.right - r.left,
      rects.caption_close.left - r.left,
      rects.caption_close.right - r.left,
      rects.tabs_top - r.top,
      rects.title_bar.top - r.top,
      rects.title_bar.bottom - r.top,
      hot_caption_,
      pressed_caption_,
      active_,
      shell_hwnd_ && ::IsZoomed(shell_hwnd_),
      drawer_open_,
      reinterpret_cast<int64_t>(shell_->CaptionGlyphFont()),
  };
  if (only_if_changed && key == island_key_) {
    return;
  }
  island_key_ = key;
  PhiCommitShapedLayer(island_, width, height, [&](HDC dc) {
    RECT all = {0, 0, width, height};
    HBRUSH brush = ::CreateSolidBrush(ground);
    ::FillRect(dc, &all, brush);
    ::DeleteObject(brush);
    ::SetBkMode(dc, TRANSPARENT);
    ::SetViewportOrgEx(dc, -r.left, -r.top, nullptr);
    PaintButtons(dc);
    ::SetViewportOrgEx(dc, 0, 0, nullptr);
    if (!drawer_open_) {
      // The grip on the lip, in the theme's accent: what the pointer
      // reaches for. Gone while the drawer is out.
      const int grip_w = shell_->CaptionScaled(28);
      const int grip_h = std::max(2, shell_->CaptionScaled(3));
      const int grip_top = height - (lip + grip_h) / 2;
      PhiFillRoundRectAA(dc,
                         RECT{(width - grip_w) / 2, grip_top,
                              (width + grip_w) / 2, grip_top + grip_h},
                         grip_h / 2, p.accent);
    }
  }, [&](double x, double y) {
    // The lower-left corner rounds; the top-right is the window's corner,
    // which Windows rounds (and clips this child to).
    return PhiRoundRectCoverage(x, y, width, height,
                                std::min(radius, lip), 1u << 2);
  });
}

LRESULT CALLBACK PhiCaptionBand::IslandProc(HWND hwnd, UINT msg,
                                            WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<PhiCaptionBand*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    self = static_cast<PhiCaptionBand*>(
        reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return ::DefWindowProcW(hwnd, msg, wp, lp);
  switch (msg) {
    case WM_TIMER:
      if (wp == kDrawerSlideTimer) {
        self->StepDrawer();
      } else if (wp == kDrawerWatchTimer) {
        if (!::IsWindowVisible(hwnd)) break;
        POINT pt = {};
        RECT window = {};
        const bool inactive = ::GetForegroundWindow() != self->shell_hwnd_;
        const bool top_edge = ::GetCursorPos(&pt) &&
            ::GetWindowRect(self->shell_hwnd_, &window) &&
            pt.x >= window.left && pt.x < window.right &&
            pt.y >= window.top &&
            pt.y < window.top + self->shell_->CaptionScaled(8) &&
            ::GetAncestor(::WindowFromPoint(pt), GA_ROOT) == self->shell_hwnd_;
        if (inactive || top_edge) {
          self->SetDrawerOpen(true);
        } else if (!self->PointerOnIsland() && !self->pressed_caption_ &&
                   !self->drawer_pinned_ && self->drawer_open_) {
          self->SetDrawerOpen(false);
        }
      } else if (wp == kDrawerCloseTimer) {
        ::KillTimer(hwnd, kDrawerCloseTimer);
        if (!self->PointerOnIsland() && !self->pressed_caption_ &&
            !self->drawer_pinned_ &&
            ::GetForegroundWindow() == self->shell_hwnd_) {
          self->SetDrawerOpen(false);
        }
      }
      return 0;
    case WM_NCHITTEST:
      return HTCLIENT;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
      ::TrackMouseEvent(&track);
      if (!self->drawer_open_) {
        self->SetDrawerOpen(true);  // The pointer reached the lip.
        return 0;
      }
      ::KillTimer(hwnd, kDrawerCloseTimer);
      const int hit = self->HitTest(self->IslandToShell(hwnd, lp));
      if (self->pressed_caption_) {
        self->SetCaptionHot(hit == self->pressed_caption_ ? hit : 0);
      } else {
        self->SetCaptionHot(
            hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE ? hit
                                                                       : 0);
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      if (!self->pressed_caption_) self->SetCaptionHot(0);
      self->ScheduleDrawerClose();
      return 0;
    case WM_LBUTTONDOWN: {
      if (!self->drawer_open_) {
        self->SetDrawerOpen(true);  // A tap on the lip (no hover on touch).
        return 0;
      }
      const int hit = self->HitTest(self->IslandToShell(hwnd, lp));
      if (hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE) {
        self->SetCaptionHot(hit);
        self->SetCaptionPressed(hit);
        ::SetCapture(hwnd);
      }
      return 0;
    }
    case WM_LBUTTONUP: {
      const int pressed = self->pressed_caption_;
      if (!pressed) return 0;
      const int hit = self->HitTest(self->IslandToShell(hwnd, lp));
      self->SetCaptionPressed(0);
      if (::GetCapture() == hwnd) ::ReleaseCapture();
      self->SetCaptionHot(hit == pressed ? hit : 0);
      // Released over the button it was pressed on: the shell's action.
      if (hit == pressed) FireCaptionButton(self->shell_hwnd_, pressed);
      return 0;
    }
    case WM_CAPTURECHANGED:
      self->SetCaptionPressed(0);
      return 0;
    case WM_ERASEBKGND:
      return 1;
  }
  return ::DefWindowProcW(hwnd, msg, wp, lp);
}

// --- Edge-to-edge Performance's window drag notch (PHI-2240) ---------------
//
// The Mac's WindowDragNotchView (c5d28145, 588f14f2, cec010d2). Performance
// with no page margin puts the hosted page flush with the window's top:
// nothing there drags the window. Resting the pointer on the page's top
// edge (a band kNotchBandDip high, the page's width) for kNotchRevealMs
// slides a small tab down from the window's top at the page's centre; it
// goes back kNotchHideMs after the pointer leaves. Pressing it hands the
// press to the shell as a caption press (Windows' own move loop: Aero Snap,
// the shake, a drag off a maximized window), a double-click maximizes or
// restores. A shaped, layered CHILD of the shell like the drawer, raised
// with it above the page, Peek and Reader. Hidden it is not shown at all, so
// the page keeps every click; the hover is read off the cursor on a clock,
// as the floating sidebar's edge is (the page child gets the pointer's
// moves, not the shell).

namespace {
constexpr UINT_PTR kNotchPollTimer = 3;
constexpr UINT_PTR kNotchSlideTimer = 4;
constexpr UINT kNotchPollMs = 40;
constexpr int kNotchWidthDip = 96;
constexpr int kNotchHeightDip = 18;
constexpr int kNotchShoulderDip = 4;
constexpr int kNotchRadiusDip = 8;
constexpr int kNotchBandDip = 20;
constexpr ULONGLONG kNotchRevealMs = 150;
constexpr ULONGLONG kNotchHideMs = 300;
constexpr double kNotchSlideInMs = 200.0;
constexpr double kNotchSlideOutMs = 140.0;

// The notch's outline at (x, y) in a `w` x `h` window: the tab's body, its
// lower corners rounded by `r`, and the two concave shoulders of `s` that
// run it into the window's top edge.
double NotchCoverage(double x, double y, double w, double h, double r,
                     double s) {
  double cover = PhiRoundRectCoverage(x - s, y, w - 2 * s, h, r,
                                      (1u << 2) | (1u << 3));
  if (y < s) {
    // The shoulders: outside the circle of `s` centred one shoulder out
    // from the body's side, at the shoulder's foot.
    const double xs = x < w / 2 ? x : w - x;
    if (xs < s) {
      const double d = std::hypot(xs, y - s);
      cover = std::max(cover, std::clamp(d - s + 0.5, 0.0, 1.0));
    }
  }
  return cover;
}
}  // namespace

void PhiCaptionBand::SyncNotch() {
  const auto rects = shell_->CaptionRects();
  const int width = shell_->CaptionScaled(kNotchWidthDip + 2 * kNotchShoulderDip);
  const bool use = rects.mode == PhiLayoutMode::kPerformance &&
                   rects.page_margin == 0 && !shell_->CaptionShellFullscreen() &&
                   rects.page.right - rects.page.left > width &&
                   rects.page.bottom > rects.pane.top;
  if (!use) {
    if (notch_in_use_) {
      notch_in_use_ = false;
      ::KillTimer(notch_, kNotchPollTimer);
      SetNotchShown(false, /*animated=*/false);
    }
    return;
  }
  if (!notch_) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = NotchProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PhiDragNotch";
    ::RegisterClassW(&wc);
    notch_ = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE,
        wc.lpszClassName, L"Move window", WS_CHILD,
        0, 0, 0, 0, shell_hwnd_, nullptr, wc.hInstance, this);
    if (!notch_) return;
  }
  const RECT area = {rects.page.left, rects.pane.top, rects.page.right,
                     rects.pane.top + shell_->CaptionScaled(kNotchBandDip)};
  if (!::EqualRect(&area, &notch_area_)) {
    // A resize or a zoom can move the band from under a pointer that
    // never moved: the notch goes at once (the Mac's
    // dismissNotchForWindowChange), and comes back on the next hover.
    notch_area_ = area;
    if (notch_shown_ && !notch_pressing_) SetNotchShown(false, false);
  }
  if (!notch_in_use_) {
    notch_in_use_ = true;
    ::SetTimer(notch_, kNotchPollTimer, kNotchPollMs, nullptr);
  }
  if (notch_t_ > 0.0) {
    PaintNotch();  // The theme may have moved.
    PlaceNotch();  // Above whatever was raised over the page.
  }
}

void PhiCaptionBand::PaintNotch() {
  if (!notch_) return;
  const int s = shell_->CaptionScaled(kNotchShoulderDip);
  const int width = shell_->CaptionScaled(kNotchWidthDip) + 2 * s;
  const int height = shell_->CaptionScaled(kNotchHeightDip);
  const auto p = shell_->CaptionPalette();
  // The Mac's tint: the window's background with a quarter of the theme's
  // colour, at 72 %; the grip in the primary text colour, opaque.
  const COLORREF tint = PhiBlend(p.accent, p.window_bg, 64);
  const int radius = shell_->CaptionScaled(kNotchRadiusDip);
  const RECT grip = {width / 2 - shell_->CaptionScaled(14),
                     shell_->CaptionScaled(7),
                     width / 2 + shell_->CaptionScaled(14),
                     shell_->CaptionScaled(7) + std::max(2, shell_->CaptionScaled(3))};
  PhiCommitShapedLayer(notch_, width, height, [&](HDC dc) {
    RECT all = {0, 0, width, height};
    HBRUSH brush = ::CreateSolidBrush(tint);
    ::FillRect(dc, &all, brush);
    ::DeleteObject(brush);
    PhiFillRoundRectAA(dc, grip, (grip.bottom - grip.top) / 2, p.label);
  }, [&](double x, double y) {
    const double shape = NotchCoverage(x, y, width, height,
                                       std::min(radius, height), s);
    const bool on_grip = x >= grip.left && x < grip.right &&
                         y >= grip.top && y < grip.bottom;
    return shape * (on_grip ? 1.0 : 0.72);
  });
}

void PhiCaptionBand::PlaceNotch() {
  if (!notch_) return;
  if (notch_t_ <= 0.0 && !notch_shown_) {
    ::ShowWindow(notch_, SW_HIDE);
    return;
  }
  const int s = shell_->CaptionScaled(kNotchShoulderDip);
  const int width = shell_->CaptionScaled(kNotchWidthDip) + 2 * s;
  const int height = shell_->CaptionScaled(kNotchHeightDip);
  // Hidden, it stands just above the client area, which clips it; it
  // slides down from there.
  const int top = notch_area_.top -
                  static_cast<int>((height + 1) * (1.0 - notch_t_) + 0.5);
  const int left = (notch_area_.left + notch_area_.right - width) / 2;
  ::SetWindowPos(notch_, HWND_TOP, left, top, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void PhiCaptionBand::SetNotchShown(bool shown, bool animated) {
  notch_hover_since_ = 0;
  notch_leave_since_ = 0;
  if (!notch_) return;
  if (notch_shown_ != shown) {
    notch_shown_ = shown;
    if (shown) PaintNotch();
  }
  if (!animated || !AnimationsOn()) {
    ::KillTimer(notch_, kNotchSlideTimer);
    notch_t_ = shown ? 1.0 : 0.0;
    PlaceNotch();
    return;
  }
  notch_from_ = notch_t_;
  notch_slide_start_ = ::GetTickCount64();
  ::SetTimer(notch_, kNotchSlideTimer, 10, nullptr);
  PlaceNotch();
}

void PhiCaptionBand::StepNotch() {
  const double span = notch_shown_ ? kNotchSlideInMs : kNotchSlideOutMs;
  double k = std::min(
      1.0, static_cast<double>(::GetTickCount64() - notch_slide_start_) / span);
  // Ease out coming down, ease in going up.
  k = notch_shown_ ? 1.0 - (1.0 - k) * (1.0 - k) * (1.0 - k) : k * k * k;
  const double target = notch_shown_ ? 1.0 : 0.0;
  notch_t_ = notch_from_ + (target - notch_from_) * k;
  if (k >= 1.0) {
    notch_t_ = target;
    ::KillTimer(notch_, kNotchSlideTimer);
  }
  PlaceNotch();
}

void PhiCaptionBand::NotchTick() {
  if (!notch_in_use_ || notch_pressing_) return;
  POINT pt = {};
  RECT band = notch_area_;
  bool inside = false;
  if (::IsWindowVisible(shell_hwnd_) && !::IsIconic(shell_hwnd_) &&
      ::GetCursorPos(&pt)) {
    ::MapWindowPoints(shell_hwnd_, nullptr, reinterpret_cast<POINT*>(&band), 2);
    // Only through this window's own page, Peek or notch: not through
    // another window over it, nor on the drawer's lip.
    const HWND under = ::WindowFromPoint(pt);
    inside = ::PtInRect(&band, pt) && under != island_ &&
             ::GetAncestor(under, GA_ROOT) == shell_hwnd_;
  }
  const ULONGLONG now = ::GetTickCount64();
  if (inside) {
    notch_leave_since_ = 0;
    if (notch_shown_) return;
    // Not for a pointer that came in with a button down: a selection or a
    // drag of the page's own.
    if (::GetAsyncKeyState(::GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON
                                                             : VK_LBUTTON) &
        0x8000) {
      notch_hover_since_ = 0;
      return;
    }
    if (!notch_hover_since_) {
      notch_hover_since_ = now;
    } else if (now - notch_hover_since_ >= kNotchRevealMs) {
      SetNotchShown(true, /*animated=*/true);
    }
    return;
  }
  notch_hover_since_ = 0;
  if (!notch_shown_) return;
  if (!notch_leave_since_) {
    notch_leave_since_ = now;
  } else if (now - notch_leave_since_ >= kNotchHideMs) {
    SetNotchShown(false, /*animated=*/true);
  }
}

void PhiCaptionBand::PressNotch(POINT screen_pt) {
  const ULONGLONG now = ::GetTickCount64();
  const bool second =
      notch_last_press_ &&
      now - notch_last_press_ <= ::GetDoubleClickTime() &&
      std::abs(screen_pt.x - notch_last_press_pt_.x) <=
          ::GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
      std::abs(screen_pt.y - notch_last_press_pt_.y) <=
          ::GetSystemMetrics(SM_CYDOUBLECLK) / 2;
  if (second) {
    // A title bar's double-click: maximize, or restore.
    notch_last_press_ = 0;
    FireCaptionButton(shell_hwnd_, HTMAXBUTTON);
    return;
  }
  notch_last_press_ = now;
  notch_last_press_pt_ = screen_pt;
  // The window's own caption press: Windows runs the move loop (and Snap)
  // from here until the release.
  const base::AutoReset<bool> pressing(&notch_pressing_, true);
  ::ReleaseCapture();
  ::SendMessageW(shell_hwnd_, WM_NCLBUTTONDOWN, HTCAPTION,
                 MAKELPARAM(screen_pt.x, screen_pt.y));
}

bool PhiCaptionBand::IsWindowDragHandle(POINT screen_pt) const {
  if (!notch_in_use_ || !notch_) return false;
  if (notch_pressing_) return true;
  RECT r = {};
  return notch_shown_ && ::IsWindowVisible(notch_) &&
         ::GetWindowRect(notch_, &r) && ::PtInRect(&r, screen_pt);
}

bool PhiCaptionBand::NotchCovers(const RECT& client_rect) const {
  if (!notch_in_use_) return false;
  // Under the whole notch: a pane beside the page's centre line (a split
  // side by side) keeps its grip.
  const int cx = (notch_area_.left + notch_area_.right) / 2;
  const int half = shell_->CaptionScaled(kNotchWidthDip) / 2;
  return client_rect.top < notch_area_.bottom &&
         client_rect.bottom > notch_area_.top &&
         client_rect.left <= cx - half && cx + half <= client_rect.right;
}

LRESULT CALLBACK PhiCaptionBand::NotchProc(HWND hwnd, UINT msg, WPARAM wp,
                                           LPARAM lp) {
  auto* self = reinterpret_cast<PhiCaptionBand*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    self = static_cast<PhiCaptionBand*>(
        reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return ::DefWindowProcW(hwnd, msg, wp, lp);
  switch (msg) {
    case WM_TIMER:
      if (wp == kNotchPollTimer) {
        self->NotchTick();
      } else if (wp == kNotchSlideTimer) {
        self->StepNotch();
      }
      return 0;
    case WM_NCHITTEST:
      return HTCLIENT;
    case WM_MOUSEACTIVATE:
      // A title bar's press: it brings a background window forward, and
      // leaves the focus where it is in a window already in front.
      return ::GetForegroundWindow() == self->shell_hwnd_
                 ? MA_NOACTIVATE
                 : ::DefWindowProcW(hwnd, msg, wp, lp);
    case WM_LBUTTONDOWN: {
      POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ::ClientToScreen(hwnd, &pt);
      self->PressNotch(pt);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
  }
  return ::DefWindowProcW(hwnd, msg, wp, lp);
}

// --- Hit-testing -----------------------------------------------------------

int PhiCaptionBand::HitTest(POINT client_pt) {
  const PhiCaptionRects rects = shell_->CaptionRects();
  // The page margin (GitHub #13) is frame: it drags the window, as a
  // border around a Zen or Arc page does. The sidebar column keeps its own
  // clicks (a hidden sidebar's tucked edge sits over the left margin).
  if (rects.page_margin > 0 && !::PtInRect(&rects.title_bar, client_pt) &&
      !::PtInRect(&rects.pane, client_pt) &&
      !::PtInRect(&rects.sidebar, client_pt)) {
    return HTCAPTION;
  }
  if (!::PtInRect(&rects.title_bar, client_pt)) {
    return 0;
  }
  if (::PtInRect(&rects.caption_close, client_pt)) {
    return HTCLOSE;
  }
  if (::PtInRect(&rects.caption_max, client_pt)) {
    return HTMAXBUTTON;
  }
  if (::PtInRect(&rects.caption_min, client_pt)) {
    return HTMINBUTTON;
  }
  if (rects.mode == PhiLayoutMode::kPerformance &&
      client_pt.x >= rects.sidebar.right) {
    // The page reaches the window's top beside the sidebar's caption row;
    // above it (the strip that carries the buttons while the sidebar is
    // hidden, PHI-2238) the band is bare ground and drags the window.
    return client_pt.y < rects.pane.top ? HTCAPTION : HTCLIENT;
  }
  // The band's own controls take their own clicks — without this the band
  // would drag the window out from under the pointer instead.
  if (::PtInRect(&rects.back, client_pt) ||
      ::PtInRect(&rects.forward, client_pt) ||
      ::PtInRect(&rects.reload, client_pt) ||
      ::PtInRect(&rects.search_tabs, client_pt) ||
      ::PtInRect(&rects.update, client_pt) ||
      ::PtInRect(&rects.app_menu, client_pt) ||
      ::PtInRect(&rects.chat, client_pt) ||
      ::PtInRect(&rects.sidebar_toggle, client_pt) ||
      ::PtInRect(&rects.url_field, client_pt) ||
      ::PtInRect(&rects.agent_chip, client_pt) ||
      ::PtInRect(&rects.field_ext_strip, client_pt) ||
      ::PtInRect(&rects.extensions, client_pt)) {
    return HTCLIENT;
  }
  // Comfortable's band IS the tab strip, the vertical layout's row carries
  // the Space pips, and a sidebar cell's §5.8 tile may overhang into the
  // band: everything the shell draws there takes its own clicks; the bare
  // run still drags the window, which is how Chrome's strip behaves. The
  // strip is the shell's, so the shell answers for it.
  if (shell_->CaptionStripTakesPoint(client_pt)) {
    return HTCLIENT;
  }
  return HTCAPTION;  // Everything else in the band drags the window.
}

// --- The custom frame ------------------------------------------------------

bool PhiCaptionBand::OnNcCalcSize(HWND hwnd,
                                  WPARAM wparam,
                                  LPARAM lparam,
                                  LRESULT* result) {
  // Claim the caption for the client area: only the resize borders stay
  // non-client. The top edge keeps NO border — the band goes flush to it
  // (WM_NCHITTEST serves HTTOP from the band's first pixels). BOTH wparam
  // forms must be handled: the FIRST calc at creation comes with wparam
  // FALSE (a bare RECT), and skipping it leaves the OS caption alive — its
  // buttons then sit doubled above the band's.
  *result = 0;
  // Keyed to the shell's own fullscreen, which flips BEFORE its frame is
  // recalculated. The page's flag arrives later with no recalculation, so
  // the client kept (or lost) its resize borders while the content child was
  // laid out against the other size (GitHub issue 11).
  if (shell_->CaptionShellFullscreen()) {
    return true;  // Fullscreen: every pixel is client, no borders.
  }
  RECT* rect = wparam == TRUE
                   ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0]
                   : reinterpret_cast<RECT*>(lparam);
  const UINT dpi = ::GetDpiForWindow(hwnd);
  const int border_x = ::GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                       ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
  const int border_y = ::GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
                       ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
  rect->left += border_x;
  rect->right -= border_x;
  rect->bottom -= border_y;
  if (::IsZoomed(hwnd)) {
    rect->top += border_y;  // Maximized frames overhang the monitor.
    // The client now covers the monitor exactly, which hides an auto-hide
    // taskbar for good: leave a sliver on its edge for the pointer to
    // reach it through, as Chrome and the Terminal do.
    APPBARDATA state = {sizeof(state)};
    MONITORINFO monitor = {sizeof(monitor)};
    if ((::SHAppBarMessage(ABM_GETSTATE, &state) & ABS_AUTOHIDE) &&
        ::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST),
                          &monitor)) {
      constexpr int kAutoHideSliver = 2;  // Pixels, Chrome's figure.
      const RECT& bounds = monitor.rcMonitor;
      if (HasAutoHideAppBar(ABE_TOP, bounds)) {
        rect->top += kAutoHideSliver;
      }
      if (HasAutoHideAppBar(ABE_BOTTOM, bounds)) {
        rect->bottom -= kAutoHideSliver;
      }
      if (HasAutoHideAppBar(ABE_LEFT, bounds)) {
        rect->left += kAutoHideSliver;
      }
      if (HasAutoHideAppBar(ABE_RIGHT, bounds)) {
        rect->right -= kAutoHideSliver;
      }
    }
  }
  return true;
}

namespace {

// The caption buttons that hit-test as client area (OnNcHitTest).
bool IsClientButton(int code) {
  return code == HTMINBUTTON || code == HTCLOSE;
}

}  // namespace

bool PhiCaptionBand::OnNcHitTest(HWND hwnd, LPARAM lparam, LRESULT* result) {
  const LRESULT hit = ::DefWindowProcW(hwnd, WM_NCHITTEST, 0, lparam);
  if (hit != HTCLIENT) {
    *result = hit;  // The real resize borders.
    return true;
  }
  POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
  ::ScreenToClient(hwnd, &pt);
  const UINT dpi = ::GetDpiForWindow(hwnd);
  const int border_y = ::GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
                       ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
  if (!::IsZoomed(hwnd) && pt.y < border_y) {
    *result = HTTOP;  // The band's first pixels still resize.
    return true;
  }
  const int band_hit = HitTest(pt);
  // Minimize and close answer HTCLIENT: for HTMINBUTTON / HTCLOSE the
  // system shows its own tooltip beside ours. Maximize keeps its code, the
  // snap layouts flyout needs it.
  *result = band_hit && !IsClientButton(band_hit) ? band_hit : HTCLIENT;
  return true;
}

namespace {

void FireCaptionButton(HWND hwnd, int pressed) {
  if (pressed == HTMINBUTTON) {
    ::ShowWindow(hwnd, SW_MINIMIZE);
  } else if (pressed == HTMAXBUTTON) {
    ::ShowWindow(hwnd, ::IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
  } else if (pressed == HTCLOSE) {
    ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
  }
}

}  // namespace

bool PhiCaptionBand::OnNcLButtonDown(WPARAM hit) {
  // Swallow presses on our drawn caption buttons; the action fires on
  // release over the same button, like the OS ones.
  if (hit != HTMINBUTTON && hit != HTMAXBUTTON && hit != HTCLOSE) {
    SetCaptionPressed(0);  // Any other press disarms a stale one.
    return false;
  }
  SetCaptionHot(static_cast<int>(hit));
  SetCaptionPressed(static_cast<int>(hit));
  if (shell_hwnd_) {
    ::SetCapture(shell_hwnd_);  // The release comes back as WM_LBUTTONUP.
  }
  return true;
}

bool PhiCaptionBand::OnLButtonDown(POINT client_pt) {
  const int hit = HitTest(client_pt);
  if (!IsClientButton(hit)) {
    return false;
  }
  SetCaptionHot(hit);
  SetCaptionPressed(hit);
  if (shell_hwnd_) {
    ::SetCapture(shell_hwnd_);
  }
  return true;
}

bool PhiCaptionBand::OnNcLButtonUp(HWND hwnd, WPARAM hit) {
  // Without the capture (it could not be taken) the release still arrives
  // non-client when it lands on the band.
  const int pressed = pressed_caption_;
  SetCaptionPressed(0);
  if (pressed && static_cast<int>(hit) == pressed) {
    FireCaptionButton(hwnd, pressed);
    return true;
  }
  return false;
}

bool PhiCaptionBand::OnLButtonUp(POINT client_pt) {
  const int pressed = pressed_caption_;
  if (!pressed) {
    return false;
  }
  SetCaptionPressed(0);
  if (shell_hwnd_ && ::GetCapture() == shell_hwnd_) {
    ::ReleaseCapture();
  }
  // Released over the button it was pressed on: the action. Anywhere else
  // (off the button, off the window) the press is simply over.
  if (shell_hwnd_ && HitTest(client_pt) == pressed) {
    FireCaptionButton(shell_hwnd_, pressed);
  }
  return true;
}

void PhiCaptionBand::OnCaptureLost() {
  SetCaptionPressed(0);
}

void PhiCaptionBand::OnNcMouseMove(WPARAM hit, POINT client_pt) {
  SetCaptionHot(hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE
                    ? static_cast<int>(hit)
                    : 0);
  const RECT band = shell_->CaptionRects().title_bar;
  if (::PtInRect(&band, client_pt)) {
    // A non-client point is drag space: nothing the band's controls washed
    // is under the pointer.
    shell_->CaptionClearShellHover();
  }
}

void PhiCaptionBand::OnNcMouseLeave() {
  // Minimize and close are client area: a move onto one may already have
  // lit it.
  if (!IsClientButton(hot_caption_)) {
    SetCaptionHot(0);
  }
}

void PhiCaptionBand::OnMouseMove(POINT client_pt) {
  // Minimize and close hover here (they are client area). Under a press's
  // capture only the pressed button stays hot, while the pointer is on it.
  const int hit = HitTest(client_pt);
  if (pressed_caption_) {
    SetCaptionHot(hit == pressed_caption_ ? pressed_caption_ : 0);
  } else {
    SetCaptionHot(IsClientButton(hit) ? hit : 0);
  }
}

void PhiCaptionBand::OnMouseLeave() {
  // Maximize is non-client: a move onto it may already have lit it.
  if (hot_caption_ != HTMAXBUTTON) {
    SetCaptionHot(0);
  }
}

// --- Paint -----------------------------------------------------------------

void PhiCaptionBand::Paint(HDC dc, bool with_buttons) {
  const PhiCaptionRects rects = shell_->CaptionRects();
  if (rects.title_bar.right <= rects.title_bar.left) {
    return;
  }
  const PhiPalette palette = shell_->CaptionPalette();
  // The seam between the app's band controls and the window's. It draws in
  // the TERTIARY ink, not the separator: a hairline that short, standing
  // alone in a gap rather than running the window's width, disappears at
  // 7%.
  if (rects.band_divider.right > rects.band_divider.left) {
    HBRUSH divider_brush = ::CreateSolidBrush(palette.label_tertiary);
    ::FillRect(dc, &rects.band_divider, divider_brush);
    ::DeleteObject(divider_brush);
  }
  // Performance's buttons are the drawer's (SyncIsland), above the page.
  if (with_buttons && shell_->CaptionRects().mode != PhiLayoutMode::kPerformance) {
    PaintButtons(dc);
  }
}

void PhiCaptionBand::PaintButtons(HDC dc) {
  const PhiCaptionRects rects = shell_->CaptionRects();
  if (rects.title_bar.right <= rects.title_bar.left) {
    return;
  }
  const PhiPalette palette = shell_->CaptionPalette();
  const COLORREF kLabel = active_ || PhiHighContrastActive()
                              ? palette.label : palette.label_tertiary;
  const bool pressed = pressed_caption_ && pressed_caption_ == hot_caption_;
  // Hot fills first (close turns the Windows red), then the glyphs.
  if (hot_caption_ == HTMINBUTTON || hot_caption_ == HTMAXBUTTON) {
    const RECT& hot_rc =
        hot_caption_ == HTMINBUTTON ? rects.caption_min : rects.caption_max;
    // Performance's drawer stands on its own ground (DrawerGround): the
    // hover wash is the ink over that.
    HBRUSH hover_brush = ::CreateSolidBrush(
        rects.mode == PhiLayoutMode::kPerformance
            ? PhiBlend(palette.ink,
                       DrawerGround(palette, shell_->CaptionBackdrop()),
                       pressed ? 25 : 15)
            : static_cast<COLORREF>(pressed ? palette.pressed : palette.hover));
    ::FillRect(dc, &hot_rc, hover_brush);
    ::DeleteObject(hover_brush);
  } else if (hot_caption_ == HTCLOSE) {
    HBRUSH close_brush = ::CreateSolidBrush(
        pressed ? palette.destructive_hover : palette.destructive);
    ::FillRect(dc, &rects.caption_close, close_brush);
    ::DeleteObject(close_brush);
  }
  HFONT glyph_font = shell_->CaptionGlyphFont();
  HGDIOBJ previous_caption =
      glyph_font ? ::SelectObject(dc, glyph_font) : nullptr;
  const bool zoomed = shell_hwnd_ && ::IsZoomed(shell_hwnd_);
  // Comfortable's band carries the tab strip, and everything on it sits on
  // the STRIP's line rather than the band's — the caption glyphs follow, so
  // the trio reads level with search-tabs next to it. Only the glyphs move:
  // the buttons keep the full band height, which is the Win11 hit target
  // (and the hover wash) whatever the glyph inside is doing.
  const int glyph_drop =
      rects.mode == PhiLayoutMode::kComfortable
          ? (rects.tabs_top + rects.title_bar.bottom) / 2 -
                (rects.title_bar.top + rects.title_bar.bottom) / 2
          : 0;
  const auto glyph_rc = [&](const RECT& rc) {
    return RECT{rc.left, rc.top + glyph_drop, rc.right,
                rc.bottom + glyph_drop};
  };
  DrawGlyph(dc, glyph_rc(rects.caption_min), fluent::kMinimize, kLabel);
  DrawGlyph(dc, glyph_rc(rects.caption_max),
            zoomed ? fluent::kRestore : fluent::kMaximize, kLabel);
  DrawGlyph(dc, glyph_rc(rects.caption_close), fluent::kClose,
            hot_caption_ == HTCLOSE ? RGB(0xFF, 0xFF, 0xFF) : kLabel);
  if (previous_caption) {
    ::SelectObject(dc, previous_caption);
  }
}

}  // namespace phi_client
