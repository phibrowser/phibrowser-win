// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_shell_layout.h"

#include <cassert>

int main() {
  using phi_client::PhiLayoutMode;
  using phi_client::ShellBandOnShell;
  for (const auto mode : {PhiLayoutMode::kPerformance,
                          PhiLayoutMode::kBalanced}) {
    assert(ShellBandOnShell(mode, false, false));
    assert(!ShellBandOnShell(mode, true, false));
    assert(ShellBandOnShell(mode, true, true));
  }
  // A collapsed sidebar survives Performance -> Balanced -> Comfortable;
  // it must not hide the horizontal strip or its input in the final mode.
  assert(ShellBandOnShell(PhiLayoutMode::kComfortable, true, false));
  assert(ShellBandOnShell(PhiLayoutMode::kComfortable, false, false));
}
