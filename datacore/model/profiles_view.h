// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_PROFILES_VIEW_H_
#define DATACORE_MODEL_PROFILES_VIEW_H_

#include <optional>
#include <string>
#include <vector>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// One Profile row (phi_host.proto ProfileRow).
struct ProfileView {
  std::string id;
  std::optional<std::string> display_name;
  bool available = false;
  bool device_only = false;

  bool operator==(const ProfileView&) const = default;
};

// The PROFILES family in local ID order.
struct ProfilesView {
  std::vector<ProfileView> profiles;

  bool operator==(const ProfilesView&) const = default;
};

ProfilesView FromSnapshot(const host_v1::ProfilesSnapshot& snapshot);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_PROFILES_VIEW_H_
