// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_reader_panel.h"

#include <algorithm>

#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "chrome/browser/phinomenon/phi_framework/phi_window_snapshot.h"
#include "client/phi_coordinator.h"
#include "client/phi_reader.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"
#include "client/phi_window_model.h"

namespace phi_client {

namespace {

constexpr wchar_t kReaderPanelClassName[] = L"PhiReaderPanel";

}  // namespace

PhiReaderPanel::PhiReaderPanel(int64_t window_id,
                               HWND browser_hwnd,
                               int64_t origin_window_id,
                               int64_t origin_tab_id,
                               PhiShellWindow* origin,
                               phi_framework::PhiFramework* framework,
                               const PhiWindowModel* model,
                               PhiCoordinator* coordinator,
                               bool sidecar)
    : window_id_(BrowserId{window_id}),
      browser_hwnd_(browser_hwnd),
      origin_window_id_(BrowserId{origin_window_id}),
      origin_tab_id_(origin_tab_id),
      origin_(origin),
      framework_(framework),
      model_(model),
      coordinator_(coordinator),
      sidecar_(sidecar) {
  if (sidecar_) {
    // SPIKE: the Sidecar's page never takes the strip (ToggleSidecar puts
    // the origin back in front), so closing it leaves focus where it is:
    // in a split, on whichever pane the user is in (the Mac's chat toggle).
    set_hands_back_strip(false);
  }
  HWND shell = origin_ ? origin_->shell_hwnd() : nullptr;
  if (!shell) {
    LOG(ERROR) << "[PhiClient] reader panel has no origin shell";
    return;
  }

  // A child of the origin's shell, above the hosted browser — the peek
  // panel's trick, so the reader clips into the content card and travels
  // with the window.
  ClassSpec spec;
  spec.name = kReaderPanelClassName;
  spec.style = CS_HREDRAW | CS_VREDRAW;
  Options options;
  options.style = WS_CLIPCHILDREN;
  const RECT nothing = {0, 0, 0, 0};
  if (!CreatePanel(spec, shell, nothing, options)) {
    LOG(ERROR) << "[PhiClient] reader panel CreateWindowEx failed err="
               << ::GetLastError();
    return;
  }

  if (browser_hwnd_ && ::IsWindow(browser_hwnd_)) {
    LONG_PTR style = ::GetWindowLongPtrW(browser_hwnd_, GWL_STYLE);
    style &= ~(WS_POPUP | WS_OVERLAPPEDWINDOW | WS_CAPTION | WS_THICKFRAME |
               WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_MAXIMIZE |
               WS_MINIMIZE);  // A maximized child covers the header.
    style |= WS_CHILD | WS_CLIPSIBLINGS;
    ::SetWindowLongPtrW(browser_hwnd_, GWL_STYLE, style);
    LONG_PTR ex = ::GetWindowLongPtrW(browser_hwnd_, GWL_EXSTYLE);
    ex &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME |
            WS_EX_STATICEDGE | WS_EX_APPWINDOW);
    ::SetWindowLongPtrW(browser_hwnd_, GWL_EXSTYLE, ex);
    ::SetParent(browser_hwnd_, hwnd());
    ::SetWindowPos(browser_hwnd_, nullptr, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                       SWP_FRAMECHANGED);
  }

  Reposition();
  RefreshState();
  // Above the shell's hosted browser child, or the page would occlude it.
  ShowPanel();
  if (origin_) {
    origin_->RaiseCornerCaps();
  }
  if (browser_hwnd_ && ::IsWindow(browser_hwnd_)) {
    ::SetFocus(browser_hwnd_);
  }
}

SidebarSurface PhiReaderPanel::kind() const {
  return sidecar_ ? SidebarSurface::kSidecar : SidebarSurface::kReader;
}
int64_t PhiReaderPanel::window_id() const {
  return window_id_.value;
}
int64_t PhiReaderPanel::origin_window_id() const {
  return origin_window_id_.value;
}
void PhiReaderPanel::RebindOrigin(int64_t origin_tab_id) {
  if (sidecar_) {
    origin_tab_id_ = origin_tab_id;
  }
}

int64_t PhiReaderPanel::origin_tab_id() const {
  return origin_tab_id_;
}
HWND PhiReaderPanel::hwnd() const {
  // PhiSurfacePanel's spelling of the base's HWND; the two names meet here.
  return PhiWindow::hwnd();
}

