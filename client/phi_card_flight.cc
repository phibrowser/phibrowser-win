// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_card_flight.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "client/phi_animator.h"
#include "client/phi_frame_clock.h"
#include "client/phi_panel.h"

namespace phi_client {

namespace {

constexpr wchar_t kFlightClass[] = L"PhiCardFlight";
// Halved copies of the card stop at this width: below it a frame is a
// button-sized speck and the nearest copy is near enough.
constexpr int kSmallestLevelPx = 48;

struct Flight {
  int id = 0;
  HWND hwnd = nullptr;
  bool in = true;
  RECT small = {};   // The link-sized end of the flight.
  RECT full = {};    // The card's own place.
  PhiCardFlight::Look look;
  std::function<void()> landed;
  std::function<void(double)> progress;
  double start_ms = 0;  // PhiFrameClock::NowMs() at the first frame.
  bool done = false;      // Landed; the window lingers one more frame.
  // A detached pop-in: its last frame stays up after landing until the
  // caller's thread has revealed the real window (Finish), however long
  // that thread takes to get round to it.
  bool hold = false;
  bool parked = false;    // Held at its last frame.
  // FlyOut / FlyInSnapshot: what the card looked like, at `full`'s size.
  // Only read while the card below is drawn.
  HDC snapshot_dc = nullptr;
  HBITMAP snapshot = nullptr;
  HGDIOBJ snapshot_previous = nullptr;
  // The card as every frame shows it, drawn ONCE at its full size with its
  // corners and shadow round it, then halved again and again (PHI-2269).
  // Redrawing it for every frame cost 15-25 ms at 300 % on an i5-8260U (a
  // HALFTONE stretch of the whole picture, then a per-pixel pass for the
  // corners and the shadow), so frames came 20-40 ms apart; now a frame is
  // one plain stretch from the nearest copy at least as large as it.
  // levels[0] is full size; a dimmed flight (FlyOut with a scrim) has none
  // and is drawn whole each frame, as before.
  std::vector<std::unique_ptr<PhiLayerSurface>> levels;
  // levels[0]'s size, reused for every frame.
  std::unique_ptr<PhiLayerSurface> frame;
  int margin = 0;  // The shadow's room round the card in levels[0].
};

// Each thread flies its own flights: the caller's, or the flight thread's
// (the Detached calls below).
std::vector<std::unique_ptr<Flight>>& Flights() {
  static thread_local std::vector<std::unique_ptr<Flight>>* flights =
      new std::vector<std::unique_ptr<Flight>>();
  return *flights;
}

// The frame clock subscription while any flight on this thread is live.
thread_local int g_clock = 0;
// Ids are unique across threads.
volatile LONG g_next_id = 0;

int NextId() {
  return static_cast<int>(::InterlockedIncrement(&g_next_id));
}

void OnFrame(double now_ms);

void ReleaseSnapshot(Flight& flight) {
  if (flight.snapshot_dc) {
    if (flight.snapshot_previous) {
      ::SelectObject(flight.snapshot_dc, flight.snapshot_previous);
    }
    ::DeleteDC(flight.snapshot_dc);
    flight.snapshot_dc = nullptr;
  }
  if (flight.snapshot) {
    ::DeleteObject(flight.snapshot);
    flight.snapshot = nullptr;
  }
}

void Release(Flight& flight) {
  ReleaseSnapshot(flight);
  flight.levels.clear();
  flight.frame.reset();
  if (flight.hwnd && ::IsWindow(flight.hwnd)) {
    ::DestroyWindow(flight.hwnd);
  }
  flight.hwnd = nullptr;
}

RECT Lerp(const RECT& a, const RECT& b, double t) {
  const auto mix = [t](LONG from, LONG to) {
    return static_cast<LONG>(std::lround(from + (to - from) * t));
  };
  return {mix(a.left, b.left), mix(a.top, b.top), mix(a.right, b.right),
          mix(a.bottom, b.bottom)};
}

// The small end: link-sized at the press, kept inside the card, with the
// card's own proportions; or the card at 97 % about its centre.
RECT SmallRect(const RECT& full, const PhiCardFlight::Anchor& anchor) {
  const double width = full.right - full.left;
  const double height = full.bottom - full.top;
  double start_w = width * 0.97;
  double cx = (full.left + full.right) / 2.0;
  double cy = (full.top + full.bottom) / 2.0;
  if (anchor.has_origin && anchor.start_width_px > 0 &&
      anchor.start_width_px < width) {
    start_w = anchor.start_width_px;
    const double start_h = height * start_w / width;
    cx = std::clamp(static_cast<double>(anchor.origin.x),
                    full.left + start_w / 2.0, full.right - start_w / 2.0);
    cy = std::clamp(static_cast<double>(anchor.origin.y),
                    full.top + start_h / 2.0, full.bottom - start_h / 2.0);
  }
  const double start_h = height * start_w / width;
  return {static_cast<LONG>(std::lround(cx - start_w / 2.0)),
          static_cast<LONG>(std::lround(cy - start_h / 2.0)),
          static_cast<LONG>(std::lround(cx + start_w / 2.0)),
          static_cast<LONG>(std::lround(cy + start_h / 2.0))};
}

bool Dimmed(const Flight& flight) {
  const PhiCardFlight::Look& look = flight.look;
  return !flight.in && look.scrim_alpha > 0.0 &&
         look.scrim.right > look.scrim.left &&
         look.scrim.bottom > look.scrim.top;
}

int MarginOf(const PhiCardFlight::Look& look) {
  return look.shadow_alpha > 0.0 ? look.shadow_margin_px : 0;
}

// Paints the card at `card` (screen) with its shadow into `layer`, which
// covers `surface` (screen): the card and its shadow's room, or the whole
// dimmed area.
void Paint(Flight& flight,
           PhiLayerSurface& layer,
           const RECT& surface,
           const RECT& card) {
  const PhiCardFlight::Look& look = flight.look;
  const int margin = MarginOf(look);
  const int card_w = std::max(1L, card.right - card.left);
  const int card_h = std::max(1L, card.bottom - card.top);
  const bool dimmed = Dimmed(flight);
  const int width = surface.right - surface.left;
  const int height = surface.bottom - surface.top;
  const int ox = card.left - surface.left;  // The card inside the surface.
  const int oy = card.top - surface.top;
  // The corner radius shrinks with the card, so a link-sized card is not a
  // lozenge.
  const double scale =
      static_cast<double>(card_w) /
      std::max(1L, flight.full.right - flight.full.left);
  const double radius =
      std::min({look.radius_px * std::max(scale, 0.35), card_w / 2.0,
                card_h / 2.0});
  const double blur = std::max(1.0, look.shadow_blur_px * std::max(scale, 0.35));
  if (flight.snapshot_dc) {
    // A small card (a menu, a popover) is worth the smoother filter; a
    // page-sized one would cost a frame.
    const bool same = card_w == flight.full.right - flight.full.left &&
                      card_h == flight.full.bottom - flight.full.top;
    const bool small =
        !same && static_cast<int64_t>(card_w) * card_h < 1200 * 1000;
    ::SetStretchBltMode(layer.dc(), small ? HALFTONE : COLORONCOLOR);
    if (small) {
      ::SetBrushOrgEx(layer.dc(), 0, 0, nullptr);
    }
    ::StretchBlt(layer.dc(), ox, oy, card_w, card_h, flight.snapshot_dc, 0, 0,
                 flight.full.right - flight.full.left,
                 flight.full.bottom - flight.full.top, SRCCOPY);
    ::GdiFlush();
  }
  // SAFETY: the layer holds exactly width*height 32-bit pixels.
  const base::span<uint32_t> pixels = UNSAFE_BUFFERS(base::span<uint32_t>(
      static_cast<uint32_t*>(layer.bits()),
      static_cast<size_t>(width) * height));
  const bool snapshot = flight.snapshot_dc != nullptr;
  const double scrim = dimmed ? look.scrim_alpha : 0.0;
  const auto scrim_pixel = [&](double alpha) {
    return (static_cast<uint32_t>(alpha * 255.0 + 0.5) << 24) |
           (static_cast<uint32_t>(GetRValue(look.scrim_color) * alpha + 0.5) << 16) |
           (static_cast<uint32_t>(GetGValue(look.scrim_color) * alpha + 0.5) << 8) |
           static_cast<uint32_t>(GetBValue(look.scrim_color) * alpha + 0.5);
  };
  const uint32_t ground = scrim_pixel(scrim);
  const uint32_t fill = 0xFF000000u | (GetRValue(look.fill) << 16) |
                        (GetGValue(look.fill) << 8) | GetBValue(look.fill);
  // Where the card and its shadow can reach; everything else is ground.
  const int reach = margin;
  const int x0 = std::clamp(ox - reach, 0, width);
  const int x1 = std::clamp(ox + card_w + reach, 0, width);
  const int y0 = std::clamp(oy - reach, 0, height);
  const int y1 = std::clamp(oy + card_h + reach, 0, height);
  for (int y = 0; y < height; ++y) {
    uint32_t* row = &pixels[static_cast<size_t>(y) * width];
    if (y < y0 || y >= y1) {
      std::fill(row, UNSAFE_BUFFERS(row + width), ground);
      continue;
    }
    std::fill(row, UNSAFE_BUFFERS(row + x0), ground);
    std::fill(UNSAFE_BUFFERS(row + x1), UNSAFE_BUFFERS(row + width), ground);
  }
  const double cx = ox + card_w / 2.0;
  const double cy = oy + card_h / 2.0;
  const double half_x = card_w / 2.0 - radius;
  const double half_y = card_h / 2.0 - radius;
  const int inner = static_cast<int>(std::ceil(radius)) + 2;
  for (int y = y0; y < y1; ++y) {
    const bool edge_row = y < oy + inner || y >= oy + card_h - inner;
    for (int x = x0; x < x1; ++x) {
      if (!edge_row && x == ox + inner) {
        // The solid middle: the card's own pixels, opaque.
        const int end = std::clamp(ox + card_w - inner, x, x1);
        for (; x < end; ++x) {
          uint32_t& pixel = pixels[static_cast<size_t>(y) * width + x];
          pixel = snapshot ? (pixel | 0xFF000000u) : fill;
        }
        if (x >= x1) {
          break;
        }
      }
      const double dx = std::abs(x + 0.5 - cx) - half_x;
      const double dy = std::abs(y + 0.5 - cy) - half_y;
      const auto distance_at = [&](double ddy) {
        if (dx <= 0.0 && ddy <= 0.0) {
          return std::max(dx, ddy) - radius;
        }
        const double px = std::max(dx, 0.0);
        const double py = std::max(ddy, 0.0);
        return std::sqrt(px * px + py * py) - radius;
      };
      const double distance = distance_at(dy);
      const double cover = std::clamp(0.5 - distance, 0.0, 1.0);
      double shadow = 0.0;
      if (look.shadow_alpha > 0.0 && cover < 1.0) {
        // The shadow is the same silhouette, a little lower.
        const double sdy =
            std::abs(y + 0.5 - cy - look.shadow_offset_y_px * scale) - half_y;
        const double t = std::clamp(0.5 - distance_at(sdy) / blur, 0.0, 1.0);
        shadow = look.shadow_alpha * t * t * (3.0 - 2.0 * t);
      }
      uint32_t& pixel = pixels[static_cast<size_t>(y) * width + x];
      uint32_t source = snapshot ? pixel : fill;
      if (!snapshot && distance > -1.5) {
        // The hairline stroke: the card's outermost pixel.
        const double rim = std::clamp(distance + 1.5, 0.0, 1.0);
        const auto mix = [rim](int from, int to) {
          return static_cast<uint32_t>(from + (to - from) * rim + 0.5);
        };
        source = 0xFF000000u |
                 (mix(GetRValue(look.fill), GetRValue(look.stroke)) << 16) |
                 (mix(GetGValue(look.fill), GetGValue(look.stroke)) << 8) |
                 mix(GetBValue(look.fill), GetBValue(look.stroke));
      }
      // The card over its black shadow and the coloured, premultiplied dim.
      const double under = shadow + (1.0 - shadow) * scrim;
      const double alpha = cover + (1.0 - cover) * under;
      const auto channel = [&](int shift) {
        const double dim = ((ground >> shift) & 0xFF) * (1.0 - shadow);
        return static_cast<uint32_t>(((source >> shift) & 0xFF) * cover +
                                     dim * (1.0 - cover) + 0.5);
      };
      pixel = (static_cast<uint32_t>(alpha * 255.0 + 0.5) << 24) |
              (channel(16) << 16) | (channel(8) << 8) | channel(0);
    }
  }
  if (dimmed && look.scrim_radius_px > 0) {
    // The dimmed area's own rounded corners stay clear.
    const double r = look.scrim_radius_px;
    const int corner = std::min({look.scrim_radius_px, width / 2, height / 2});
    for (int y = 0; y < corner; ++y) {
      for (int x = 0; x < corner; ++x) {
        const double px = r - (x + 0.5);
        const double py = r - (y + 0.5);
        const double keep =
            std::clamp(0.5 - (std::sqrt(px * px + py * py) - r), 0.0, 1.0);
        const uint32_t value = scrim_pixel(scrim * keep);
        pixels[static_cast<size_t>(y) * width + x] = value;
        pixels[static_cast<size_t>(y) * width + (width - 1 - x)] = value;
        pixels[static_cast<size_t>(height - 1 - y) * width + x] = value;
        pixels[static_cast<size_t>(height - 1 - y) * width + (width - 1 - x)] =
            value;
      }
    }
  }
}

BYTE OpacityByte(double opacity) {
  return static_cast<BYTE>(std::clamp(opacity, 0.0, 1.0) * 255.0 + 0.5);
}

void ShowFlight(Flight& flight) {
  if (!::IsWindowVisible(flight.hwnd)) {
    ::ShowWindow(flight.hwnd, SW_SHOWNOACTIVATE);
  }
}

// A box-filtered half of `from` (premultiplied, so a plain average is right).
std::unique_ptr<PhiLayerSurface> Halve(const PhiLayerSurface& from) {
  const int w = std::max(1, from.width() / 2);
  const int h = std::max(1, from.height() / 2);
  auto half = std::make_unique<PhiLayerSurface>(w, h);
  if (!half->valid()) {
    return nullptr;
  }
  const int sw = from.width();
  const int sh = from.height();
  // SAFETY: each surface holds exactly width*height 32-bit pixels.
  const base::span<const uint32_t> src = UNSAFE_BUFFERS(
      base::span<const uint32_t>(static_cast<const uint32_t*>(from.bits()),
                                 static_cast<size_t>(sw) * sh));
  const base::span<uint32_t> dst = UNSAFE_BUFFERS(base::span<uint32_t>(
      static_cast<uint32_t*>(half->bits()), static_cast<size_t>(w) * h));
  for (int y = 0; y < h; ++y) {
    const size_t r0 = static_cast<size_t>(std::min(2 * y, sh - 1)) * sw;
    const size_t r1 = static_cast<size_t>(std::min(2 * y + 1, sh - 1)) * sw;
    for (int x = 0; x < w; ++x) {
      const size_t c0 = static_cast<size_t>(std::min(2 * x, sw - 1));
      const size_t c1 = static_cast<size_t>(std::min(2 * x + 1, sw - 1));
      const uint32_t a = src[r0 + c0];
      const uint32_t b = src[r0 + c1];
      const uint32_t c = src[r1 + c0];
      const uint32_t d = src[r1 + c1];
      uint32_t out = 0;
      for (int shift = 0; shift < 32; shift += 8) {
        const uint32_t sum = ((a >> shift) & 0xFF) + ((b >> shift) & 0xFF) +
                             ((c >> shift) & 0xFF) + ((d >> shift) & 0xFF);
        out |= ((sum + 2) / 4) << shift;
      }
      dst[static_cast<size_t>(y) * w + x] = out;
    }
  }
  return half;
}

// Whether StretchBlt between two 32-bit DIBs keeps the alpha byte, which a
// frame stretched from a copy needs. It does on every Windows we know of;
// asked once, and AlphaBlend onto a cleared frame stands in where it does
// not.
bool StretchKeepsAlpha() {
  static const bool keeps = [] {
    PhiLayerSurface from(4, 4);
    PhiLayerSurface to(2, 2);
    if (!from.valid() || !to.valid()) {
      return false;
    }
    // SAFETY: 16 and 4 pixels.
    const base::span<uint32_t> f = UNSAFE_BUFFERS(
        base::span<uint32_t>(static_cast<uint32_t*>(from.bits()), 16u));
    for (uint32_t& pixel : f) {
      pixel = 0x40102030u;  // A premultiplied quarter-opaque pixel.
    }
    ::SetStretchBltMode(to.dc(), COLORONCOLOR);
    ::StretchBlt(to.dc(), 0, 0, 2, 2, from.dc(), 0, 0, 4, 4, SRCCOPY);
    ::GdiFlush();
    const uint32_t got = static_cast<const uint32_t*>(to.bits())[0];
    return got == 0x40102030u;
  }();
  return keeps;
}

// Draws the card once at full size into levels[0] and halves it down to
// kSmallestLevelPx. False when there was no memory for it (the flight then
// draws each frame whole).
bool Prepare(Flight& flight) {
  if (Dimmed(flight)) {
    return false;
  }
  const int margin = MarginOf(flight.look);
  const RECT& card = flight.full;
  const RECT surface = {card.left - margin, card.top - margin,
                        card.right + margin, card.bottom + margin};
  auto full = std::make_unique<PhiLayerSurface>(surface.right - surface.left,
                                                surface.bottom - surface.top);
  auto frame = std::make_unique<PhiLayerSurface>(full->width(),
                                                 full->height());
  if (!full->valid() || !frame->valid()) {
    return false;
  }
  Paint(flight, *full, surface, card);
  ::GdiFlush();
  flight.levels.push_back(std::move(full));
  while (flight.levels.back()->width() / 2 >= kSmallestLevelPx &&
         flight.levels.back()->height() >= 2) {
    std::unique_ptr<PhiLayerSurface> half = Halve(*flight.levels.back());
    if (!half) {
      break;
    }
    flight.levels.push_back(std::move(half));
  }
  flight.frame = std::move(frame);
  flight.margin = margin;
  // The picture is in the card now.
  ReleaseSnapshot(flight);
  return true;
}

// One frame: the card at `card` (screen), with its shadow, at `opacity`.
void Draw(Flight& flight, const RECT& card, double opacity) {
  if (flight.levels.empty()) {
    // A dimmed flight: the dim does not scale with the card, so the frame
    // is drawn whole.
    const int margin = MarginOf(flight.look);
    RECT surface = {card.left - margin, card.top - margin,
                    card.right + margin, card.bottom + margin};
    if (Dimmed(flight)) {
      surface = flight.look.scrim;
    }
    PhiLayerSurface layer(surface.right - surface.left,
                          surface.bottom - surface.top);
    if (!layer.valid()) {
      return;
    }
    Paint(flight, layer, surface, card);
    const POINT origin = {surface.left, surface.top};
    layer.Commit(flight.hwnd, &origin, OpacityByte(opacity));
    ShowFlight(flight);
    return;
  }
  // The whole card, shadow room included, scales with it.
  const PhiLayerSurface& top = *flight.levels.front();
  const double scale =
      static_cast<double>(card.right - card.left) /
      std::max(1L, flight.full.right - flight.full.left);
  const int width = std::clamp(
      static_cast<int>(std::lround(top.width() * scale)), 1, top.width());
  const int height = std::clamp(
      static_cast<int>(std::lround(top.height() * scale)), 1, top.height());
  // The nearest copy at least this large.
  const PhiLayerSurface* from = &top;
  for (const std::unique_ptr<PhiLayerSurface>& level : flight.levels) {
    if (level->width() >= width && level->height() >= height) {
      from = level.get();
    }
  }
  HDC dc = flight.frame->dc();
  if (StretchKeepsAlpha()) {
    ::SetStretchBltMode(dc, COLORONCOLOR);
    ::StretchBlt(dc, 0, 0, width, height, from->dc(), 0, 0, from->width(),
                 from->height(), SRCCOPY);
  } else {
    const RECT clear = {0, 0, width, height};
    ::FillRect(dc, &clear, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
    // GDI leaves the alpha byte 0, which is transparent black: a clear.
    const BLENDFUNCTION copy = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    ::GdiAlphaBlend(dc, 0, 0, width, height, from->dc(), 0, 0, from->width(),
                    from->height(), copy);
  }
  ::GdiFlush();
  const double offset = flight.margin * scale;
  POINT origin = {static_cast<LONG>(std::lround(card.left - offset)),
                  static_cast<LONG>(std::lround(card.top - offset))};
  SIZE size = {width, height};
  POINT source = {0, 0};
  BLENDFUNCTION blend = {AC_SRC_OVER, 0, OpacityByte(opacity),
                               AC_SRC_ALPHA};
  ::UpdateLayeredWindow(flight.hwnd, nullptr, &origin, &size, dc, &source, 0,
                        &blend, ULW_ALPHA);
  ShowFlight(flight);
}

void SyncClock() {
  PhiFrameClock& clock = PhiFrameClock::ForThread();
  if (Flights().empty()) {
    clock.Remove(g_clock);
    g_clock = 0;
  } else if (!g_clock) {
    g_clock = clock.Add(&OnFrame);
  }
}

void OnFrame(double now) {
  std::vector<std::unique_ptr<Flight>>& flights = Flights();
  // Landed callbacks run after the walk: one may start or cancel a flight.
  std::vector<std::function<void()>> landed;
  for (auto it = flights.begin(); it != flights.end();) {
    Flight& flight = **it;
    if (flight.done || !flight.hwnd || !::IsWindow(flight.hwnd)) {
      Release(flight);
      it = flights.erase(it);
      continue;
    }
    if (flight.parked) {
      ++it;  // Its last frame is up; waiting for Finish.
      continue;
    }
    // Where the flight is by the clock, however late this frame came.
    const double t = std::clamp(
        (now - flight.start_ms) /
            static_cast<double>(std::max(1, flight.look.duration_ms)),
        0.0, 1.0);
    if (flight.in) {
      const double eased = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
      Draw(flight, Lerp(flight.small, flight.full, eased), eased);
      if (flight.progress) {
        flight.progress(eased);
      }
    } else {
      const double eased = t * t;
      Draw(flight, Lerp(flight.full, flight.small, eased), 1.0 - eased);
      if (flight.progress) {
        flight.progress(eased);
      }
    }
    if (t >= 1.0) {
      // The real card goes up under the last frame, which stays one tick
      // more so there is no gap between the two (or, held, until Finish).
      flight.done = !flight.hold;
      flight.parked = flight.hold;
      if (flight.landed) {
        landed.push_back(std::move(flight.landed));
        flight.landed = nullptr;
      }
    }
    ++it;
  }
  SyncClock();
  for (std::function<void()>& callback : landed) {
    callback();
  }
}

Flight* Start(HWND owner,
              const RECT& full,
              const PhiCardFlight::Anchor& anchor,
              const PhiCardFlight::Look& look) {
  if (full.right - full.left < 8 || full.bottom - full.top < 8) {
    return nullptr;
  }
  static bool registered = false;
  if (!registered) {
    registered = true;
    WNDCLASSW cls = {};
    cls.lpfnWndProc = ::DefWindowProcW;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.lpszClassName = kFlightClass;
    ::RegisterClassW(&cls);
  }
  const HWND root = owner ? ::GetAncestor(owner, GA_ROOT) : nullptr;
  const HWND hwnd = ::CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
          (look.topmost ? WS_EX_TOPMOST : 0),
      kFlightClass, L"", WS_POPUP, full.left, full.top, 1, 1, root, nullptr,
      ::GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) {
    return nullptr;
  }
  auto flight = std::make_unique<Flight>();
  flight->id = NextId();
  flight->hwnd = hwnd;
  flight->full = full;
  flight->small = SmallRect(full, anchor);
  flight->look = look;
  Flight* raw = flight.get();
  Flights().push_back(std::move(flight));
  SyncClock();
  if (!g_clock) {
    Release(*raw);
    Flights().pop_back();
    return nullptr;
  }
  return raw;
}

// The caller has given the flight its picture: draw the card once, and
// start the clock from its first frame.
void Begin(Flight& flight, const RECT& first, double opacity) {
  Prepare(flight);
  flight.start_ms = PhiFrameClock::NowMs();
  Draw(flight, first, opacity);
}

}  // namespace

// static
int PhiCardFlight::FlyIn(HWND owner,
                         const RECT& target,
                         const Anchor& anchor,
                         const Look& look,
                         std::function<void()> landed,
                         std::function<void(double)> progress) {
  if (!PhiAnimationsEnabled()) {
    return 0;  // The caller lands at once, as when no flight could start.
  }
  Flight* flight = Start(owner, target, anchor, look);
  if (!flight) {
    return 0;
  }
  flight->in = true;
  flight->landed = std::move(landed);
  flight->progress = std::move(progress);
  Begin(*flight, flight->small, 0.0);
  return flight->id;
}

namespace {

// What is on screen at `from` now, the hosted page included. Null when
// there is no memory for it.
HBITMAP Grab(const RECT& from) {
  const int width = from.right - from.left;
  const int height = from.bottom - from.top;
  if (width < 8 || height < 8) {
    return nullptr;
  }
  HDC screen = ::GetDC(nullptr);
  HDC memory = ::CreateCompatibleDC(screen);
  HBITMAP bitmap = ::CreateCompatibleBitmap(screen, width, height);
  if (memory && bitmap) {
    HGDIOBJ previous = ::SelectObject(memory, bitmap);
    ::BitBlt(memory, 0, 0, width, height, screen, from.left, from.top,
             SRCCOPY);
    ::SelectObject(memory, previous);
  } else if (bitmap) {
    ::DeleteObject(bitmap);
    bitmap = nullptr;
  }
  if (memory) {
    ::DeleteDC(memory);
  }
  ::ReleaseDC(nullptr, screen);
  return bitmap;
}

// A flight carrying `snapshot` (taken over: freed whatever happens) on this
// thread, in or out. Returns its id, or 0.
int FlySnapshot(HWND owner,
                const RECT& rect,
                const PhiCardFlight::Anchor& anchor,
                const PhiCardFlight::Look& look,
                HBITMAP snapshot,
                bool in,
                bool hold,
                std::function<void()> landed,
                std::function<void(double)> progress) {
  HDC screen = ::GetDC(nullptr);
  HDC memory = snapshot ? ::CreateCompatibleDC(screen) : nullptr;
  ::ReleaseDC(nullptr, screen);
  Flight* flight = memory ? Start(owner, rect, anchor, look) : nullptr;
  if (!flight) {
    if (memory) ::DeleteDC(memory);
    if (snapshot) ::DeleteObject(snapshot);
    return 0;
  }
  flight->in = in;
  flight->hold = hold;
  flight->landed = std::move(landed);
  flight->progress = std::move(progress);
  flight->snapshot_dc = memory;
  flight->snapshot = snapshot;
  flight->snapshot_previous = ::SelectObject(memory, snapshot);
  Begin(*flight, in ? flight->small : flight->full, in ? 0.0 : 1.0);
  return flight->id;
}

void CancelHere(int id, bool finish) {
  for (std::unique_ptr<Flight>& flight : Flights()) {
    if (flight->id == id) {
      if (!finish) {
        flight->landed = nullptr;
        flight->progress = nullptr;
      }
      flight->done = true;  // Released on the next frame.
    }
  }
}

// --- The flight thread -----------------------------------------------------
//
// Detached flights are drawn here, on a thread of their own, so their frames
// keep coming while the UI thread is busy: when a menu closes, Chromium's
// own work right after it held the UI thread for 60-80 ms on nuc, and a
// pop-out drawn there froze for as long (PHI-2269). The UI thread hands a
// flight over with its picture already taken, and hears back on its own
// receiver window when a pop-in has landed.

constexpr UINT kRunMessage = WM_APP + 0x26A;
constexpr UINT kLandedMessage = WM_APP + 0x26B;

class FlightThread {
 public:
  // Started on first use; null when it cannot be.
  static FlightThread* Get() {
    static FlightThread* thread = [] {
      auto* t = new FlightThread();
      return t->Start() ? t : nullptr;
    }();
    return thread;
  }

