// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_peek_panel.h"

#include <string_view>

#include "client/phi_card_flight.h"

#include "client/phi_dwrite.h"
#include "client/phi_icons.h"
#include "client/phi_fluent.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/logging.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "chrome/browser/phinomenon/phi_framework/phi_window_snapshot.h"
#include "client/phi_coordinator.h"
#include "client/phi_i18n.h"
#include "client/phi_reader.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"
#include "client/phi_window_model.h"

namespace phi_client {

namespace {

constexpr wchar_t kPeekClassName[] = L"PhiPeekPanel";
constexpr wchar_t kPeekShadowClassName[] = L"PhiPeekShadow";

// The Mac's PeekPanelController metrics, in DIP.
// §5.7: the sheet is inset 40 horizontally (24 under 900 dip of content)
// and 24 vertically; a 36 dip header holds three 28 dip buttons.
constexpr int kPaneInsetWide = 40;
constexpr int kPaneInsetNarrow = 24;
constexpr int kNarrowContentDip = 900;
constexpr int kPaneVerticalInset = 0;
// The Mac's PeekPanelSize (2fec54f4): the share of the page's width a
// medium or small panel takes, and the narrowest such a panel shrinks to
// before its margins give way.
constexpr double kMediumWidthFraction = 0.8;
constexpr double kSmallWidthFraction = 0.68;
constexpr int kMinReducedPaneDip = 480;
std::string g_panel_size = "large";
constexpr int kHeaderHeight = 36;
constexpr int kHeaderPad = 12;
constexpr int kFaviconSize = 16;
constexpr int kButtonSize = 28;
constexpr int kButtonGap = 4;
constexpr int kButtonRadius = 4;
// The card itself (PeekPanelController): a 12pt rounded sheet under a soft
// drop shadow, so a peek reads as something floating OVER the page rather
// than as part of it.
constexpr int kCardRadius = 12;
// The Mac's card shadow — blur 8, 3pt down, black at 44% (60% on dark, where
// a soft black all but disappears against the page) — and the margin the
// blur needs around the card to fade out inside.
constexpr int kShadowMargin = 24;
constexpr int kShadowBlur = 8;
constexpr int kShadowOffsetY = 3;
constexpr double kShadowAlphaLight = 0.44;
constexpr double kShadowAlphaDark = 0.60;
// The dim over the opener's page while a peek is up (the Mac shows that
// page at half strength).
constexpr double kScrimAlphaLight = 0.50;
constexpr double kScrimAlphaDark = 0.50;
// The Mac's flightStartWidth: the link-sized card the panel grows out of.
constexpr int kFlightStartWidth = 44;

enum HotControl {
  kHotClose = 0,
  kHotExpand,
  kHotSplit,
  kHotReader,
};

// Escapes, not literal glyphs: the private-use characters do not survive
// every editor round-trip (these two were silently written out empty once).
constexpr wchar_t kGlyphClose[] = L"\uE711";   // Cancel
constexpr wchar_t kGlyphExpand[] = L"\uE740";  // Expand

std::wstring Widen(const std::string& utf8) {
  if (utf8.empty()) {
    return std::wstring();
  }
  const int size = ::MultiByteToWideChar(
      CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(size), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                        static_cast<int>(utf8.size()), out.data(), size);
  return out;
}

std::string Narrow(const std::wstring& wide) {
  if (wide.empty()) {
    return std::string();
  }
  const int size = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                         static_cast<int>(wide.size()), nullptr,
                                         0, nullptr, nullptr);
  std::string out(static_cast<size_t>(size), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                        static_cast<int>(wide.size()), out.data(), size,
                        nullptr, nullptr);
  return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// The drop shadow: a LAYERED, click-through sibling beneath the card. Its
// pixels are a signed-distance blur of the card's silhouette, so the
// corners fade like the edges instead of stepping.

class PhiPeekShadow : public PhiPanel {
 public:
  PhiPeekShadow() = default;
  ~PhiPeekShadow() override { Destroy(); }

  bool Open(HWND shell) {
    ClassSpec spec;
    spec.name = kPeekShadowClassName;
    spec.cursor = nullptr;
    Options options;
    options.layered = true;
    // A click in the blur is a click on the page around the card, which
    // dismisses the peek.
    options.click_through = true;
    options.ex_style = WS_EX_NOPARENTNOTIFY;
    const RECT nothing = {0, 0, 0, 0};
    return CreatePanel(spec, shell, nothing, options);
  }

