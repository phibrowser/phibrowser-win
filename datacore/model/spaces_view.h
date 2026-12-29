// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_SPACES_VIEW_H_
#define DATACORE_MODEL_SPACES_VIEW_H_

#include <string>
#include <vector>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// One Space of the strip (phi_host.proto SpaceRow): what a reader shows and
// what a later write checks. Windows retains the complete appearance for
// its production palette editor; the compact fields remain Linux-compatible.
struct SpaceView {
  std::string id;
  std::string profile;
  std::string name;
  std::string color_hex;
  std::string icon_name;
  // False when the owning Profile is not available; the Space is listed all
  // the same.
  bool profile_available = false;
  // SpaceAppearance.theme; "" when the Space has no appearance or no theme.
  std::string theme;
  // Preserve all presentation fields, including the lossless palette payload.
  std::optional<host_v1::SpaceAppearance> appearance;

  bool operator==(const SpaceView&) const = default;
};

// The SPACES family: the visible strip in the core's order and the Space
// that holds the default role (SpacesSnapshot).
struct SpacesView {
  std::vector<SpaceView> spaces;
  std::string default_space;

  bool operator==(const SpacesView&) const = default;
};

SpacesView FromSnapshot(const host_v1::SpacesSnapshot& snapshot);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_SPACES_VIEW_H_
