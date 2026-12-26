// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_LINKED_PACKAGE_H_
#define PHI_DATA_CORE_LINKED_PACKAGE_H_
#include "client/phi_data_core_browser_session.h"
namespace phi_client::data_core {
bool LinkedCorePackageCompatible();
std::shared_ptr<BrowserHost::PreparedUpgrade> PrepareLinkedBrowserUpgrade(
    const BrowserHost::Upgrade& upgrade);
// Resolves only symbols linked from the build-verified static candidate.
// No package means no factory. The factory still enforces upgrade validation.
std::optional<SessionBinding::Factory> LinkedBrowserRuntimeFactory(
    BrowserHost::EffectHandler effects,BrowserHost::Upgrade upgrade);
}
#endif