PhiPalette PhiReaderPanel::QueryPalette() const {
  // The ORIGIN SLOT's palette, not its browser's: the two numbers only
  // coincide until that slot switches Space.
  if (coordinator_ && origin_) {
    return coordinator_->PaletteForSlot(origin_->slot().value);
  }
  return PhiResolvePalette(PhiThemeById("pure"), PhiAppearance::kLight);
}
void PhiReaderPanel::BindSurfaceTab(int64_t surface_tab_id) {
  surface_tab_id_ = surface_tab_id;
}

PhiReaderPanel::~PhiReaderPanel() {
  // Out from under the panel before it goes, hidden first — never a
  // visible page at the desktop's top-left while Chromium closes it.
  PhiReleaseHostedChild(browser_hwnd_);
  // The base clears GWLP_USERDATA at WM_NCDESTROY, so nothing delivered
  // during the teardown can reach a half-destroyed object.
  Destroy();
}

void PhiReaderPanel::Reposition() {
  if (!alive() || !origin_) {
    return;
  }
  SyncDpiFromParent();
  if (sidecar_) {
    // SPIKE: the strip right of the (narrowed) page. Empty while the shell
    // has no pane open — the panel is hidden then anyway.
    const RECT strip = origin_->SidecarPaneRect();
    if (::IsRectEmpty(&strip)) {
      return;
    }
    in_pane_ = false;
    // Balanced and comfortable (PHI-2307): the card's right column under
    // the address row, on the card's opaque ground, a hairline from the
    // page. Performance: the Mac's chat bar, no card and no edge — the
    // chat stands on the window's ground: the Sidecar's page is clear, its
    // view paints no white (the fork, IS_PHI_ABI_CLIENT), and its
    // browser's ground is the shell's own, translucent over the backdrop.
    on_card_ = origin_->SidecarOnCard();
    SetPanelBounds(strip);
    PositionContent();
    ClearCornerFringe();
    PushSidecarGround();
    Invalidate();
    return;
  }
  // The page below the address row, never the row itself: since the
  // Windows-native layout (docs/windows-native-ui.md §4) the row carries the
  // caption buttons and the tool cluster, which stay in reach while reading
  // — the reader is a surface over the page, not over the window's chrome.
  // A pane of the split on screen: the reader covers that pane only, so the
  // other pane — and its own reader — stay in view beside it. Chromium lays
  // the panes out; before it has, the rect is empty and the framework's
  // OnContentBoundsChanged re-fits this panel once it has.
  RECT pane = {};
  if (origin_->SplitPaneRectForTab(static_cast<int>(origin_tab_id_), &pane)) {
    if (::IsRectEmpty(&pane)) {
      return;
    }
    // Inside the pane's edge, like a pane's new-tab page: the framework
    // strokes the focused pane's 2 dip accent ring within the pane's own
    // bounds, and the ring is what shows which pane is focused.
    ::InflateRect(&pane, -Scaled(2), -Scaled(2));
    in_pane_ = true;
    SetPanelBounds(pane);
    PositionContent();
    ApplyCardShape();
    Invalidate();
    return;
  }
  const RECT content = origin_->ContentRect();
  const int width = content.right - content.left;
  const int height = content.bottom - content.top;
  if (width <= 0 || height <= 0) {
    return;
  }
  in_pane_ = false;
  SetPanelBounds(content);
  PositionContent();
  ApplyCardShape();
  Invalidate();
  // The caps were placed for the card this panel now covers; re-assert them
  // over it so the reading surface wears the same rounded corners.
  if (origin_) {
    origin_->RaiseCornerCaps();
  }
}

void PhiReaderPanel::ApplyCardShape() {
  if (!alive() || sidecar_) {
    return;
  }
  if (in_pane_) {
    // Square, but where the pane meets the content card's rounded corner:
    // the card's radius less the ring there, concentric with it. The fringe
    // carries the arc's partial pixels, over the framework's pane chrome no
    // cap could match.
    RECT pane = {};
    const unsigned corners =
        origin_ && origin_->SplitPaneRectForTab(
                       static_cast<int>(origin_tab_id_), &pane)
            ? origin_->SplitPaneCardCorners(pane)
            : 0;
    SetCornerFringe(
        origin_ ? origin_->ContentCornerRadius() - Scaled(2) : 0, corners,
        QueryPalette().card);
    return;
  }
  // Square: the panel covers the content card exactly, and the shell's
  // antialiased corner caps round the card from ABOVE it — the reader comes
  // up before them on every caps raise (kMsgRaiseCaps), and Reposition and
  // the show paths ask for one. The region this used to cut stair-stepped
  // the same curve under the caps, and was all that showed whenever they
  // were not on top.
  if (origin_ && origin_->PageMarginActive()) {
    // A free-standing card (page margin, GitHub #13): the lower corners
    // stand on the backdrop, which no opaque cap can show, so the fringe
    // carries the arcs as Chromium's clip does for a page.
    SetCornerFringe(origin_->ContentCornerRadius(),
                    origin_->SplitPaneCardCorners(origin_->ContentRect()),
                    QueryPalette().card);
    return;
  }
  ClearCornerFringe();
}

