// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/spaces_view.h"

#include <utility>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

SpacesView FromSnapshot(const host_v1::SpacesSnapshot& snapshot) {
  SpacesView view;
  view.default_space = snapshot.default_space;
  view.spaces.reserve(snapshot.spaces.size());
  for (const host_v1::SpaceRow& row : snapshot.spaces) {
    SpaceView space;
    space.id = row.id;
    space.profile = row.profile;
    space.name = row.name;
    space.color_hex = row.color_hex;
    space.icon_name = row.icon_name;
    space.profile_available = row.profile_available;
    space.appearance = row.appearance;
    if (row.appearance && row.appearance->theme) {
      space.theme = *row.appearance->theme;
    }
    view.spaces.push_back(std::move(space));
  }
  return view;
}

}  // namespace phi_datacore::model