  // Runs `task` on the flight thread, soon.
  void Run(std::function<void()> task) {
    ::EnterCriticalSection(&lock_);
    tasks_.push_back(std::move(task));
    ::LeaveCriticalSection(&lock_);
    ::PostMessageW(hwnd_, kRunMessage, 0, 0);
  }

 private:
  FlightThread() { ::InitializeCriticalSection(&lock_); }

  bool Start() {
    HANDLE ready = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ready) {
      return false;
    }
    ready_ = ready;
    HANDLE thread = ::CreateThread(nullptr, 0, &FlightThread::Main, this, 0,
                                   nullptr);
    if (thread) {
      ::SetThreadPriority(thread, THREAD_PRIORITY_ABOVE_NORMAL);
      ::WaitForSingleObject(ready, 2000);
      ::CloseHandle(thread);
    }
    ::CloseHandle(ready);
    ready_ = nullptr;
    return hwnd_ != nullptr;
  }

  static DWORD WINAPI Main(void* param) {
    FlightThread* self = static_cast<FlightThread*>(param);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &FlightThread::Proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PhiCardFlightThread";
    ::RegisterClassExW(&wc);
    self->hwnd_ = ::CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0,
                                    HWND_MESSAGE, nullptr,
                                    ::GetModuleHandleW(nullptr), nullptr);
    if (self->hwnd_) {
      ::SetWindowLongPtrW(self->hwnd_, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(self));
    }
    ::SetEvent(self->ready_);
    if (!self->hwnd_) {
      return 1;
    }
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
      ::TranslateMessage(&msg);
      ::DispatchMessageW(&msg);
    }
    return 0;
  }

  static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wparam,
                               LPARAM lparam) {
    if (message == kRunMessage) {
      auto* self = reinterpret_cast<FlightThread*>(
          ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      if (self) {
        std::vector<std::function<void()>> tasks;
        ::EnterCriticalSection(&self->lock_);
        tasks.swap(self->tasks_);
        ::LeaveCriticalSection(&self->lock_);
        for (std::function<void()>& task : tasks) {
          task();
        }
      }
      return 0;
    }
    return ::DefWindowProcW(hwnd, message, wparam, lparam);
  }

  HWND hwnd_ = nullptr;
  HANDLE ready_ = nullptr;
  CRITICAL_SECTION lock_;
  std::vector<std::function<void()>> tasks_;
};