void PhiReaderPanel::OnThemeChanged() {
  PhiPanel::OnThemeChanged();
  if (sidecar_) {
    Reposition();  // The fringe keeps the colour it was made with.
    return;
  }
  ApplyCardShape();  // The pane fringe keeps the colour it was made with.
}

void PhiReaderPanel::Raise() {
  if (!IsPanelVisible()) {
    return;
  }
  RaisePanel();
}

void PhiReaderPanel::SetSurfaceShown(bool shown) {
  if (!alive()) {
    return;
  }
  if (shown) {
    ShowPanel();
    if (origin_ && !in_pane_ && !sidecar_) {
      origin_->RaiseCornerCaps();
    }
  } else {
    HidePanel();
  }
}

void PhiReaderPanel::RefreshState() {
  if (!framework_ || expanded_) {
    return;
  }
  // Read the STRIP, not the nav state: a panel whose surface tab is being
  // removed (reader.close, or the reading page's own X) has an empty strip
  // and reports a placeholder page, which is not a navigation and must not
  // be mistaken for one — the browser is about to close on its own. The
  // strip is the model's snapshot of this browser, pulled typed when the
  // model has not been pushed it yet (the panel is built inside its
  // Browser::Create).
  const phi_framework::WindowSnapshot* snapshot =
      model_ ? model_->Get(window_id_) : nullptr;
  phi_framework::WindowSnapshot pulled;
  if (!snapshot && PhiWindowModel::Pull(framework_, window_id_, &pulled)) {
    snapshot = &pulled;
  }
  if (!snapshot || snapshot->tabs.size() != 1) {
    return;
  }
  if (sidecar_) {
    // SPIKE: the Sidecar's page is the extension's sidebar; nothing in it is
    // a link out of a reading surface. Never expand it into a tab.
    return;
  }
  const phi_framework::TabSnapshot& row = snapshot->tabs.front();
  const bool is_surface = row.surface == phi_framework::TabSurface::kReader;
  if (!surface_tab_id_) {
    // The framework panelled the surface itself (the insertion divert), so
    // nobody bound it here: adopt the reader page standing for our origin.
    if (is_surface && row.origin.value == origin_tab_id_) {
      surface_tab_id_ = row.id.value;
    }
    return;
  }
  if (row.id.value != surface_tab_id_) {
    // Not the tab that was moved in: the surface has gone and this browser
    // is on its way out with a placeholder page. Nothing to hand back.
    return;
  }
  if (row.url.empty()) {
    return;
  }
  url_ = base::UTF8ToWide(row.url);
  if (is_surface || row.url == "about:blank") {
    return;
  }
  // A link clicked inside the reader. The reading surface is not a place to
  // browse from, so the destination becomes a normal tab in the origin
  // window and the panel goes away. Guarded so the teardown runs once.
  expanded_ = true;
  LOG(INFO) << "[PhiClient] reader panel " << window_id_.value
            << " navigated away — expanding into a tab";
  if (coordinator_) {
    coordinator_->ExpandReaderPanelIntoTab(window_id_.value, row.url);
  }
}

