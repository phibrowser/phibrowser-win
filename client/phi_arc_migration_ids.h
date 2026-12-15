// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_IDS_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_IDS_H_

#include <string>
#include <string_view>

#include "client/phi_tab_store.h"

namespace phi_client {

// The ids "Migrate from Arc…" gives what it creates, fixed before it writes:
// a name-based uuid (SHA-1, version 5, uppercase like the store's own) of
// where the object lands and of the Arc item it comes from. The same Arc
// item landing in the same place gets the same id on every run, so a rerun
// or a resume after Phi was closed mid-way finds it instead of adding a
// second copy.
std::string PhiArcTargetGuid(std::string_view scope_key,
                             std::string_view arc_id);

// The scope keys. A Space: under its Phi profile. A bookmark: under its
// Space. A pin: under its pinned-tab collection (the Space, the profile or
// the app, by scope) and the Arc profile its Favorites come from; `pane_b`
// for the second row of a split pin.
std::string PhiArcSpaceScope(const std::string& profile_id);
std::string PhiArcBookmarkScope(const std::string& space_id);
std::string PhiArcPinScope(PhiPinScope scope,
                           const std::string& profile_id,
                           const std::string& space_id,
                           const std::string& arc_profile_directory,
                           bool pane_b);

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_IDS_H_