// The caller's side (the UI thread): each detached pop-in's landing, run
// when the flight thread says it has landed.
std::map<int, std::function<void()>>& Landings() {
  static std::map<int, std::function<void()>>* landings =
      new std::map<int, std::function<void()>>();
  return *landings;
}

LRESULT CALLBACK ReceiverProc(HWND hwnd,
                              UINT message,
                              WPARAM wparam,
                              LPARAM lparam) {
  if (message == kLandedMessage) {
    const int id = static_cast<int>(wparam);
    std::function<void()> landed;
    const auto it = Landings().find(id);
    if (it != Landings().end()) {
      landed = std::move(it->second);
      Landings().erase(it);
    }
    if (landed) {
      landed();  // The real window goes up under the held last frame...
    }
    if (FlightThread* thread = FlightThread::Get()) {
      thread->Run([id] { CancelHere(id, /*finish=*/true); });  // ...then off.
    }
    return 0;
  }
  return ::DefWindowProcW(hwnd, message, wparam, lparam);
}

// The receiver window, on the thread that first asks for it.
HWND Receiver() {
  static HWND receiver = [] {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &ReceiverProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PhiCardFlightReceiver";
    ::RegisterClassExW(&wc);
    return ::CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0,
                             HWND_MESSAGE, nullptr,
                             ::GetModuleHandleW(nullptr), nullptr);
  }();
  return receiver;
}

}  // namespace