void PhiReaderPanel::PositionContent() {
  if (!browser_hwnd_ || !::IsWindow(browser_hwnd_)) {
    return;
  }
  // The reading page fills the panel: no header (Jixiang, 2026-09-20) —
  // the address row above it stays live, and the reader closes from its
  // own HUD, the omnibox button, Ctrl+Alt+R or the row's indicator tile.
  RECT client = {};
  ::GetClientRect(hwnd(), &client);
  // On the card the Sidecar leaves its leading edge to the grab strip that
  // resizes it, which carries the hairline to the page (Paint).
  const int left = SidecarGrip();
  ::SetWindowPos(browser_hwnd_, nullptr, left, 0,
                 std::max(0, static_cast<int>(client.right) - left),
                 client.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
}

int PhiReaderPanel::SidecarHairline() const {
  return 1;  // One device pixel, as the address row's separator.
}

int PhiReaderPanel::SidecarGrip() const {
  // Performance's grab band is the shell's gap beside the pane: the pane's
  // own pixels there would show its ground (transparent black, which only
  // the shell's backdrop pass turns clear) as a black line.
  if (!sidecar_ || !on_card_) {
    return 0;
  }
  return std::max(SidecarHairline(), Scaled(kSidecarPaneGripDip));
}

bool PhiReaderPanel::OnSidecarGrip(POINT client_pt) const {
  if (!origin_) {
    return false;
  }
  RECT client = {};
  ::GetClientRect(hwnd(), &client);
  return client_pt.x >= 0 && client_pt.x < SidecarGrip() &&
         client_pt.y >= 0 && client_pt.y < client.bottom;
}

LRESULT PhiReaderPanel::OnMessage(UINT message,
                                  WPARAM wparam,
                                  LPARAM lparam,
                                  bool* handled) {
  // The pane's leading strip resizes it, as the Mac's split divider does
  // the chat. The press hands the drag to the shell, which takes the
  // capture and composes the whole drag in its own frames.
  if (message == WM_SETCURSOR && LOWORD(lparam) == HTCLIENT) {
    POINT pt = {};
    ::GetCursorPos(&pt);
    ::ScreenToClient(hwnd(), &pt);
    if (OnSidecarGrip(pt)) {
      ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEWE));
      *handled = true;
      return TRUE;
    }
  }
  if (message == WM_LBUTTONDOWN) {
    POINT pt = {static_cast<short>(LOWORD(lparam)),
                static_cast<short>(HIWORD(lparam))};
    if (OnSidecarGrip(pt)) {
      ::MapWindowPoints(hwnd(), origin_->shell_hwnd(), &pt, 1);
      origin_->BeginSidecarPaneResize(pt.x);
      *handled = true;
      return 0;
    }
  }
  return PhiPanel::OnMessage(message, wparam, lparam, handled);
}

int64_t PhiReaderPanel::surface_tab_id() const {
  return surface_tab_id_;
}

void PhiReaderPanel::PushSidecarGround() {
  if (!framework_ || !origin_) {
    return;
  }
  phi_framework::SplitViewStyle style;
  style.background_argb = origin_->SidecarGroundArgb();
  if (ground_pushed_ && style.background_argb == pushed_ground_argb_) {
    return;
  }
  ground_pushed_ = true;
  pushed_ground_argb_ = style.background_argb;
  framework_->SetSplitViewStyle(window_id_.value, style);
}

void PhiReaderPanel::Paint(HDC dc, const RECT&) {
  RECT client = {};
  ::GetClientRect(hwnd(), &client);
  if (sidecar_ && origin_ && on_card_) {
    // The card's ground under the browser (its own ground is the same,
    // PushSidecarGround), and the hairline the browser leaves at the
    // leading edge, in the address row separator's colour.
    const PhiPalette palette = origin_->CurrentPalette();
    HBRUSH ground = ::CreateSolidBrush(palette.window_bg);
    ::FillRect(dc, &client, ground);
    ::DeleteObject(ground);
    RECT hairline = {0, 0, SidecarHairline(), client.bottom};
    HBRUSH line = ::CreateSolidBrush(palette.separator);
    ::FillRect(dc, &hairline, line);
    ::DeleteObject(line);
    return;
  }
  if (sidecar_ && origin_) {
    // Under the hosted browser, where its ground is translucent: nothing
    // of ours over the window's backdrop (GDI's transparent black), or,
    // without one, the shell's opaque ground.
    if (origin_->sidebar_backdrop_enabled()) {
      ::FillRect(dc, &client,
                 static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
    } else {
      HBRUSH ground = ::CreateSolidBrush(
          PhiPaletteGroundAt(origin_->CurrentPalette(), 0.5));
      ::FillRect(dc, &client, ground);
      ::DeleteObject(ground);
    }
    return;
  }
  const PhiPalette palette = QueryPalette();
  HBRUSH ground = ::CreateSolidBrush(palette.ground_top);
  ::FillRect(dc, &client, ground);
  ::DeleteObject(ground);
}

void PhiReaderPanel::OnSize(int, int) {
  PositionContent();
}

}  // namespace phi_client
