// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_BACKDROP_H_
#define PHIBROWSER_WIN_CLIENT_PHI_BACKDROP_H_

#include <algorithm>
#include <cstdint>
#include <vector>

#include "client/phi_theme.h"

namespace phi_client {

// Recover coverage from GDI's opaque RGB painting over a known ground.
// Removing the ground contribution keeps antialiased glyph edges from
// acquiring opaque halos on glass. An 80% tint remains over the OS backdrop.
// Inputs are packed RGB (0xRRGGBB); output is premultiplied ARGB for a DIB.
//
// The theme ground's opacity over the OS backdrop (sidebar, address row and
// window ground alike). Appearance ▸ "Sidebar transparency" sets it; its
// default, 50 %, lets the backdrop show through by half (the Mac's fixed
// overlay alpha, ThemeColorAdjustment.defaultOverlayAlpha 0.8, is 20 %).
// One value for the whole client, as the preference is.
inline constexpr int kPhiBackdropDefaultTintAlpha = 128;
inline int g_phi_backdrop_tint_alpha = kPhiBackdropDefaultTintAlpha;

// `percent` transparent (0-100) as the tint's alpha.
inline void PhiSetBackdropTransparency(int percent) {
  g_phi_backdrop_tint_alpha =
      (255 * (100 - std::clamp(percent, 0, 100)) + 50) / 100;
}

// A dark tint never shows more of the backdrop than the Mac's does: its
// overlay alpha, 0.8 (PHI-2127). The tint is read over black, so what shows
// through adds straight onto the ground: over a light desktop Windows' dark
// acrylic passes far more light than the Mac's dark material, and a dark or
// Incognito sidebar at the default 50 % came out mid-grey with its white
// labels and icons washed out. A light tint keeps the slider's alpha: over
// a dark desktop the light acrylic stays light. The slider still makes a
// dark sidebar more opaque, below 20 %.
inline constexpr int kPhiBackdropDarkMinTintAlpha = 204;

// The tint's alpha for a palette laid over `neutral`, the backing every
// caller passes: black for a dark palette, white for a light one.
inline int PhiBackdropTintAlpha(uint32_t neutral) {
  const int sum = static_cast<int>((neutral & 255) + ((neutral >> 8) & 255) +
                                   ((neutral >> 16) & 255));
  return sum < 3 * 128 ? std::max(g_phi_backdrop_tint_alpha,
                                  kPhiBackdropDarkMinTintAlpha)
                       : g_phi_backdrop_tint_alpha;
}

inline int PhiBackdropCoverage(uint32_t pixel, uint32_t ground) {
  int coverage = 0;
  for (int shift : {0, 8, 16}) {
    const int c = (pixel >> shift) & 255;
    const int g = (ground >> shift) & 255;
    if (c < g) {
      coverage = std::max(coverage, ((g - c) * 255 + g - 1) / g);
    } else if (c > g) {
      coverage = std::max(coverage,
                          ((c - g) * 255 + 254 - g) / (255 - g));
    }
  }
  return coverage;
}

// The tint is `pixel` read as one colour at PhiBackdropTintAlpha over
// `ground`, as the Mac lays its overlay colour over the material; only a
// pixel too far from `ground` for that alpha takes more.
// PhiBackdropPixel with the tint's alpha raised by `opacity` (0-255) of the
// way to opaque: a page-coloured address row is opaque, a plain one shows
// the backdrop, and the page colour's fade passes between the two.
inline uint32_t PhiBackdropPixelRaised(uint32_t pixel,
                                       uint32_t ground,
                                       int opacity) {
  const int tint = PhiBackdropTintAlpha(ground);
  const int floor =
      tint + ((255 - tint) * std::clamp(opacity, 0, 255) + 127) / 255;
  const int alpha = std::max(floor, PhiBackdropCoverage(pixel, ground));
  uint32_t result = static_cast<uint32_t>(alpha) << 24;
  for (int shift : {0, 8, 16}) {
    const int c = (pixel >> shift) & 255;
    const int g = (ground >> shift) & 255;
    const int premultiplied = c - (g * (255 - alpha) + 127) / 255;
    result |= static_cast<uint32_t>(std::clamp(premultiplied, 0, alpha))
              << shift;
  }
  return result;
}

inline uint32_t PhiBackdropPixel(uint32_t pixel, uint32_t ground) {
  const int alpha = std::max(PhiBackdropTintAlpha(ground),
                             PhiBackdropCoverage(pixel, ground));
  uint32_t result = static_cast<uint32_t>(alpha) << 24;
  for (int shift : {0, 8, 16}) {
    const int c = (pixel >> shift) & 255;
    const int g = (ground >> shift) & 255;
    const int premultiplied = c - (g * (255 - alpha) + 127) / 255;
    result |= static_cast<uint32_t>(std::clamp(premultiplied, 0, alpha))
              << shift;
  }
  return result;
}

// Skia's SkColor takes straight ARGB, unlike the shell's premultiplied DIB.
// Use the same theme tint for compositor-owned surfaces such as split gaps.
inline uint32_t PhiBackdropColor(uint32_t ground, bool dark) {
  const uint32_t pixel = PhiBackdropPixel(ground, dark ? 0 : 0xFFFFFF);
  const uint32_t alpha = pixel >> 24;
  if (alpha == 0) {
    return 0;  // Fully transparent (100 %): nothing to un-premultiply.
  }
  uint32_t result = alpha << 24;
  for (int shift : {0, 8, 16}) {
    result |= ((((pixel >> shift) & 255) * 255 + alpha / 2) / alpha) << shift;
  }
  return result;
}

// Replace a GDI image's opaque ground with a premultiplied backdrop, while
// preserving its controls' coverage. Derive the backdrop by removing the
// neutral white/black backing from the theme ground with PhiBackdropPixel:
// fading the already-tinted ground itself would attenuate the theme twice.
inline uint32_t PhiBackdropPixelOver(uint32_t pixel,
                                     uint32_t ground,
                                     uint32_t backdrop,
                                     int minimum_coverage = 0) {
  // Known geometry can require opaque coverage even when a card happens
  // to have the same RGB as the ground beneath it.
  const int coverage = std::max(PhiBackdropCoverage(pixel, ground),
                                std::clamp(minimum_coverage, 0, 255));
  const int remaining = 255 - coverage;
  const int alpha = coverage + ((backdrop >> 24) * remaining + 127) / 255;
  uint32_t result = static_cast<uint32_t>(alpha) << 24;
  for (int shift : {0, 8, 16}) {
    const int c = (pixel >> shift) & 255;
    const int g = (ground >> shift) & 255;
    const int b = (backdrop >> shift) & 255;
    const int channel = c - (g * remaining + 127) / 255 +
                        (b * remaining + 127) / 255;
    result |= static_cast<uint32_t>(std::clamp(channel, 0, alpha)) << shift;
  }
  return result;
}

// `a` over `b` by `weight` (0-255) of `a`, both premultiplied ARGB: an
// antialiased edge between two backdrop surfaces.
inline uint32_t PhiBackdropMix(uint32_t a, uint32_t b, int weight) {
  weight = std::clamp(weight, 0, 255);
  uint32_t result = 0;
  for (int shift : {0, 8, 16, 24}) {
    const int ca = (a >> shift) & 255;
    const int cb = (b >> shift) & 255;
    result |= static_cast<uint32_t>((ca * weight + cb * (255 - weight) + 127) /
                                    255)
              << shift;
  }
  return result;
}

// The packed RGB (0xRRGGBB) of a COLORREF / PhiColor (0x00BBGGRR).
inline uint32_t PhiPackedRgb(PhiColor color) {
  return (static_cast<uint32_t>(PhiRed(color)) << 16) |
         (static_cast<uint32_t>(PhiGreen(color)) << 8) |
         static_cast<uint32_t>(PhiBlue(color));
}

// The Space palette's grain (NavigationPaletteNoiseLayer, Mac d8af0a95)
// laid over a premultiplied ARGB backdrop pixel at device pixel (x, y):
// white or black at the tile's alpha × 0.28 × `noise`, inside the
// backdrop's own opacity, so its alpha is unchanged. The tile is
// stationary: (x, y) are the surface's own pixel coordinates.
inline uint32_t PhiGrainOver(uint32_t premultiplied,
                             int x,
                             int y,
                             double noise) {
  const PhiGrain grain = PhiGrainAt(x, y);
  const int weight = static_cast<int>(
      grain.alpha * noise * kPhiGrainStrength + 0.5);
  if (weight <= 0) {
    return premultiplied;
  }
  const int alpha = static_cast<int>(premultiplied >> 24);
  const int ink = grain.white ? alpha : 0;
  uint32_t result = premultiplied & 0xFF000000u;
  for (int shift : {0, 8, 16}) {
    const int c = (premultiplied >> shift) & 255;
    result |= static_cast<uint32_t>(
                  (c * (255 - weight) + ink * weight + 127) / 255)
              << shift;
  }
  return result;
}

// PhiGrainOver when the palette has grain; the pixel as it is otherwise.
inline uint32_t PhiPaletteGrain(const PhiPalette& palette,
                                uint32_t premultiplied,
                                int x,
                                int y) {
  return palette.ground_noise > 0
             ? PhiGrainOver(premultiplied, x, y, palette.ground_noise)
             : premultiplied;
}

// The backdrop each row of a surface sits on, for PhiBackdropPixelOver:
// `palette`'s sidebar ground at that row's place in a column `full_height`
// tall whose top is `first_row` rows above the surface. `glass` gives the
// premultiplied tint over the OS backdrop (PhiBackdropPixel); otherwise the
// ground itself, opaque. Painting stays on the flat ground_top; regrading
// each pixel against it moves the ground onto the palette's gradient while
// every wash, label and card keeps its coverage.
inline std::vector<uint32_t> PhiBackdropRowGrounds(const PhiPalette& palette,
                                                   int first_row,
                                                   int rows,
                                                   int full_height,
                                                   bool glass) {
  std::vector<uint32_t> grounds(static_cast<size_t>(std::max(rows, 0)));
  const double span = full_height > 1 ? full_height - 1.0 : 1.0;
  for (int y = 0; y < rows; ++y) {
    const uint32_t rgb = PhiPackedRgb(
        PhiPaletteGroundAt(palette, (first_row + y) / span));
    grounds[static_cast<size_t>(y)] =
        glass ? PhiBackdropPixel(rgb, palette.dark ? 0 : 0xFFFFFF)
              : 0xFF000000u | rgb;
  }
  return grounds;
}

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_BACKDROP_H_
