// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_NATIVE_MUTATIONS_H_
#define PHI_DATA_CORE_NATIVE_MUTATIONS_H_
#include "client/phi_data_core_runtime.h"
namespace phi_client::data_core {
// ABI 24 JSON transport. Operation IDs and physical incarnations are encoded
// losslessly; the token remains client-owned and never comes from JSON.
std::optional<std::string> NativeProfileRequest(const host::Effect& effect,
    const std::string& account, const std::string& store);
host::EffectCompletion NativeProfileAnswer(const host::Effect& effect,
    const std::string& json);
}
#endif
