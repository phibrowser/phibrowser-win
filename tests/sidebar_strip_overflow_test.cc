// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_sidebar_layout.h"

#include <cassert>

int main() {
  using namespace phi_client;
  // At 96 DPI a 440px window with an 80px Space chip leaves 118px.
  // The overflow chevron takes 36, so a 100px active tab would vanish.
  for (int count : {1, 2, 8}) {
    for (int room = 92; room <= 400; ++room) {
      const auto widths = SolveStripWidths(count - 1, true, room, 180, 180,
                                           100, 56, room - 36);
      for (int active = 0; active < count; ++active) {
        std::vector<StripSpan> tabs(count, {0, widths.rest, 0});
        tabs[active].width = widths.active;
        const auto window = SolveStripWindow(tabs, 0, room, 36, 0, active);
        assert(window.first <= active && active < window.end);
        assert(widths.active >= 56);
        if (count == 1) assert(!window.overflow);
        if (count == 2 && room >= 156) assert(!window.overflow);
        if (room >= 136) assert(widths.active >= 100);
      }
    }
  }
}
