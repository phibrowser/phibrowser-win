// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_theme_palette.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace phi_client {

namespace {

constexpr double kPi = 3.14159265358979323846;

double WrappedHue(double value) {
  if (!std::isfinite(value)) {
    return 0;
  }
  return value - std::floor(value);
}

double Unit(double value) {
  return std::isfinite(value) ? std::min(std::max(value, 0.0), 1.0) : 0;
}

double HueOffset(PhiThemePalette::Harmony harmony, int index) {
  switch (harmony) {
    case PhiThemePalette::Harmony::kSingle:
      return 0;
    case PhiThemePalette::Harmony::kAnalogous:
      return index * 40.0 / 360.0;
    case PhiThemePalette::Harmony::kComplementary:
      return index / 2.0;
    case PhiThemePalette::Harmony::kAnalogousThree:
      return index == 0 ? 0 : (index == 1 ? 40.0 : -40.0) / 360.0;
    case PhiThemePalette::Harmony::kSplitComplementary:
      switch (index) {
        case 1:
          return 150.0 / 360.0;
        case 2:
          return 210.0 / 360.0;
        default:
          return 0;
      }
  }
  return 0;
}

struct Range {
  double lower = 0;
  double upper = 1;
  bool Contains(double value) const { return value >= lower && value <= upper; }
};

// Arc 1.173.1's explicit appearance ranges, recovered from SpaceStyleEditor.
Range LightnessRange(bool dark) {
  return dark ? Range{0.02, 0.425} : Range{0.575, 0.97};
}

Range PresetRange(double lightness) {
  return {std::max(0.01, lightness - 0.25), std::min(0.97, lightness + 0.25)};
}

struct Hsl {
  double hue = 0;
  double saturation = 0;
  double lightness = 0;
};

// hslComponents(of:): the hue is NSColor's (the HSB hue), achromatic 0.
Hsl HslOf(double r, double g, double b) {
  const double upper = std::max({r, g, b});
  const double lower = std::min({r, g, b});
  Hsl out;
  out.lightness = (upper + lower) / 2;
  const double chroma = upper - lower;
  out.saturation =
      chroma == 0 ? 0 : chroma / (1 - std::fabs(2 * out.lightness - 1));
  if (chroma > 0) {
    double hue = 0;
    if (upper == r) {
      hue = (g - b) / chroma;
    } else if (upper == g) {
      hue = 2 + (b - r) / chroma;
    } else {
      hue = 4 + (r - g) / chroma;
    }
    out.hue = WrappedHue(hue / 6);
  }
  return out;
}

// hslColor(hue:saturation:lightness:), unit sRGB.
PhiRgba HslColor(double hue, double saturation, double lightness) {
  const double upper = lightness <= 0.5
                           ? lightness * (1 + saturation)
                           : lightness + saturation - lightness * saturation;
  const double lower = 2 * lightness - upper;
  const auto channel = [&](double offset) {
    const double h = WrappedHue(hue + offset);
    if (h < 1.0 / 6) {
      return lower + (upper - lower) * 6 * h;
    }
    if (h < 0.5) {
      return upper;
    }
    if (h < 2.0 / 3) {
      return lower + (upper - lower) * (2.0 / 3 - h) * 6;
    }
    return lower;
  };
  return {channel(1.0 / 3), channel(0), channel(-1.0 / 3), 1};
}

PhiColor ColorOf(const PhiRgba& rgba) {
  const auto channel = [](double value) {
    return static_cast<int>(std::lround(Unit(value) * 255));
  };
  return PhiRgb(channel(rgba.r), channel(rgba.g), channel(rgba.b));
}

PhiRgba RgbaOf(PhiColor color) {
  return {PhiRed(color) / 255.0, PhiGreen(color) / 255.0,
          PhiBlue(color) / 255.0, 1};
}

}  // namespace

