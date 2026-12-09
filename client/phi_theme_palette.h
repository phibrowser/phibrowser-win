// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_THEME_PALETTE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_THEME_PALETTE_H_

#include <array>
#include <optional>
#include <string>

#include "client/phi_util.h"

// The Mac's ThemePalette (Utilities/Theme/Theme.swift), version 7 (Mac
// d8af0a95, bf1d678b): ONE per-Space record that resolves to BOTH
// appearances. It stores an anchor hue, a radial position, an HSL colour
// saturation, an intensity, an optional grain amount and a harmony; only the
// anchor hue is stored, the other one or two colours derive from the harmony
// (analogous +40°, complementary +180°, three colours ±40°; split
// complementary +150° / +210° is kept for records saved before 2.20).
//
// Resolution follows Arc 1.173.1's SpaceStyleEditor as the Mac recovered
// it: the angle is the hue, the radius maps linearly onto HSL lightness
// (light 0.575–0.97, dark 0.02–0.425; a preset uses its own seed ± 0.25),
// the HSL saturation is stored on its own. Intensity sets Arc's colour-layer
// alpha `a = 0.2 + 0.55 × intensity` over a neutral underlay of
// `min(a, 0.5)` (× 0.35 in dark), flattened into one colour at
// `a + underlay × (1 − a)` over white or black.
//
// The record is LOCAL: it lives in the account defaults beside the theme
// pins (spaceThemePalettes, the Mac's key) and is NOT on the Space sync
// payload. HOST-CLEAN: STL + phi_util.h, so the geometry and the colour
// maps can be host-tested without windows.h.
namespace phi_client {

// HSB components, each 0...1 — what NSColor.getHue(saturation:brightness:)
// reads and what NSColor(hue:saturation:brightness:) takes.
struct PhiHsb {
  double hue = 0;
  double saturation = 0;
  double brightness = 0;
};

PhiHsb PhiHsbOf(PhiColor color);
PhiColor PhiColorFromHsb(const PhiHsb& hsb);

// An sRGB colour with unit components and a straight (not premultiplied)
// alpha — what the resolver produces before it is laid over a ground.
struct PhiRgba {
  double r = 0;
  double g = 0;
  double b = 0;
  double a = 1;
};

struct PhiThemePalette {
  enum class Harmony {
    kSingle,
    kAnalogous,
    kComplementary,
    kSplitComplementary,
    kAnalogousThree,
  };

  // A point of the unit field (0...1 both ways, y down).
  struct Point {
    double x = 0.5;
    double y = 0.5;
  };

  // The stored record's schema version (ThemePalette.version).
  static constexpr int kVersion = 7;
  // Through 2.19 `saturation` was an HSB field radius, not a lightness
  // position; such records are rebuilt on decode (FromLegacyHsb).
  static constexpr int kLastHsbVersion = 3;

  double hue = 0;               // 0...1, wrapped.
  double saturation = 0;        // 0...1: the handle's radial position.
  double brightness = 1;        // Legacy; stored for compatibility only.
  double color_saturation = 1;  // 0...1: the colours' HSL saturation.
  double opacity = 0.5;         // 0...1: the Intensity slider.
  double noise = 0;             // 0...1: the Noise slider.
  Harmony harmony = Harmony::kSingle;
  // A preset's seed lightness: drags keep its ± 0.25 range in both
  // appearances. `preserves_preset_lightness` holds white, black and very
  // pale swatches at their catalog colour until the first radial edit.
  std::optional<double> preset_lightness;
  bool preserves_preset_lightness = false;

  bool operator==(const PhiThemePalette&) const = default;

  // Normalises as the Mac's initialiser does: hue wrapped, the rest clamped.
  static PhiThemePalette Make(double hue,
                              double saturation,
                              double brightness,
                              Harmony harmony,
                              double opacity = 0.5,
                              double color_saturation = 1);
  // init(presetColor:): the swatch's colour, with its own lightness range.
  static PhiThemePalette FromPresetColor(PhiColor color);
  // init(color:appearance:): the colour's HSL hue and saturation, its
  // lightness placed in the appearance's range.
  static PhiThemePalette FromColor(PhiColor color, bool dark);
  static PhiThemePalette FromColor(const PhiRgba& color, bool dark);
  // init(hsbHue:radius:brightness:harmony:) (Mac bf1d678b): a version ≤ 3
  // record rebuilt so its light backdrop composites to the 2.19 colour at
  // the legacy 0.8 alpha; off-centre handles keep a hue accent.
  static PhiThemePalette FromLegacyHsb(double hue,
                                       double radius,
                                       double brightness,
                                       Harmony harmony);