  // The layer covers the opener's whole page card: a dim over the page
  // (the Mac's de-emphasised background, its page at half strength behind a
  // peek) and, round `card`, the card's drop shadow. `card` is in the
  // layer's own pixels; the radii and the blur are device pixels. A call
  // with the inputs of the last one is free.
  void Render(int width,
              int height,
              const RECT& card,
              double radius,
              double blur,
              int offset_y,
              double shadow_alpha,
              double scrim_alpha,
              COLORREF scrim_color,
              double page_radius) {
    if (!alive() || width <= 0 || height <= 0) {
      return;
    }
    const Inputs inputs = {width, height, card.left, card.top, card.right,
                           card.bottom, radius, blur, offset_y, shadow_alpha,
                           scrim_alpha, scrim_color, page_radius};
    if (layer_ && inputs == last_) {
      return;
    }
    auto layer = std::make_unique<PhiLayerSurface>(width, height);
    if (!layer->valid()) {
      return;
    }
    // SAFETY: the layer holds exactly width*height 32-bit pixels.
    const base::span<uint32_t> pixels = UNSAFE_BUFFERS(base::span<uint32_t>(
        static_cast<uint32_t*>(layer->bits()),
        static_cast<size_t>(width) * height));
    const auto composite = [scrim_color](double alpha, double shadow = 0.0) {
      const double a = alpha + (1.0 - alpha) * shadow;
      const double c = alpha * (1.0 - shadow);
      return (static_cast<uint32_t>(a * 255.0 + 0.5) << 24) |
             (static_cast<uint32_t>(GetRValue(scrim_color) * c + 0.5) << 16) |
             (static_cast<uint32_t>(GetGValue(scrim_color) * c + 0.5) << 8) |
             static_cast<uint32_t>(GetBValue(scrim_color) * c + 0.5);
    };
    std::fill(pixels.begin(), pixels.end(), composite(scrim_alpha));
    // The page card's own rounded corners stay clear of the dim.
    const int corner = static_cast<int>(std::ceil(page_radius));
    for (int y = 0; y < std::min(corner, height); ++y) {
      for (int x = 0; x < std::min(corner, width); ++x) {
        const double ox = page_radius - (x + 0.5);
        const double oy = page_radius - (y + 0.5);
        const double cover = std::clamp(
            0.5 - (std::sqrt(ox * ox + oy * oy) - page_radius), 0.0, 1.0);
        const uint32_t value = composite(scrim_alpha * cover);
        pixels[static_cast<size_t>(y) * width + x] = value;
        pixels[static_cast<size_t>(y) * width + (width - 1 - x)] = value;
        pixels[static_cast<size_t>(height - 1 - y) * width + x] = value;
        pixels[static_cast<size_t>(height - 1 - y) * width + (width - 1 - x)] =
            value;
      }
    }
    if (shadow_alpha > 0.0) {
      // The card's silhouette, a little lower: a signed distance to it, so
      // the corners fade like the edges. Only a band round the edge needs
      // it; deeper inside the card covers the layer anyway.
      const double cx = (card.left + card.right) / 2.0;
      const double cy = (card.top + card.bottom) / 2.0 + offset_y;
      const double half_x = (card.right - card.left) / 2.0 - radius;
      const double half_y = (card.bottom - card.top) / 2.0 - radius;
      const int reach = static_cast<int>(std::ceil(blur)) + 2;
      const int inner = static_cast<int>(std::ceil(radius + blur)) + 2;
      const int top = std::max(0, static_cast<int>(card.top) + offset_y - reach);
      const int bottom =
          std::min(height, static_cast<int>(card.bottom) + offset_y + reach);
      const int left = std::max(0, static_cast<int>(card.left) - reach);
      const int right = std::min(width, static_cast<int>(card.right) + reach);
      for (int y = top; y < bottom; ++y) {
        const bool edge_row = y < card.top + offset_y + inner ||
                              y >= card.bottom + offset_y - inner;
        for (int x = left; x < right; ++x) {
          if (!edge_row && x == card.left + inner) {
            x = std::max(x, static_cast<int>(card.right) - inner);
          }
          const double dx = std::abs(x + 0.5 - cx) - half_x;
          const double dy = std::abs(y + 0.5 - cy) - half_y;
          double distance;
          if (dx <= 0.0 && dy <= 0.0) {
            distance = std::max(dx, dy) - radius;
          } else {
            const double ox = std::max(dx, 0.0);
            const double oy = std::max(dy, 0.0);
            distance = std::sqrt(ox * ox + oy * oy) - radius;
          }
          // Centred on the edge: full strength half a blur inside, nothing
          // half a blur outside.
          const double t = std::clamp(0.5 - distance / blur, 0.0, 1.0);
          const double shadow = shadow_alpha * t * t * (3.0 - 2.0 * t);
          pixels[static_cast<size_t>(y) * width + x] =
              composite(scrim_alpha, shadow);
        }
      }
    }
    layer_ = std::move(layer);
    last_ = inputs;
    layer_->Commit(hwnd(), nullptr, opacity_);
  }

  // The whole layer's strength: the dim fades in with the card's flight.
  void SetOpacity(double opacity) {
    const BYTE value =
        static_cast<BYTE>(std::clamp(opacity, 0.0, 1.0) * 255.0 + 0.5);
    if (value == opacity_) {
      return;
    }
    opacity_ = value;
    if (layer_ && alive()) {
      // Only the layer's strength changes: Windows takes a new constant
      // alpha without the pixels, so a frame of the fade does not send the
      // page-sized surface again. The full commit stays as the fallback.
      BLENDFUNCTION blend = {AC_SRC_OVER, 0, opacity_, AC_SRC_ALPHA};
      if (!::UpdateLayeredWindow(hwnd(), nullptr, nullptr, nullptr, nullptr,
                                 nullptr, 0, &blend, ULW_ALPHA)) {
        layer_->Commit(hwnd(), nullptr, opacity_);
      }
    }
  }