PhiHsb PhiHsbOf(PhiColor color) {
  const double r = PhiRed(color) / 255.0;
  const double g = PhiGreen(color) / 255.0;
  const double b = PhiBlue(color) / 255.0;
  const double max = std::max({r, g, b});
  const double min = std::min({r, g, b});
  const double delta = max - min;
  PhiHsb out;
  out.brightness = max;
  out.saturation = max > 0 ? delta / max : 0;
  if (delta > 0) {
    double hue = 0;
    if (max == r) {
      hue = (g - b) / delta;
    } else if (max == g) {
      hue = 2 + (b - r) / delta;
    } else {
      hue = 4 + (r - g) / delta;
    }
    out.hue = WrappedHue(hue / 6);
  }
  return out;
}

namespace {

PhiRgba RgbaFromHsb(const PhiHsb& hsb) {
  const double h = WrappedHue(hsb.hue) * 6;
  const double s = Unit(hsb.saturation);
  const double v = Unit(hsb.brightness);
  const double c = v * s;
  const double x = c * (1 - std::fabs(std::fmod(h, 2.0) - 1));
  const double m = v - c;
  double r = 0, g = 0, b = 0;
  if (h < 1) {
    r = c;
    g = x;
  } else if (h < 2) {
    r = x;
    g = c;
  } else if (h < 3) {
    g = c;
    b = x;
  } else if (h < 4) {
    g = x;
    b = c;
  } else if (h < 5) {
    r = x;
    b = c;
  } else {
    r = c;
    b = x;
  }
  return {r + m, g + m, b + m, 1};
}

}  // namespace

PhiColor PhiColorFromHsb(const PhiHsb& hsb) {
  return ColorOf(RgbaFromHsb(hsb));
}

PhiThemePalette PhiThemePalette::Make(double hue,
                                      double saturation,
                                      double brightness,
                                      Harmony harmony,
                                      double opacity,
                                      double color_saturation) {
  PhiThemePalette palette;
  palette.hue = WrappedHue(hue);
  palette.saturation = Unit(saturation);
  palette.brightness = Unit(brightness);
  palette.opacity = Unit(opacity);
  palette.color_saturation = Unit(color_saturation);
  palette.harmony = harmony;
  return palette;
}

PhiThemePalette PhiThemePalette::FromPresetColor(PhiColor color) {
  const PhiRgba rgba = RgbaOf(color);
  const Hsl hsl = HslOf(rgba.r, rgba.g, rgba.b);
  const Range range = PresetRange(hsl.lightness);
  PhiThemePalette palette =
      Make(hsl.hue, (hsl.lightness - range.lower) / (range.upper - range.lower),
           1, Harmony::kSingle, 0.5, hsl.saturation);
  palette.preset_lightness = hsl.lightness;
  palette.preserves_preset_lightness = !range.Contains(hsl.lightness);
  return palette;
}

PhiThemePalette PhiThemePalette::FromColor(const PhiRgba& color, bool dark) {
  const Hsl hsl = HslOf(Unit(color.r), Unit(color.g), Unit(color.b));
  const Range range = LightnessRange(dark);
  return Make(hsl.hue,
              (hsl.lightness - range.lower) / (range.upper - range.lower), 1,
              Harmony::kSingle, 0.5, hsl.saturation);
}

PhiThemePalette PhiThemePalette::FromColor(PhiColor color, bool dark) {
  return FromColor(RgbaOf(color), dark);
}

