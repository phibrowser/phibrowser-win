// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#include "client/phi_shell_layout.h"

#include <cassert>

int main() {
  using namespace phi_client;
  for (int dpi : {96, 120, 144, 168, 192}) {
    const auto px = [dpi](int dip) { return (dip * dpi + 48) / 96; };
    for (bool archive : {false, true}) {
      ShellLayoutInputs in;
      in.mode = PhiLayoutMode::kPerformance;
      in.client_width = 2400;
      in.client_height = 1500;
      in.dpi = dpi;
      in.sidebar_dip = 193;
      in.bottom_archive = archive;
      in.chat_button = true;
      in.chat_width_dip = 77;  // Japanese at 96 DPI on Windows.
      auto layout = ComputeShellLayout(in);
      assert(!layout.sidebar_downloads.empty() && !layout.feedback.empty());
      assert(layout.sidebar_downloads.right + px(4) <= layout.feedback.left);
      assert(layout.feedback.right + px(4) <= layout.chat.left);
      assert(layout.chat.right - layout.chat.left >= px(58));
      assert(layout.sidebar_archive.empty());

      in.sidebar_dip = 300;
      layout = ComputeShellLayout(in);
      assert(layout.chat.right - layout.chat.left == px(77));
      assert(layout.sidebar_archive.empty() == !archive);

      in.sidebar_dip = 193;
      in.bottom_feedback = false;
      layout = ComputeShellLayout(in);
      assert(layout.chat.right - layout.chat.left == px(77));
    }
  }
}
