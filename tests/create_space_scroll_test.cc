// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#include "client/phi_create_space_scroll.h"
#include <cassert>

int main() {
  using phi_client::CreateSpaceScroll;
  using phi_client::ScrollCreateSpace;
  CreateSpaceScroll s;
  // Partial wheel messages accumulate; they do not disappear.
  s = ScrollCreateSpace(s, -60, 120, 90, 100, 300, true);
  assert(s.grid == 0 && s.form == 0 && s.wheel_remainder == -60);
  s = ScrollCreateSpace(s, -60, 120, 90, 100, 300, true);
  assert(s.grid == 90 && s.form == 0 && s.wheel_remainder == 0);
  // Only ten pixels remain in the grid; the remainder moves the form.
  s = ScrollCreateSpace(s, -120, 120, 90, 100, 300, true);
  assert(s.grid == 100 && s.form == 80);
  // Reverse direction drains the grid and then the surrounding form.
  s = ScrollCreateSpace(s, 240, 120, 90, 100, 300, true);
  assert(s.grid == 0 && s.form == 0);
  // Outside the grid, the outer form scrolls directly.
  s = ScrollCreateSpace(s, -120, 120, 90, 100, 300, false);
  assert(s.grid == 0 && s.form == 90);
  // Form and grid clamp at their bounds.
  s = ScrollCreateSpace(s, -1200, 120, 90, 100, 300, true);
  assert(s.grid == 100 && s.form == 300);
}