PhiThemePalette PhiThemePalette::FromLegacyHsb(double hue,
                                               double radius,
                                               double brightness,
                                               Harmony harmony) {
  radius = Unit(radius);
  brightness = Unit(brightness);
  const PhiRgba backdrop =
      RgbaFromHsb({WrappedHue(hue), radius * 0.52, 0.65 + brightness * 0.35});
  // Light resolves to alpha + 0.5 × (1 − alpha) once alpha ≥ 0.5, so this
  // lands on the legacy 0.8 overlay alpha.
  constexpr double kLegacyAlpha = 0.8;
  constexpr double kAlpha = 2 * kLegacyAlpha - 1;
  // The resolver blends the selection over a white underlay; invert that.
  const auto selection = [](double channel) {
    return Unit((kLegacyAlpha * channel - (kLegacyAlpha - kAlpha)) / kAlpha);
  };
  PhiThemePalette palette =
      FromColor(PhiRgba{selection(backdrop.r), selection(backdrop.g),
                        selection(backdrop.b), 1},
                /*dark=*/false);
  palette.hue = WrappedHue(hue);
  palette.brightness = brightness;
  palette.harmony = harmony;
  palette.opacity = Unit((kAlpha - 0.2) / 0.55);
  // 2.19 derived the accent from the hue for any off-centre handle. Keep
  // migrated handles clear of the centre snap and the accent's saturation
  // floor so they still do.
  if (radius > 0) {
    palette.saturation = std::max(palette.saturation,
                                  kCenterSnapRadius * 1.1 / kFieldRadius);
    palette.color_saturation =
        std::max(palette.color_saturation,
                 std::nextafter(kAccentSaturationFloor, 1.0));
  }
  return palette;
}

int PhiThemePalette::ColorCountOf(Harmony harmony) {
  switch (harmony) {
    case Harmony::kSingle:
      return 1;
    case Harmony::kAnalogous:
    case Harmony::kComplementary:
      return 2;
    case Harmony::kSplitComplementary:
    case Harmony::kAnalogousThree:
      return 3;
  }
  return 1;
}

int PhiThemePalette::color_count() const {
  return ColorCountOf(harmony);
}

PhiThemePalette::Harmony PhiThemePalette::HarmonyForCount(int count) {
  switch (std::min(std::max(count, 1), 3)) {
    case 1:
      return Harmony::kSingle;
    case 2:
      return Harmony::kComplementary;
    default:
      return Harmony::kSplitComplementary;
  }
}

const char* PhiThemePalette::HarmonyName(Harmony harmony) {
  switch (harmony) {
    case Harmony::kSingle:
      return "single";
    case Harmony::kAnalogous:
      return "analogous";
    case Harmony::kComplementary:
      return "complementary";
    case Harmony::kSplitComplementary:
      return "splitComplementary";
    case Harmony::kAnalogousThree:
      return "analogousThree";
  }
  return "single";
}

bool PhiThemePalette::HarmonyFromName(const std::string& name, Harmony* out) {
  for (Harmony harmony :
       {Harmony::kSingle, Harmony::kAnalogous, Harmony::kComplementary,
        Harmony::kSplitComplementary, Harmony::kAnalogousThree}) {
    if (name == HarmonyName(harmony)) {
      *out = harmony;
      return true;
    }
  }
  return false;
}

double PhiThemePalette::HueAt(int index) const {
  return WrappedHue(hue + HueOffset(harmony, index));
}

double PhiThemePalette::SelectedLightness(bool dark) const {
  // White, black and very pale swatches start at their catalog colour. The
  // first radial edit brings them into the draggable range.
  if (preserves_preset_lightness && preset_lightness) {
    return *preset_lightness;
  }
  const Range range =
      preset_lightness ? PresetRange(*preset_lightness) : LightnessRange(dark);
  return range.lower + saturation * (range.upper - range.lower);
}

PhiColor PhiThemePalette::SelectionColor(int index, bool dark) const {
  return ColorOf(
      HslColor(HueAt(index), color_saturation, SelectedLightness(dark)));
}

double PhiThemePalette::ResolvedOpacity(bool dark) const {
  const double alpha = 0.2 + 0.55 * opacity;
  const double underlay = std::min(alpha, 0.5) * (dark ? 0.35 : 1);
  return alpha + underlay * (1 - alpha);
}