 private:
  struct Inputs {
    int width = 0;
    int height = 0;
    LONG left = 0, top = 0, right = 0, bottom = 0;
    double radius = 0;
    double blur = 0;
    int offset_y = 0;
    double shadow_alpha = 0;
    double scrim_alpha = 0;
    COLORREF scrim_color = 0;
    double page_radius = 0;
    bool operator==(const Inputs& other) const {
      return width == other.width && height == other.height &&
             left == other.left && top == other.top && right == other.right &&
             bottom == other.bottom && radius == other.radius &&
             blur == other.blur && offset_y == other.offset_y &&
             shadow_alpha == other.shadow_alpha &&
             scrim_alpha == other.scrim_alpha &&
             scrim_color == other.scrim_color &&
             page_radius == other.page_radius;
    }
  };
  Inputs last_;
  std::unique_ptr<PhiLayerSurface> layer_;
  BYTE opacity_ = 255;
};

// ---------------------------------------------------------------------------
// The control chips: a SHAPED LAYER, not a region union.
//
// Lane 3 §3.6 finding 3: this window hosted no child and cut itself into
// three rounded rects with CreateRoundRectRgn + CombineRgn, so every chip
// corner was a staircase. The silhouette is now per-pixel alpha out of
// phi_dwrite (PhiPanel::LayerShapes), and WM_NCHITTEST answers HTTRANSPARENT
// off the chips — which is what the region said by simply not being there,
// so a click in the air between two chips still reaches the page and
// dismisses the peek.
class PhiPeekControls : public PhiPanel {
 public:
  PhiPeekControls(std::function<PhiPalette()> palette,
                  std::function<void(int)> click,
                  std::function<void()> focus_page)
      : palette_(std::move(palette)), click_(std::move(click)),
        focus_page_(std::move(focus_page)) {}
  ~PhiPeekControls() override { Destroy(); }
  bool Open(HWND parent) {
    ClassSpec spec;
    spec.name = L"PhiPeekControls";
    Options options;
    options.shaped_layer = true;
    options.style = WS_TABSTOP;
    const RECT empty = {};
    return CreatePanel(spec, parent, empty, options);
  }
 protected:
  PhiPalette QueryPalette() const override { return palette_(); }
  void OnSize(int, int) override {
    ClearHits();
    const char* names[] = {"peek.panel.closeButtonTooltip", "peek.panel.expandButtonTooltip",
                           "peek.panel.splitButtonTooltip", "appMenu.readerView"};
    for (int i = 0; i < 4; ++i) {
      const int top = Scaled(6 + i * 38);
      RECT r = {0, top, Scaled(32), top + Scaled(32)};
      AddHit(r, i, PhiStr(names[i]), PhiHitRole::kButton);
    }
  }
  void LayerShapes(int, int, std::vector<PhiLayerShape>* out) const override {
    for (int i = 0; i < 4; ++i) {
      const int top = Scaled(6 + i * 38);
      out->push_back({{0, top, Scaled(32), top + Scaled(32)}, Scaled(8)});
    }
  }
  bool HitTestShape() const override { return true; }
  void Paint(HDC dc, const RECT&) override {
    const PhiPalette p = palette_();
    const wchar_t* glyphs[] = {kGlyphClose, kGlyphExpand, fluent::kDockLeft,
                               fluent::kReadingMode};
    for (int i = 0; i < 4; ++i) {
      const int top = Scaled(6 + i * 38);
      RECT r = {0, top, Scaled(32), top + Scaled(32)};
      PhiFillRoundRectAA(dc, r, Scaled(8), p.accent);
      const auto state = i == pressed_ && i == hot_ ? PhiButtonState::kPressed
                         : i == hot_ ? PhiButtonState::kHover : PhiButtonState::kRest;
      PhiPaintIconButton(dc, r, glyphs[i], state,
                         p, p.on_accent, Scaled(16), Scaled(8));
      if (::GetFocus() == hwnd() && i == focus_) {
        RECT focus = r;
        ::InflateRect(&focus, -Scaled(2), -Scaled(2));
        PhiStrokeRoundRectAA(dc, focus, Scaled(6), p.on_accent,
                             std::max(1, Scaled(2)));
      }
    }
  }
  void OnHover(int hit, int) override { hot_ = hit; Invalidate(); }
  void OnMouseDown(int hit, POINT) override {
    if (hit < 0 || hit >= 4) return;
    focus_ = pressed_ = hit;
    ::SetFocus(hwnd());
    ::SetCapture(hwnd());
    Invalidate();
  }
  void OnClick(int hit, POINT) override {
    const int pressed = pressed_;
    pressed_ = -1;
    if (::GetCapture() == hwnd()) ::ReleaseCapture();
    Invalidate();
    if (pressed >= 0 && hit == pressed) click_(hit);
  }
  bool OnKey(WPARAM key) override {
    if (key == VK_DOWN || key == VK_RIGHT || key == VK_UP || key == VK_LEFT || key == VK_TAB) {
      const bool back = key == VK_UP || key == VK_LEFT ||
                        (key == VK_TAB && (::GetKeyState(VK_SHIFT) & 0x8000));
      if (key == VK_TAB && ((back && focus_ == 0) || (!back && focus_ == 3))) {
        focus_page_();
        return true;
      }
      focus_ = (focus_ + (back ? 3 : 1)) % 4;
      Invalidate();
      return true;
    }
    if (key == VK_RETURN || key == VK_SPACE) {
      click_(focus_);
      return true;
    }
    return PhiPanel::OnKey(key);
  }
  void OnCaptureLost() override { pressed_ = -1; Invalidate(); }
  LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool* handled) override {
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) Invalidate();
    return PhiPanel::OnMessage(msg, wp, lp, handled);
  }
 private:
  std::function<PhiPalette()> palette_;
  std::function<void(int)> click_;
  std::function<void()> focus_page_;
  int hot_ = -1;
  int focus_ = 0;
  int pressed_ = -1;
};