  int color_count() const;
  static int ColorCountOf(Harmony harmony);
  // A legacy record's harmony from its colour count (1 single, 2
  // complementary, 3 split complementary).
  static Harmony HarmonyForCount(int count);
  // The wire spelling ("single", "analogous", "complementary",
  // "splitComplementary", "analogousThree"); false for anything else.
  static const char* HarmonyName(Harmony harmony);
  static bool HarmonyFromName(const std::string& name, Harmony* out);

  // The hue of colour `index` (0 is the anchor), wrapped.
  double HueAt(int index) const;
  // The HSL lightness the handles select for one appearance.
  double SelectedLightness(bool dark) const;
  // selectionColors: colour `index` as the handle shows it, before the
  // backdrop compositing.
  PhiColor SelectionColor(int index, bool dark) const;
  // resolvedOpacity: the intensity's combined alpha (colour layer and
  // neutral underlay), 0...1.
  double ResolvedOpacity(bool dark) const;
  int ResolvedAlpha(bool dark) const;  // The same, 0-255.
  // resolvedColor: colour `index` unpremultiplied over the white (light) or
  // black (dark) underlay, at ResolvedOpacity.
  PhiRgba ResolvedRgba(int index, bool dark) const;
  PhiColor ResolvedColor(int index, bool dark) const;
  // The accent (the Mac's themeColor) the palette's anchor hue carries:
  // S .65 / B .60 in light, S .50 / B .85 in dark; the default accent for
  // an achromatic or centred selection.
  PhiColor Accent(bool dark) const;

  // Where handle `index` sits on the unit field: hue → angle directly,
  // radius = saturation × 0.495 (Arc's pad reaches 99 % of its half-width).
  Point HandlePosition(int index) const;
  // The record after handle `index` is dragged to `point`: the anchor
  // follows so the harmony holds across the hue wrap. `snap_to_center`
  // (pointer edits only) sends every linked handle to neutral within
  // 0.025 of the centre, keeping the hue.
  PhiThemePalette MovingHandle(int index,
                               Point point,
                               bool snap_to_center) const;
  PhiThemePalette SettingHarmony(Harmony value) const;
  PhiThemePalette SettingBrightness(double value) const;
  PhiThemePalette SettingOpacity(double value) const;
  PhiThemePalette SettingNoise(double value) const;
  // The handle's radius; leaves a preset's catalog lightness.
  PhiThemePalette SettingRadialPosition(double value) const;
  PhiThemePalette RotatingHue(double delta) const;

  // The field's radius as a fraction of its side (handles never leave it).
  static constexpr double kFieldRadius = 0.495;
  // Within this radius a pointer edit snaps to neutral (≈ 6 pt of 244).
  static constexpr double kCenterSnapRadius = 0.025;
  // At or below this HSL saturation the accent is the default one.
  static constexpr double kAccentSaturationFloor = 0.01;
};

// The Mac sidebar's former palette gradient: one continuous blend in Oklab.
// Kept for callers that still blend two arbitrary colours smoothly.
PhiColor PhiOklabGradient(const std::array<PhiColor, 3>& colors,
                          int count,
                          double position);

// The Mac's NavigationPaletteLayer (d8af0a95) over `stops` laid on one
// ground: the primary (stop 0) is solid; a second colour fades in from the
// top (strength 0.72, from 52 % of the way down), a third from the bottom
// (strength 0.56, from 38 % of the way down). `position` runs 0 top ... 1
// bottom. Every stop carries the same alpha over the same ground, so the
// layered fill is a plain blend of the composited stops.
PhiColor PhiNavigationPaletteAt(const std::array<PhiColor, 3>& stops,
                                int count,
                                double position);

// NavigationPaletteNoiseLayer's stationary 128-pixel grain tile: the alpha
// (0-255) and whether the grain at device pixel (x, y) is white (else
// black). Drawn at one tile pixel per device pixel, at 0.28 × noise.
struct PhiGrain {
  int alpha = 0;
  bool white = false;
};
PhiGrain PhiGrainAt(int x, int y);
inline constexpr double kPhiGrainStrength = 0.28;

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_THEME_PALETTE_H_
