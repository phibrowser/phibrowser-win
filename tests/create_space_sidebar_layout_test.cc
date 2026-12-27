// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#include "client/phi_shell_layout.h"

#include <cassert>

int main() {
  using namespace phi_client;
  for (const auto mode : {PhiLayoutMode::kBalanced, PhiLayoutMode::kPerformance}) {
    for (bool bottom : {false, true}) {
      for (int dpi : {96, 144, 192}) {
        ShellLayoutInputs in;
        in.mode = mode;
        in.client_width = 1484;
        in.client_height = 900;
        in.sidebar_dip = 240;
        in.dpi = dpi;
        in.spaces_switch = true;
        in.spaces_bottom = bottom;
        const ShellLayout layout = ComputeShellLayout(in);
        const auto form = CreateSpaceSidebarRect(layout.sidebar, layout.favorites.top);
        assert(!form.empty());
        assert(form.left == layout.sidebar.left);
        assert(form.right == layout.sidebar.right);
        assert(form.bottom == layout.sidebar.bottom);
        assert(form.top == layout.favorites.top);
        assert(form.right <= layout.content.left);
        if (mode == PhiLayoutMode::kPerformance) {
          assert(form.top >= layout.url_field.bottom);
        }
      }
    }
  }
  assert(CreateSpaceSidebarRect({}, 100).empty());
  const SidebarRect sidebar = {0, 10, 240, 400};
  assert(CreateSpaceSidebarRect(sidebar, 500).empty());
  assert(CreateSpaceSidebarRect(sidebar, 0).top == 10);
}