PhiPeekPanel::PhiPeekPanel(int64_t window_id,
                           HWND browser_hwnd,
                           int64_t opener_window_id,
                           int64_t opener_tab_id,
                           PhiShellWindow* opener,
                           phi_framework::PhiFramework* framework,
                           const PhiWindowModel* model,
                           PhiCoordinator* coordinator)
    : window_id_(BrowserId{window_id}),
      browser_hwnd_(browser_hwnd),
      opener_window_id_(BrowserId{opener_window_id}),
      opener_tab_id_(opener_tab_id),
      opener_(opener),
      framework_(framework),
      model_(model),
      coordinator_(coordinator),
      opened_tick_(::GetTickCount64()) {
  HWND shell = opener_ ? opener_->shell_hwnd() : nullptr;
  if (!shell) {
    LOG(ERROR) << "[PhiClient] peek has no opener shell";
    return;
  }

  shadow_ = std::make_unique<PhiPeekShadow>();
  shadow_->Open(shell);

  // A child of the opener's shell, above the hosted browser: it clips into the
  // content card and travels with the window, the same trick the bookmark
  // manager uses for its URL-mounted page.
  ClassSpec spec;
  spec.name = kPeekClassName;
  spec.style = CS_HREDRAW | CS_VREDRAW;
  Options options;
  // WS_CLIPCHILDREN for the hosted browser; WS_CLIPSIBLINGS is PhiPanel's
  // and keeps the card's corner caps visible.
  options.style = WS_CLIPCHILDREN;
  const RECT nothing = {0, 0, 0, 0};
  if (!CreatePanel(spec, shell, nothing, options)) {
    LOG(ERROR) << "[PhiClient] peek CreateWindowEx failed err="
               << ::GetLastError();
    return;
  }
  controls_ = std::make_unique<PhiPeekControls>(
      [this] { return QueryPalette(); }, [this](int id) { ClickControl(id); },
      [this] {
        if (browser_hwnd_ && ::IsWindow(browser_hwnd_)) ::SetFocus(browser_hwnd_);
        if (framework_) framework_->FocusBrowserWindow(window_id_.value);
      });
  controls_->Open(shell);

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

  // The chips are a child of the SHELL, not of the card, and sit right above
  // the card in the shell's card stack (Raise). A child of the card lost to
  // the hosted browser: HWNDMessageHandler::Activate() does SetWindowPos(
  // HWND_TOP) on Chromium's own window — on Show(), and again whenever the
  // page activates itself — which put the browser child above the chips as
  // soon as the peek was up, and no reposition came to lift them again. A
  // sibling of the card is out of that fight: nothing inside the card can
  // reorder above it.
  Reposition();
  RefreshState();
  StartAppearFlight();
}

PhiCardFlight::Look PhiPeekPanel::FlightLook() const {
  const PhiPalette colors = QueryPalette();
  PhiCardFlight::Look look;
  look.radius_px = Scaled(kCardRadius);
  look.fill = colors.flyout;
  look.stroke = colors.stroke_strong;
  look.shadow_margin_px = Scaled(kShadowMargin);
  look.shadow_blur_px = std::max(1, Scaled(kShadowBlur));
  look.shadow_offset_y_px = Scaled(kShadowOffsetY);
  look.shadow_alpha = colors.dark ? kShadowAlphaDark : kShadowAlphaLight;
  return look;
}

void PhiPeekPanel::StartAppearFlight() {
  // The Mac's appear flight: the card grows out of the link the user
  // pressed. The pointer is still on that link when the peek's browser
  // arrives; a peek opened any other way grows from its own centre.
  RECT card = {};
  ::GetWindowRect(hwnd(), &card);
  flight_anchor_ = PhiCardFlight::Anchor();
  POINT cursor = {};
  if (::GetCursorPos(&cursor) && ::PtInRect(&card, cursor)) {
    flight_anchor_.has_origin = true;
    flight_anchor_.origin = cursor;
    flight_anchor_.start_width_px = Scaled(kFlightStartWidth);
  }
  if (shadow_) {
    shadow_->SetOpacity(0.0);
    shadow_->ShowPanel();  // The dim comes up with the flight.
  }
  flight_id_ = PhiCardFlight::FlyIn(
      opener_ ? opener_->shell_hwnd() : nullptr, card, flight_anchor_,
      FlightLook(), [this] { LandAppearFlight(); },
      [this](double progress) {
        if (shadow_) {
          shadow_->SetOpacity(progress);
        }
      });
  UpdateShadow();  // Without the card's shadow while it flies.
  if (!flight_id_) {
    LandAppearFlight();
  }
}

void PhiPeekPanel::LandAppearFlight() {
  flight_id_ = 0;
  if (shadow_) {
    shadow_->SetOpacity(1.0);
  }
  UpdateShadow();  // The card's own shadow, now that it is in place.
  if (!shown_wanted_) {
    return;  // Its opener stopped being the page on screen meanwhile.
  }
  Show();
  if (browser_hwnd_ && ::IsWindow(browser_hwnd_)) {
    ::SetFocus(browser_hwnd_);
    // And Chromium's activation, so the Peek's browser is the focused
    // window extensions see (chrome.tabs.query lastFocusedWindow), as the
    // opener's page is after a click (PHI-2139).
    if (framework_ && ::GetForegroundWindow() ==
                          ::GetAncestor(hwnd(), GA_ROOT)) {
      framework_->FocusBrowserWindow(window_id_.value);
    }
  }
}

void PhiPeekPanel::Show() {
  // Above the shell's hosted browser child, or the page would occlude both.
  // The shadow goes up first so the card never ends up under its own shadow,
  // the chips last so they stay above the card; the card stack keeps that
  // order once all three are in it.
  if (shadow_) {
    shadow_->ShowPanel();
  }
  if (alive()) {
    ShowPanel();
  }
  if (controls_) {
    controls_->CommitLayer();
    controls_->ShowPanel();
  }
}

