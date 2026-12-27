// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

// Host-side regression: g++ -std=c++17 -I. -Iclient
// tests/sidebar_empty_viewport_test.cc client/phi_sidebar_layout.cc -o /tmp/sidebar-test
#include "client/phi_sidebar_layout.h"

#include <cassert>
#include <vector>

int main() {
  using namespace phi_client;
  std::vector<ListItem> rows(1);
  ListMetrics metrics;
  metrics.right = 100;
  metrics.row_height = 100;
  metrics.clip = true;
  metrics.viewport_top = 30;
  metrics.viewport_bottom = 20;
  const auto inverted = LayoutList(rows, metrics);
  assert(inverted.rects[0].empty());
  assert(!inverted.unclipped[0].empty());
  assert(inverted.scroll_max == 100);

  metrics.viewport_bottom = 30;
  const auto empty = LayoutList(rows, metrics);
  assert(empty.rects[0].empty());
  assert(empty.scroll_max == 100);

  metrics.viewport_top = 0;
  metrics.viewport_bottom = 60;
  const auto normal = LayoutList(rows, metrics);
  assert(!normal.rects[0].empty());
  assert(normal.scroll_max == 40);

  metrics.clip = false;
  metrics.viewport_bottom = -1;
  const auto unclipped = LayoutList(rows, metrics);
  assert(!unclipped.rects[0].empty());
  assert(unclipped.scroll_max == 0);
}