int PhiThemePalette::ResolvedAlpha(bool dark) const {
  return static_cast<int>(std::lround(ResolvedOpacity(dark) * 255));
}

PhiRgba PhiThemePalette::ResolvedRgba(int index, bool dark) const {
  const PhiRgba rgb =
      HslColor(HueAt(index), color_saturation, SelectedLightness(dark));
  const double alpha = 0.2 + 0.55 * opacity;
  const double combined = ResolvedOpacity(dark);
  const double underlay = dark ? 0.0 : 1.0;
  const auto channel = [&](double value) {
    return (value * alpha + underlay * (combined - alpha)) / combined;
  };
  return {channel(rgb.r), channel(rgb.g), channel(rgb.b), combined};
}

PhiColor PhiThemePalette::ResolvedColor(int index, bool dark) const {
  return ColorOf(ResolvedRgba(index, dark));
}

PhiColor PhiThemePalette::Accent(bool dark) const {
  // Achromatic selections and centred handles use the default accent.
  if (!(color_saturation > kAccentSaturationFloor) || !(saturation > 0)) {
    return dark ? PhiRgb(0x1E, 0x70, 0x99) : PhiRgb(0x3A, 0xA4, 0xD5);
  }
  return PhiColorFromHsb({hue, dark ? 0.50 : 0.65, dark ? 0.85 : 0.60});
}

PhiThemePalette::Point PhiThemePalette::HandlePosition(int index) const {
  const double angle = HueAt(index) * 2 * kPi;
  const double radius = saturation * kFieldRadius;
  return {0.5 + std::cos(angle) * radius, 0.5 + std::sin(angle) * radius};
}

PhiThemePalette PhiThemePalette::MovingHandle(int index,
                                              Point point,
                                              bool snap_to_center) const {
  const double x = point.x - 0.5;
  const double y = point.y - 0.5;
  const double radius = std::hypot(x, y);
  // Colour sampling keeps the continuous mapping by leaving the snap off.
  if (snap_to_center && radius <= kCenterSnapRadius) {
    return SettingRadialPosition(0);
  }
  // Retain the hue at the neutral centre, where the angle is undefined.
  const double angle = WrappedHue(std::atan2(y, x) / (2 * kPi));
  const double moved_hue = radius < 0.0001 ? HueAt(index) : angle;
  PhiThemePalette palette = SettingRadialPosition(radius / kFieldRadius);
  palette.hue = WrappedHue(moved_hue - HueOffset(harmony, index));
  return palette;
}

PhiThemePalette PhiThemePalette::SettingHarmony(Harmony value) const {
  PhiThemePalette palette = *this;
  palette.harmony = value;
  return palette;
}

PhiThemePalette PhiThemePalette::SettingBrightness(double value) const {
  PhiThemePalette palette = *this;
  palette.brightness = Unit(value);
  return palette;
}

PhiThemePalette PhiThemePalette::SettingOpacity(double value) const {
  PhiThemePalette palette = *this;
  palette.opacity = Unit(value);
  return palette;
}

PhiThemePalette PhiThemePalette::SettingNoise(double value) const {
  PhiThemePalette palette = *this;
  palette.noise = Unit(value);
  return palette;
}

PhiThemePalette PhiThemePalette::SettingRadialPosition(double value) const {
  PhiThemePalette palette = *this;
  palette.saturation = Unit(value);
  palette.preserves_preset_lightness = false;
  return palette;
}

PhiThemePalette PhiThemePalette::RotatingHue(double delta) const {
  PhiThemePalette palette = *this;
  palette.hue = WrappedHue(hue + delta);
  return palette;
}

namespace {

struct Oklab {
  double l = 0;
  double a = 0;
  double b = 0;
};

Oklab OklabOf(PhiColor color) {
  const auto linear = [](int value) {
    const double c = value / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  };
  const double r = linear(PhiRed(color));
  const double g = linear(PhiGreen(color));
  const double b = linear(PhiBlue(color));
  const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g +
                             0.0514459929 * b);
  const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g +
                             0.1073969566 * b);
  const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g +
                             0.6299787005 * b);
  return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
          1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
          0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}