void PhiPeekPanel::Raise() {
  // A z-order refresh for a peek that is UP. One that is down — its opener
  // is not the active tab — stays down: the caps raise (kMsgRaiseCaps) asks
  // every surface of the slot to come up, and used to bring another tab's
  // peek up over the page the user had switched to.
  if (!IsPanelVisible()) {
    return;
  }
  Show();
}

SidebarSurface PhiPeekPanel::kind() const {
  return SidebarSurface::kPeek;
}
int64_t PhiPeekPanel::window_id() const {
  return window_id_.value;
}
int64_t PhiPeekPanel::origin_window_id() const {
  return opener_window_id_.value;
}
int64_t PhiPeekPanel::origin_tab_id() const {
  return opener_tab_id_;
}
HWND PhiPeekPanel::hwnd() const {
  // PhiSurfacePanel's spelling of the base's HWND; the two names meet here.
  return PhiWindow::hwnd();
}

HWND PhiPeekPanel::controls_hwnd() const {
  return controls_ && controls_->IsPanelVisible() ? controls_->hwnd() : nullptr;
}

bool PhiPeekPanel::ClickDismisses(POINT screen_point) const {
  const HWND shell = opener_ ? opener_->shell_hwnd() : nullptr;
  if (!shell) {
    return true;
  }
  if (opener_->IsWindowDragHandle(screen_point)) {
    // The drag notch sits over the page's top centre, not the card: a
    // press on it moves the window (the Mac's isWindowDragHandle).
    return false;
  }
  POINT pt = screen_point;
  ::ScreenToClient(shell, &pt);
  const RECT content = opener_->ContentRect();
  return ::PtInRect(&content, pt) != FALSE;
}

bool PhiPeekPanel::ContainsWindow(HWND window) const {
  if (PhiSurfacePanel::ContainsWindow(window)) {
    return true;
  }
  if (controls_ && (window == controls_->hwnd() || ::IsChild(controls_->hwnd(), window))) return true;
  // The chips are the shell's child, not the card's (see the constructor),
  // so a click on one is the card's own business too.
  return false;
}

PhiPalette PhiPeekPanel::QueryPalette() const {
  if (coordinator_ && opener_) {
    return coordinator_->PaletteForSlot(opener_->slot().value);
  }
  return PhiResolvePalette(PhiThemeById("pure"), PhiAppearance::kLight);
}

PhiPeekPanel::~PhiPeekPanel() {
  PhiCardFlight::Cancel(flight_id_);
  // Out from under the card before the card goes, hidden first — never a
  // visible page at the desktop's top-left while Chromium closes it.
  PhiReleaseHostedChild(browser_hwnd_);
  // The chips first (they are this window's child), then the shadow, then
  // the card. Each destructor destroys its own HWND and the base clears
  // GWLP_USERDATA at WM_NCDESTROY, so no teardown message can reach a
  // half-destroyed object.
  shadow_.reset();
  controls_.reset();
  Destroy();
}

// static
void PhiPeekPanel::SetPanelSize(const std::string& size) {
  g_panel_size = size;
}

// static
int PhiPeekPanel::PaneInsetX(int width, double scale, const std::string& size) {
  const auto px = [scale](int dip) {
    return static_cast<int>(dip * scale + 0.5);
  };
  const int base = px(width < px(kNarrowContentDip) ? kPaneInsetNarrow
                                                    : kPaneInsetWide);
  const double fraction = size == "medium" ? kMediumWidthFraction
                          : size == "small" ? kSmallWidthFraction
                                            : 0.0;
  if (fraction <= 0.0) {
    return base;
  }
  // The Mac's paneInsetX: proportional margins, but never a panel under
  // 480 dip while the page is wide enough to hold one.
  const int proportional = static_cast<int>(width * (1.0 - fraction) / 2.0);
  const int widest_for_minimum = (width - px(kMinReducedPaneDip)) / 2;
  return std::max(px(kPaneInsetNarrow),
                  std::max(base, std::min(proportional, widest_for_minimum)));
}

void PhiPeekPanel::Reposition() {
  if (!alive() || !opener_) {
    return;
  }
  SyncDpiFromParent();
  const RECT content = opener_->ContentRect();
  const int width = content.right - content.left;
  const int height = content.bottom - content.top;
  if (width <= 0 || height <= 0) {
    return;
  }
  // The sheet sits centred in the page card (§5.7): 40 dip in from the
  // sides (24 in a narrow window), 24 top and bottom; a medium or small
  // size widens the side margins.
  const int inset_x = PaneInsetX(width, Scaled(1000) / 1000.0, g_panel_size);
  const int inset_y = Scaled(kPaneVerticalInset);
  const RECT bounds = {content.left + inset_x, content.top + inset_y,
                       content.left + inset_x + std::max(0, width - inset_x * 2 - Scaled(48)),
                       content.top + inset_y +
                           std::max(0, height - inset_y * 2)};
  SetPanelBounds(bounds);
  if (controls_) {
    controls_->SyncDpiFromParent();
    const RECT rail = {bounds.right + Scaled(8), bounds.top,
                       bounds.right + Scaled(40), bounds.top + Scaled(158)};
    controls_->SetPanelBounds(rail);
  }
  ApplyCardShape();
  PositionContent();
  LayoutHits();
  UpdateShadow();
  Invalidate();
}

