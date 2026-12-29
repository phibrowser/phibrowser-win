// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/profiles_view.h"

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

ProfilesView FromSnapshot(const host_v1::ProfilesSnapshot& snapshot) {
  ProfilesView view;
  view.profiles.reserve(snapshot.profiles.size());
  for (const host_v1::ProfileRow& row : snapshot.profiles) {
    view.profiles.push_back(
        {row.id, row.display_name, row.available, row.device_only});
  }
  return view;
}

}  // namespace phi_datacore::model