// static
int PhiCardFlight::FlyInSnapshot(HWND owner,
                                 const RECT& target,
                                 const Anchor& anchor,
                                 const Look& look,
                                 HBITMAP snapshot,
                                 std::function<void()> landed) {
  if (!PhiAnimationsEnabled()) {
    if (snapshot) {
      ::DeleteObject(snapshot);  // Taken over, as on every other path.
    }
    return 0;
  }
  return FlySnapshot(owner, target, anchor, look, snapshot, /*in=*/true,
                     /*hold=*/false, std::move(landed), nullptr);
}

// static
int PhiCardFlight::FlyOut(HWND owner,
                          const RECT& from,
                          const Anchor& anchor,
                          const Look& look,
                          std::function<void(double)> progress) {
  if (!PhiAnimationsEnabled()) {
    return 0;
  }
  HBITMAP bitmap = Grab(from);
  return bitmap ? FlySnapshot(owner, from, anchor, look, bitmap, /*in=*/false,
                              /*hold=*/false, nullptr, std::move(progress))
                : 0;
}

// static
bool PhiCardFlight::FlyInSnapshotDetached(const RECT& target,
                                          const Anchor& anchor,
                                          const Look& look,
                                          HBITMAP snapshot,
                                          std::function<void()> landed,
                                          int* id) {
  FlightThread* thread = FlightThread::Get();
  const HWND receiver = Receiver();
  if (!PhiAnimationsEnabled() || !thread || !receiver || !snapshot) {
    return false;
  }
  const int ticket = NextId();
  Landings()[ticket] = std::move(landed);
  *id = ticket;
  thread->Run([=] {
    const int flight = FlySnapshot(
        nullptr, target, anchor, look, snapshot, /*in=*/true, /*hold=*/true,
        [ticket, receiver] {
          // Sent, not posted: the UI thread may be in a menu's loop, which
          // a posted message does not wake.
          ::SendNotifyMessageW(receiver, kLandedMessage, ticket, 0);
        },
        nullptr);
    if (!flight) {
      // Never started: land at once, so the window is not left invisible.
      ::SendNotifyMessageW(receiver, kLandedMessage, ticket, 0);
      return;
    }
    // The ticket is the caller's name for it; keep the two together.
    for (std::unique_ptr<Flight>& f : Flights()) {
      if (f->id == flight) {
        f->id = ticket;
      }
    }
  });
  return true;
}

// static
bool PhiCardFlight::FlyOutDetached(const RECT& from,
                                   const Anchor& anchor,
                                   const Look& look) {
  FlightThread* thread = FlightThread::Get();
  if (!PhiAnimationsEnabled() || !thread) {
    return false;
  }
  HBITMAP bitmap = Grab(from);
  if (!bitmap) {
    return false;
  }
  thread->Run([=] {
    FlySnapshot(nullptr, from, anchor, look, bitmap, /*in=*/false,
                /*hold=*/false, nullptr, nullptr);
  });
  return true;
}

// static
void PhiCardFlight::Detach(int id) {
  if (id == 0) {
    return;
  }
  for (std::unique_ptr<Flight>& flight : Flights()) {
    if (flight->id == id) {
      flight->landed = nullptr;
      flight->progress = nullptr;
    }
  }
}

// static
void PhiCardFlight::Cancel(int id) {
  if (id == 0) {
    return;
  }
  CancelHere(id, /*finish=*/false);
  if (Landings().erase(id)) {
    if (FlightThread* thread = FlightThread::Get()) {
      thread->Run([id] { CancelHere(id, /*finish=*/false); });
    }
  }
}

}  // namespace phi_client
