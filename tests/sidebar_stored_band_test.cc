// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

// Host-side regression: g++ -std=c++17 -I. -Iclient
// tests/sidebar_stored_band_test.cc client/phi_sidebar_layout.cc -o /tmp/sidebar-band-test
#include "client/phi_sidebar_layout.h"

#include <cassert>

int main() {
  using namespace phi_client;
  const SidebarRect row = {10, 20, 90, 60};
  const SidebarRect empty = {0, 30, 100, 30};
  assert(ClipStoredBand(row, empty, false).empty());
  assert(ClipStoredBand(row, empty, true) == row);
  const SidebarRect inverted = {0, 40, 100, 30};
  assert(ClipStoredBand(row, inverted, false).empty());
  const SidebarRect viewport = {0, 30, 100, 50};
  const SidebarRect expected = {10, 30, 90, 50};
  assert(ClipStoredBand(row, viewport, false) == expected);
  const SidebarRect outside = {0, 70, 100, 100};
  assert(ClipStoredBand(row, outside, false).empty());
}
