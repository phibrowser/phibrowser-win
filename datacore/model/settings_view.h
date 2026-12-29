// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_SETTINGS_VIEW_H_
#define DATACORE_MODEL_SETTINGS_VIEW_H_

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// One ordinary setting (phi_host.proto SettingRow). An absent value: the
// account holds one this version does not accept; the host keeps what it
// shows.
struct SettingView {
  host_v1::SettingKey key = host_v1::SettingKey::kUnspecified;
  std::variant<std::monostate, bool, std::string, int64_t> value;

  bool operator==(const SettingView&) const = default;
};

// The SETTINGS family in key order; empty for a store without first rows.
// Nothing reads it yet.
struct SettingsView {
  std::vector<SettingView> settings;

  bool operator==(const SettingsView&) const = default;
};

SettingsView FromSnapshot(const host_v1::SettingsSnapshot& snapshot);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_SETTINGS_VIEW_H_
