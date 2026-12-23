// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_TEXT_SIZE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_TEXT_SIZE_H_

namespace phi_client {
namespace text_size {

// The browser chrome's text size (the Mac's InterfaceTextSize, 4d49b673 and
// 72ea19b6): Settings ▸ Appearance ▸ Text size. The user picks the title
// font size, 13 to 20 pt; the sidebar's tab and bookmark rows, the address
// field and the other chrome text follow from it. Page zoom is separate.
// Fonts scale by size / 13 rounded to whole points (13 → 15 / 17 / 20 for
// 15 / 17 / 20; 11 → 12 / 14 / 17), and a text row grows by RowGrowth()
// dip, the title line's growth rounded up to an even value so content stays
// centred. Icons, buttons and widths keep their sizes; 13 is the layout
// shipped before the setting.
inline constexpr int kMin = 13;
inline constexpr int kMax = 20;
inline constexpr int kDefault = kMin;

// The current size, clamped to [kMin, kMax]. One value for the process: the
// preferences set it on load and on every change.
int Title();
void Set(int size);

// A base font size (in dip, at the default) scaled to the current setting.
int Scale(int base);

// How much taller than the default a one-line text row is, in dip.
int RowGrowth();

}  // namespace text_size
}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_TEXT_SIZE_H_
