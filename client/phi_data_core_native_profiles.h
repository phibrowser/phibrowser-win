// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_NATIVE_PROFILES_H_
#define PHI_DATA_CORE_NATIVE_PROFILES_H_
#include "client/phi_data_core_runtime.h"
namespace phi_client::data_core {
// Runs on the browser UI thread with one freshly observed native inventory.
// Missing/malformed inventory is unavailable, never proof of an empty account.
// Uses the same Windows ordinal case comparison as PhiProfileService.
host::EffectCompletion NativeProfileQuery(const host::Effect& effect,
    const std::optional<std::vector<host::NativeProfile>>& inventory,
    const std::string& reserved_agent_name);
}
#endif
