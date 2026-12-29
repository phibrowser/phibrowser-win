// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_BROWSER_SESSION_H_
#define PHI_DATA_CORE_BROWSER_SESSION_H_
#include "client/phi_data_core_session_binding.h"
#include "client/phi_data_core_browser_host.h"
#if defined(_WIN32)
namespace phi_client::data_core {
// Concrete Windows runtime factory. Construction alone grants no authority:
// BrowserHost::Start enforces the validation gate and upgrade protocol.
SessionBinding::Factory BrowserRuntimeFactory(CoreApi api,
    WindowsKernelBridge::Version version,WindowsKernelBridge::Import import,
    BrowserHost::EffectHandler effects,BrowserHost::Upgrade upgrade);
}
#endif
#endif