PhiColor ColorOfOklab(const Oklab& value) {
  const double l_root = value.l + 0.3963377774 * value.a + 0.2158037573 * value.b;
  const double m_root = value.l - 0.1055613458 * value.a - 0.0638541728 * value.b;
  const double s_root = value.l - 0.0894841775 * value.a - 1.2914855480 * value.b;
  const double l = l_root * l_root * l_root;
  const double m = m_root * m_root * m_root;
  const double s = s_root * s_root * s_root;
  const auto encoded = [](double c) {
    c = Unit(c);
    c = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
    return static_cast<int>(c * 255 + 0.5);
  };
  return PhiRgb(
      encoded(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s),
      encoded(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s),
      encoded(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s));
}

}  // namespace

PhiColor PhiOklabGradient(const std::array<PhiColor, 3>& colors,
                          int count,
                          double position) {
  count = std::min(count, 3);
  if (count <= 1) {
    return colors[0];
  }
  position = Unit(position);
  if (position <= 0) {
    return colors[0];
  }
  if (position >= 1) {
    return colors[static_cast<size_t>(count - 1)];
  }
  const Oklab first = OklabOf(colors[0]);
  const Oklab second = OklabOf(colors[1]);
  Oklab value;
  if (count >= 3) {
    const Oklab third = OklabOf(colors[2]);
    const double t = position * position;
    const double remaining = 1 - t;
    const double w0 = remaining * remaining;
    const double w1 = 2 * remaining * t;
    const double w2 = t * t;
    value = {first.l * w0 + second.l * w1 + third.l * w2,
             first.a * w0 + second.a * w1 + third.a * w2,
             first.b * w0 + second.b * w1 + third.b * w2};
  } else {
    value = {first.l + (second.l - first.l) * position,
             first.a + (second.a - first.a) * position,
             first.b + (second.b - first.b) * position};
  }
  return ColorOfOklab(value);
}

PhiColor PhiNavigationPaletteAt(const std::array<PhiColor, 3>& stops,
                                int count,
                                double position) {
  position = Unit(position);
  const auto mix = [](PhiColor a, PhiColor b, double weight) {
    const auto channel = [weight](int from, int to) {
      return static_cast<int>(std::lround(from + (to - from) * weight));
    };
    return PhiRgb(channel(PhiRed(a), PhiRed(b)),
                  channel(PhiGreen(a), PhiGreen(b)),
                  channel(PhiBlue(a), PhiBlue(b)));
  };
  PhiColor out = stops[0];
  if (count > 1) {
    // upperAccent: transparent at 0.48 from the bottom, full at the top.
    out = mix(out, stops[1], 0.72 * Unit((0.52 - position) / 0.52));
  }
  if (count > 2) {
    // lowerAccent: transparent at 0.62 from the bottom, full at the bottom.
    out = mix(out, stops[2], 0.56 * Unit((position - 0.38) / 0.62));
  }
  return out;
}

PhiGrain PhiGrainAt(int x, int y) {
  // The Mac's tile: a 128 × 128 LCG run, grey + alpha premultiplied, so a
  // pixel is white at its alpha when bit 23 is set and black otherwise.
  static const std::array<uint32_t, 128 * 128> tile = [] {
    std::array<uint32_t, 128 * 128> seeds = {};
    uint32_t seed = 1;
    for (uint32_t& value : seeds) {
      seed = seed * 1664525u + 1013904223u;
      value = seed;
    }
    return seeds;
  }();
  const uint32_t seed =
      tile[static_cast<size_t>(((y & 127) << 7) | (x & 127))];
  return {static_cast<int>(seed >> 24), (seed & 0x00800000u) != 0};
}

}  // namespace phi_client
