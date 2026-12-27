// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#ifndef PHIBROWSER_WIN_CLIENT_PHI_CREATE_SPACE_SCROLL_H_
#define PHIBROWSER_WIN_CLIENT_PHI_CREATE_SPACE_SCROLL_H_

#include <algorithm>

namespace phi_client {

struct CreateSpaceScroll {
  int grid = 0;
  int form = 0;
  int wheel_remainder = 0;
};

// Accumulate high-resolution wheel deltas. A grid under the pointer consumes
// movement first; any movement past its end goes to the surrounding form.
inline CreateSpaceScroll ScrollCreateSpace(CreateSpaceScroll state,
                                           int delta,
                                           int wheel_delta,
                                           int pixels_per_notch,
                                           int grid_max,
                                           int form_max,
                                           bool over_grid) {
  if (wheel_delta <= 0 || pixels_per_notch <= 0) return state;
  state.grid = std::clamp(state.grid, 0, std::max(0, grid_max));
  state.form = std::clamp(state.form, 0, std::max(0, form_max));
  const int accumulated = state.wheel_remainder + delta;
  const int notches = accumulated / wheel_delta;
  state.wheel_remainder = accumulated % wheel_delta;
  int movement = -notches * pixels_per_notch;
  if (over_grid) {
    const int next = std::clamp(state.grid + movement, 0, std::max(0, grid_max));
    movement -= next - state.grid;
    state.grid = next;
  }
  state.form = std::clamp(state.form + movement, 0, std::max(0, form_max));
  return state;
}

}  // namespace phi_client
#endif  // PHIBROWSER_WIN_CLIENT_PHI_CREATE_SPACE_SCROLL_H_