void PhiPeekPanel::ApplyCardShape() {
  if (!alive()) {
    return;
  }
  RECT client = {};
  ::GetClientRect(hwnd(), &client);
  if (client.right <= 0 || client.bottom <= 0) {
    return;
  }
  // The page is a child of this window, so this window's region rounds IT
  // too — the shell needs sibling corner caps for the same job only because
  // DirectComposition ignores a region set on the browser child itself. But
  // a region alone cuts on the pixel grid, and caps cannot paint the live
  // opener page around the card: the fringe keeps the region to the pixels
  // the curve covers fully and lays the arc's partial pixels over the page
  // in the frame's stroke, the outermost thing the card draws.
  SetCornerFringe(Scaled(kCardRadius), 0xF, QueryPalette().stroke_strong);
}

void PhiPeekPanel::OnThemeChanged() {
  PhiPanel::OnThemeChanged();
  // The fringe and the shadow keep the colours they were made with: the
  // stroke, and the shadow's strength (stronger on dark).
  ApplyCardShape();
  UpdateShadow();
}

void PhiPeekPanel::UpdateShadow() {
  if (!shadow_ || !shadow_->alive() || !alive()) {
    return;
  }
  if (!opener_) {
    return;
  }
  // The layer lies over the opener's whole page card (both rects are in the
  // shell's client space): the dim everywhere, the shadow round the card.
  RECT card = {};
  ::GetWindowRect(hwnd(), &card);
  ::MapWindowPoints(nullptr, shadow_->parent(),
                    reinterpret_cast<POINT*>(&card), 2);
  const RECT content = opener_->ContentRect();
  const int width = content.right - content.left;
  const int height = content.bottom - content.top;
  if (width <= 0 || height <= 0) {
    return;
  }
  shadow_->SetPanelBounds(content);
  ::OffsetRect(&card, -content.left, -content.top);
  const PhiPalette colors = QueryPalette();
  // The card's own shadow waits for the flight to land: until then the
  // flying card carries one of its own.
  shadow_->Render(width, height, card, Scaled(kCardRadius),
                  std::max(1, Scaled(kShadowBlur)), Scaled(kShadowOffsetY),
                  flight_id_ ? 0.0
                             : (colors.dark ? kShadowAlphaDark
                                            : kShadowAlphaLight),
                  colors.dark ? kScrimAlphaDark : kScrimAlphaLight,
                  colors.window_bg,
                  opener_->ContentCornerRadius());
}

void PhiPeekPanel::SetSurfaceShown(bool shown) {
  if (!alive()) {
    return;
  }
  shown_wanted_ = shown;
  if (flight_id_) {
    if (shown) {
      return;  // The flight shows it when it lands.
    }
    PhiCardFlight::Cancel(flight_id_);
    flight_id_ = 0;
    if (shadow_) {
      shadow_->SetOpacity(1.0);
    }
    UpdateShadow();
  }
  if (shown) {
    Show();  // The shadow, then the card, then the chips, in that order.
  } else {
    // The Peek keeps Chromium's own link-status bubble, a popup owned by the
    // shell that hiding this panel does not hide (PHI-2540 #59).
    if (framework_) {
      framework_->HideStatusBubble(window_id_.value);
    }
    HidePanel();
    if (controls_) controls_->HidePanel();
    if (shadow_) {
      shadow_->HidePanel();
    }
  }
}

void PhiPeekPanel::RefreshState() {
  // The peek's own browser's snapshot: the model's copy, or — for a browser
  // the model has not been pushed yet (this panel is built inside its
  // Browser::Create) — pulled typed from the framework.
  const phi_framework::WindowSnapshot* snapshot =
      model_ ? model_->Get(window_id_) : nullptr;
  phi_framework::WindowSnapshot pulled;
  if (!snapshot && PhiWindowModel::Pull(framework_, window_id_, &pulled)) {
    snapshot = &pulled;
  }
  if (snapshot) {
    url_ = Widen(snapshot->nav.url);
    if (!snapshot->tabs.empty()) {
      tab_id_ = snapshot->tabs.front().id.value;
    }
  }
  // The header's favicon: the page's, copied out of the framework's
  // scratch buffer (which the next call overwrites).
  favicon_.clear();
  favicon_w_ = favicon_h_ = 0;
  if (framework_ && tab_id_ > 0) {
    int width = 0;
    int height = 0;
    const unsigned char* pixels = framework_->TabFaviconBgraById(
        window_id_.value, static_cast<int>(tab_id_), &width, &height);
    if (pixels && width > 0 && height > 0) {
      const size_t bytes =
          static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
      // SAFETY: the framework reports the buffer's own dimensions.
      const auto view =
          UNSAFE_BUFFERS(base::span<const unsigned char>(pixels, bytes));
      favicon_.assign(view.begin(), view.end());
      favicon_w_ = width;
      favicon_h_ = height;
    }
  }
  if (alive()) {
    Invalidate();
  }
}

PhiPeekPanel::Layout PhiPeekPanel::ComputeLayout() const {
  Layout out = {};
  RECT client = {};
  if (alive()) {
    ::GetClientRect(hwnd(), &client);
  }
  const int header = 0;
  const int btn = Scaled(kButtonSize);
  const int gap = Scaled(kButtonGap);
  const int pad = Scaled(kHeaderPad);
  out.header = {0, 0, client.right, header};
  // A 1 px stroke frames the sheet: the page is inset by it on the three
  // sides the header does not cover.
  out.page = {1, header, std::max(1, static_cast<int>(client.right) - 1),
              std::max(header, static_cast<int>(client.bottom) - 1)};
  const int mid = header / 2;
  // Close trailing, then Split, then Open as tab (Windows keeps the close
  // box at the far right).
  int x = client.right - gap;
  out.close = {x - btn, mid - btn / 2, x, mid + btn / 2};
  x = out.close.left - gap;
  out.split = {x - btn, mid - btn / 2, x, mid + btn / 2};
  x = out.split.left - gap;
  out.expand = {x - btn, mid - btn / 2, x, mid + btn / 2};
  const int icon = Scaled(kFaviconSize);
  out.favicon = {pad, mid - icon / 2, pad + icon, mid + icon / 2};
  out.text = {out.favicon.right + Scaled(8), 0, out.expand.left - Scaled(8),
              header};
  return out;
}

