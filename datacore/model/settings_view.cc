// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/settings_view.h"

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

SettingsView FromSnapshot(const host_v1::SettingsSnapshot& snapshot) {
  SettingsView view;
  view.settings.reserve(snapshot.settings.size());
  for (const host_v1::SettingRow& row : snapshot.settings) {
    view.settings.push_back({row.key, row.value});
  }
  return view;
}

}  // namespace phi_datacore::model
