// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_text_size.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace phi_client {
namespace text_size {

namespace {
std::atomic<int> g_title{kDefault};
}  // namespace

int Title() {
  return g_title.load(std::memory_order_relaxed);
}

void Set(int size) {
  g_title.store(std::clamp(size, kMin, kMax), std::memory_order_relaxed);
}

int Scale(int base) {
  return static_cast<int>(
      std::lround(static_cast<double>(base) * Title() / kDefault));
}

int RowGrowth() {
  // A line of text is about 1.25 times its font size tall; the growth is
  // that difference against the default size, rounded up to an even number
  // of dip so a row's content stays centred on a 1x display.
  const double growth = (Title() - kDefault) * 1.25;
  return static_cast<int>(std::ceil(growth / 2.0)) * 2;
}

}  // namespace text_size
}  // namespace phi_client