void PhiPeekPanel::PositionContent() {
  if (!browser_hwnd_ || !::IsWindow(browser_hwnd_)) {
    return;
  }
  const Layout layout = ComputeLayout();
  ::SetWindowPos(browser_hwnd_, nullptr, layout.page.left, layout.page.top,
                 layout.page.right - layout.page.left,
                 layout.page.bottom - layout.page.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}


void PhiPeekPanel::Paint(HDC dc, const RECT&) {
  // The page covers everything under the header; the ground shows through
  // in the moment before the browser child has drawn, and as the 1 px frame
  // around it. Live, as before: the opener slot's palette ramps between
  // frames.
  RECT client = {};
  ::GetClientRect(hwnd(), &client);
  const PhiPalette palette = QueryPalette();
  HBRUSH ground = ::CreateSolidBrush(palette.card);
  ::FillRect(dc, &client, ground);
  ::DeleteObject(ground);
  const Layout layout = ComputeLayout();
  PhiStrokeRoundRectAA(dc, client, Scaled(kCardRadius), palette.stroke_strong,
                       1);
}

void PhiPeekPanel::OnSize(int, int) {
  PositionContent();
  LayoutHits();
}

void PhiPeekPanel::PaintHeader(HDC dc, const Layout& layout) {
  const PhiPalette palette = QueryPalette();
  HBRUSH ground = ::CreateSolidBrush(palette.flyout);
  ::FillRect(dc, &layout.header, ground);
  ::DeleteObject(ground);
  RECT rule = {layout.header.left, layout.header.bottom - 1,
               layout.header.right, layout.header.bottom};
  HBRUSH sep = ::CreateSolidBrush(palette.separator);
  ::FillRect(dc, &rule, sep);
  ::DeleteObject(sep);
  ::SetBkMode(dc, TRANSPARENT);

  // The favicon (the globe until the page has one).
  if (!favicon_.empty()) {
    // A 16 px icon in a 20 px slot (125 %) keeps its own pixels.
    PhiDrawBgra(dc, PhiFaviconDrawRect(layout.favicon, favicon_w_, favicon_h_),
                favicon_.data(), favicon_w_, favicon_h_);
  } else {
    PhiDrawIconGlyph(dc, layout.favicon, fluent::kGlobe, Scaled(kFaviconSize),
                     palette.label_dim);
  }
  // Host in `label`, path in `dim`, one line, ellipsised.
  const auto* snapshot = model_ ? model_->Get(window_id_) : nullptr;
  const auto source =
      snapshot ? PhiReaderBridge::SourceUrlInWindow(*snapshot) : std::nullopt;
  std::wstring host = source ? Widen(*source) : url_;
  std::wstring path;
  const size_t scheme = host.find(L"://");
  if (scheme != std::wstring::npos) {
    host.erase(0, scheme + 3);
  }
  const size_t slash = host.find(L'/');
  if (slash != std::wstring::npos) {
    path = host.substr(slash);
    host.resize(slash);
  }
  if (path == L"/") {
    path.clear();
  }
  PhiFontDesc text_desc;
  text_desc.size = 12;
  text_desc.face = PhiTextFaceName(/*display=*/false);
  HGDIOBJ old_font = ::SelectObject(dc, fonts().Get(text_desc));
  RECT text = layout.text;
  if (!host.empty()) {
    SIZE host_size = {};
    ::GetTextExtentPoint32W(dc, host.c_str(), static_cast<int>(host.size()),
                            &host_size);
    RECT host_rc = text;
    host_rc.right = std::min<LONG>(text.right, text.left + host_size.cx);
    ::SetTextColor(dc, palette.label);
    PhiDrawTextAA(dc, host.c_str(), -1, &host_rc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    text.left = host_rc.right;
  }
  if (!path.empty() && text.right > text.left) {
    ::SetTextColor(dc, palette.label_dim);
    PhiDrawTextAA(dc, path.c_str(), -1, &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
  }

  // The three 28 dip buttons: the ink wash under the hovered one, Fluent
  // glyphs at 16.
  const auto button = [&](int index, const RECT& rc, const wchar_t* glyph) {
    if (index == hot_) {
      PhiFillRoundRectAA(dc, rc, Scaled(kButtonRadius), palette.hover);
    }
    PhiDrawIconGlyph(dc, rc, glyph, Scaled(16), palette.label);
  };
  button(kHotExpand, layout.expand, kGlyphExpand);
  button(kHotClose, layout.close, kGlyphClose);
  // Split view is DRAWN, not lettered: Segoe MDL2 has no side-by-side mark
  // that renders the same across the Windows versions this ships on.
  {
    if (hot_ == kHotSplit) {
      PhiFillRoundRectAA(dc, layout.split, Scaled(kButtonRadius),
                         palette.hover);
    }
    RECT mark = layout.split;
    ::InflateRect(&mark, -Scaled(8), -Scaled(9));
    HPEN pen = ::CreatePen(PS_SOLID, std::max(1, Scaled(1)), palette.label);
    HGDIOBJ old_pen = ::SelectObject(dc, pen);
    HGDIOBJ old_brush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
    ::Rectangle(dc, mark.left, mark.top, mark.right, mark.bottom);
    const int mid = (mark.left + mark.right) / 2;
    ::MoveToEx(dc, mid, mark.top, nullptr);
    ::LineTo(dc, mid, mark.bottom);
    ::SelectObject(dc, old_brush);
    ::SelectObject(dc, old_pen);
    ::DeleteObject(pen);
  }
  ::SelectObject(dc, old_font);
}

void PhiPeekPanel::LayoutHits() {
  ClearHits();
}

void PhiPeekPanel::OnHover(int hit, int) {
  hot_ = hit >= 0 && hit < static_cast<int>(hits_.size())
             ? hits_[static_cast<size_t>(hit)].key
             : -1;
  if (alive()) {
    Invalidate(ComputeLayout().header);
  }
}

void PhiPeekPanel::OnClick(int hit, POINT) {
  if (hit >= 0 && hit < static_cast<int>(hits_.size())) {
    ClickControl(hits_[static_cast<size_t>(hit)].key);
  }
}

int64_t PhiPeekPanel::surface_tab_id() const {
  return tab_id_;
}


void PhiPeekPanel::NoteEndReason(const char* reason) {
  end_reason_ = reason;
  // The Mac's close flight (prepareToClose): a peek the user closes shrinks
  // back to where it came from. A snapshot does the flying, taken now while
  // the page is still on screen, and the real card goes at once. A peek that
  // becomes a tab or a split has somewhere else to go.
  if (reason && std::string_view(reason) == "closed" && alive() &&
      IsPanelVisible() && !flight_id_) {
    RECT card = {};
    ::GetWindowRect(hwnd(), &card);
    // The page's dim lifts with the flight, which draws it: this panel and
    // its own layers go as soon as the peek's browser does, mid-flight.
    PhiCardFlight::Look look = FlightLook();
    if (opener_) {
      look.scrim = opener_->ContentRect();
      ::MapWindowPoints(opener_->shell_hwnd(), nullptr,
                        reinterpret_cast<POINT*>(&look.scrim), 2);
      look.scrim_alpha =
          QueryPalette().dark ? kScrimAlphaDark : kScrimAlphaLight;
      look.scrim_color = QueryPalette().window_bg;
      look.scrim_radius_px = opener_->ContentCornerRadius();
    }
    PhiCardFlight::FlyOut(opener_ ? opener_->shell_hwnd() : nullptr, card,
                          flight_anchor_, look);
    HidePanel();
    if (controls_) controls_->HidePanel();
    if (shadow_) {
      shadow_->HidePanel();
    }
  }
}

void PhiPeekPanel::Dismiss() {
  if (framework_) {
    framework_->CloseBrowserWindow(window_id_.value);
  }
}

void PhiPeekPanel::ClickControl(int index) {
  // The chip names the end for the metric (the Mac's PeekViewAnalytics
  // reasons); the close that follows is what reports it.
  if (index == kHotReader) {
    if (coordinator_ && tab_id_ > 0) {
      coordinator_->RequestToggleReaderView(static_cast<int>(tab_id_), Narrow(url_), "peek");
    }
    return;
  }
  if (index == kHotClose) {
    NoteEndReason("closed");
    Dismiss();
  } else if (index == kHotExpand) {
    // Expand: the page becomes a real tab in the opener window. The Mac moves
    // the live tab across; here the peek is its own browser, so the URL is
    // re-opened and the preview closed (see phi_peek_window.h).
    // The tab opens where "Open new tabs" puts a new tab (PHI-2305).
    if (framework_ && !url_.empty()) {
      const TabId opened =
          framework_->OpenTab(opener_window_id_, Narrow(url_).c_str());
      if (opener_) {
        opener_->PlaceArrivalAtNewTabPosition(opener_window_id_, opened);
      }
      if (opened.valid()) {
        // OpenTab selects the new tab. Keep it active when Peek closes.
        set_hands_back_strip(false);
      }
    }
    NoteEndReason("opened_as_tab");
    Dismiss();
  } else if (index == kHotSplit) {
    // An opener already in a split stays there: the page pairs with a
    // duplicate of the opener instead, as a new split (the Mac's
    // openPeekAsSplitWithOpener). That close announces its own end.
    if (coordinator_ &&
        coordinator_->surface_coordinator().OpenPeekBesideSplitOpener(
            window_id_)) {
      return;
    }
    // Split: the same page as a fresh tab, put beside the one that opened
    // the peek — which is what the reader is comparing it against. Both by
    // stable id: OpenTab answers with the new tab's, the opener's is known.
    // The Mac's rule: the opener turns plain (a pinned one moves to the top
    // of the list) and the split stands at its place, opener first.
    if (framework_ && !url_.empty()) {
      const TabId fresh =
          framework_->OpenTab(opener_window_id_, Narrow(url_).c_str());
      if (fresh.valid() && opener_tab_id_ > 0) {
        const TabId opener{static_cast<int32_t>(opener_tab_id_)};
        if (opener_) {
          opener_->SplitPeekPageWithOpener(opener_window_id_, opener, fresh);
        } else {
          framework_->CreateSplitViewForTabs(opener_window_id_.value,
                                             opener.value, fresh.value,
                                             "vertical");
        }
      }
    }
    NoteEndReason("opened_as_split");
    Dismiss();
  }
}

}  // namespace phi_client
