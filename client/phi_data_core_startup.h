// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_STARTUP_H_
#define PHI_DATA_CORE_STARTUP_H_
#include "client/phi_data_core_browser_host.h"
namespace phi_client::data_core {
// Read-only pre-profile discovery. Never refreshes credentials, creates an
// account directory, quarantines input or guesses a subject from a folder name.
// Missing/unreadable identity, guest/onboarding and unsupported layouts refuse.
std::optional<BrowserHost::Upgrade> DiscoverSignedInUpgrade(const std::wstring& user_data);
// Explicit pre-Chrome recovery dispatch. Produces two verified envelopes at
// <prefix>-current and <prefix>-previous. The latter stays under the durable
// rejoin hold. This is preparation, never a launch or an online authorization.
// Read-only prompt eligibility. Recovery must revalidate under both leases.
bool CanOfferOfflineRecovery(const std::wstring& root);
enum class RollbackPreparation { kBlocked, kPreparedHeld };
RollbackPreparation PrepareProductionRollback(const std::wstring& user_data,
                                             const std::wstring& prefix,
                                             bool offline_snapshot = false,
                                             bool local_edits = false,
                                             bool isolated_account = false);
// A clean pre-core guest writer must exit before a verified import.
bool GuestWriterActive();
StartupStore PrepareProductionStartup(const std::wstring& user_data);
std::optional<BrowserHost::Upgrade> TakeProductionUpgrade(const std::wstring& user_data);
}
#endif
