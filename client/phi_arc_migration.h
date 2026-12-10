// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_H_

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_browser_import.h"
#include "client/phi_tab_store.h"

// "Migrate from Arc…" (PHI-2342): the Mac's Migrate from Another Browser
// wizard (BrowserMigrationPlanner / BrowserMigrationRunner) for its one
// source that exists on Windows, Arc for Windows. One step: the user
// confirms a summary, and Phi creates
//
//   * one new Phi profile per Arc profile that has Spaces (named after the
//     Arc profile, de-duplicated with " 2", " 3"… like the Mac);
//   * one Phi Space per Arc Space, bound to that profile, with Arc's name,
//     the Phi icon or emoji standing for Arc's icon, and the built-in theme
//     nearest Arc's colour;
//   * each Space's pinned tree (folders and two-page splits kept) as the
//     new Space's bookmarks, the way the Mac maps Arc's pins;
//   * each profile's Arc Favorites as Phi pinned tabs, fanned out by the
//     pinned-tab scope (per Space: every new Space of the profile gets a
//     copy; per profile / app: once, through the profile's first Space).
//
//   * each profile's history, cookies and extensions, through the same
//     Chromium importer Import from another browser ▸ Arc runs. That
//     importer writes into a browser window's profile and a new profile has
//     none, so the run opens the profile's first new Space in a window behind
//     the user's and imports into it. The window then STAYS: the importer
//     reports done while the profile is still writing (cookies land through
//     the network service, extensions install from the Web Store afterwards),
//     and closing a new profile's only window shuts the profile down and
//     cuts that off. It is the profile's first Space, ready to use.
//
// It only ever creates: nothing the user already has is changed or
// matched. The run is best effort and serial, never rolled back; the
// report says what could not be created or imported. A second run creates
// a second set, so the coordinator warns first when Arc was migrated
// before (phi_coordinator_arc_migration.cc).

namespace phi_client {

class PhiTabStore;

// What a run will create, built before anything is written.
struct PhiArcMigrationPlan {
  struct Profile {
    std::string source_directory;  // Arc's "Default", "Profile 1"…
    std::string source_name;       // Arc's own name for it.
    std::string display_name;      // The new Phi profile's name.
    std::vector<PhiArcSpace> spaces;
    // The profile's Arc Favorites, landed as pinned tabs.
    std::vector<PhiImportBookmark> favorites;
  };
  std::vector<Profile> profiles;  // Arc's sidebar order.
  int space_count = 0;
  int bookmark_count = 0;
  int favorite_count = 0;
  // Spaces whose Arc profile could not be read: they go with Arc's Default
  // profile, as the Mac binds them to Default.
  int unknown_profile_spaces = 0;
  std::string unknown_profile_target;  // That profile's display name.
  // Favorites of an Arc profile that has no Spaces: nowhere to land. The
  // confirmation names those profiles (the Mac greys them in its preview).
  int favorites_left_behind = 0;
  std::vector<std::string> left_behind_profiles;
};

// Builds the plan. `arc_profiles` is Arc's Local State (names by
// directory); `taken_names` every Phi profile name already in use.
PhiArcMigrationPlan PhiPlanArcMigration(
    const PhiArcSidebar& sidebar,
    const std::vector<PhiChromiumProfile>& arc_profiles,
    const std::vector<std::string>& taken_names);

// The preview's choice (the Mac's BrowserMigrationSelection): the Arc
// Spaces to migrate, by id. A profile goes when any of its Spaces does.
struct PhiArcMigrationSelection {
  std::set<std::string> ticked_space_ids;
  // How much of each Arc profile's history comes over: the most recent N
  // rows, 0 = all (PHI-2374).
  int history_limit = kPhiDefaultHistoryImportLimit;
};

// Every Space ticked: today's migration.
PhiArcMigrationSelection PhiArcSelectAll(const PhiArcSidebar& sidebar);

// A Profile row's box, derived from its Spaces: all, some or none.
enum class PhiArcTick { kOn, kMixed, kOff };

// One Arc profile in the preview, in the plan's order; profiles that have
// Favorites but no Space come last with `no_spaces` (nothing to tick).
struct PhiArcPreviewRow {
  struct Space {
    std::string id;
    std::string title;
    std::string icon_emoji;
    std::string icon_name;
    std::string color_hex;
    bool ticked = false;
    // Arc's record of its profile is unreadable: it follows Default's
    // other Spaces and cannot be ticked on its own (as on the Mac).
    bool default_bound = false;
  };
  std::string profile_directory;
  // The new profile's name while ticked, Arc's own name when not.
  std::string display_name;
  bool no_spaces = false;
  PhiArcTick tick = PhiArcTick::kOff;
  std::vector<Space> spaces;
};
std::vector<PhiArcPreviewRow> PhiArcPreviewRows(
    const PhiArcSidebar& sidebar,
    const std::vector<PhiChromiumProfile>& arc_profiles,
    const std::vector<std::string>& taken_names,
    const PhiArcMigrationSelection& selection);

// Ticks or clears every Space of a profile ("Default" holds the Spaces
// whose profile is unreadable).
PhiArcMigrationSelection PhiArcSetProfile(PhiArcMigrationSelection selection,
                                          const PhiArcSidebar& sidebar,
                                          const std::string& profile_directory,
                                          bool ticked);
// Ticks or clears one Space; does nothing for a default-bound Space.
PhiArcMigrationSelection PhiArcSetSpace(PhiArcMigrationSelection selection,
                                        const PhiArcSidebar& sidebar,
                                        const std::string& space_id,
                                        bool ticked);
// Drops the ids `sidebar` no longer has (Arc changed since the preview).
PhiArcMigrationSelection PhiArcKeepPresent(PhiArcMigrationSelection selection,
                                           const PhiArcSidebar& sidebar);

// The plan for the ticked Spaces only. Profiles with none are left out
// silently; Favorites of a profile with no Space at all stay "left behind".
PhiArcMigrationPlan PhiPlanArcMigration(
    const PhiArcSidebar& sidebar,
    const std::vector<PhiChromiumProfile>& arc_profiles,
    const std::vector<std::string>& taken_names,
    const PhiArcMigrationSelection& selection);

// The Phi icon storage value ("emoji:<id>" / "phi:<id>") standing for an
// Arc Space's icon (the Mac's BrowserMigrationSpaceIconResolver), or empty
// when Phi has nothing for it (the caller picks the default).
std::string PhiArcSpaceIconStorage(const PhiArcSpace& space);
// The built-in theme nearest the Space's Arc colour, or empty when Arc
// recorded none (the Space then follows the app-wide theme).
std::string PhiArcSpaceThemeId(const PhiArcSpace& space);

// The run: profiles one at a time (creation is asynchronous). For each:
// the profile, its Spaces, bookmarks and pinned tabs, then its browser
// data through a window opened for it on its first new Space.
class PhiArcMigration {
 public:
  enum class DataOutcome {
    kNotAttempted,  // No Space was created to open a window on.
    kImported,
    kFailed,
  };
  struct SpaceOutcome {
    std::string title;
    std::string source_id;  // The Arc Space it was made from.
    std::string space_id;  // Empty when it was not created.
    int bookmarks_in_source = 0;
    int bookmarks_saved = 0;
  };
  struct ProfileOutcome {
    std::string display_name;
    std::string profile_id;  // Empty when it was not created.
    int pins_in_source = 0;
    int pins_added = 0;
    DataOutcome data = DataOutcome::kNotAttempted;
    std::vector<SpaceOutcome> spaces;
  };
  struct Report {
    std::vector<ProfileOutcome> profiles;
    int favorites_left_behind = 0;
    int profiles_created = 0;
    int spaces_created = 0;
    // Things that need the user's attention (the Mac's problem count).
    int problems = 0;
    std::string first_space_id;
    std::string first_space_title;
  };
  // Where the run is, for the progress shown while it goes.
  struct Progress {
    enum class Stage { kCreating, kImporting };
    Stage stage = Stage::kCreating;
    std::string profile_name;
    int index = 0;  // 1-based.
    int count = 0;
  };

  // Every call that starts asynchronous work answers later through the
  // matching On… method, never from inside the call itself (the host posts
  // the answer), so the run never re-enters itself.
  class Host {
   public:
    virtual ~Host() = default;
    // Asks for a profile named `display_name`; answered by
    // OnProfileCreated (an empty id on failure or timeout).
    virtual void ArcMigrationRequestProfile(const std::string& display_name) = 0;
    // Creates a Space bound to `profile_id`; its id, or empty on failure.
    // `icon` empty = the default; `theme_id` empty = follow the app theme.
    virtual std::string ArcMigrationCreateSpace(const std::string& name,
                                                const std::string& profile_id,
                                                const std::string& icon,
                                                const std::string& theme_id) = 0;
    virtual PhiTabStore& ArcMigrationTabStore() = 0;
    // Opens `space_id` (bound to `profile_id`) in a background window;
    // answered by OnWindowReady (0 when no window came).
    virtual void ArcMigrationOpenWindow(const std::string& profile_id,
                                        const std::string& space_id) = 0;
    // Imports Arc's history, cookies and extensions from Arc's profile
    // `source_directory` into `window_id`'s profile; answered by
    // OnDataImported.
    virtual void ArcMigrationImportData(int64_t window_id,
                                        const std::string& profile_id,
                                        const std::string& space_id,
                                        const std::string& source_directory) = 0;
    // The window ArcMigrationOpenWindow opened, once its import is done: it
    // stays open (see above); the host only settles it.
    virtual void ArcMigrationSettleWindow(int64_t window_id) = 0;
    virtual void ArcMigrationProgress(const Progress& progress) = 0;
    // The run ended; the migration is idle again when this is called.
    virtual void ArcMigrationFinished(Report report) = 0;
  };

  explicit PhiArcMigration(Host& host);
  ~PhiArcMigration();

  PhiArcMigration(const PhiArcMigration&) = delete;
  PhiArcMigration& operator=(const PhiArcMigration&) = delete;

  // False when a run is already going or the plan has nothing to create.
  bool Start(PhiArcMigrationPlan plan);
  bool running() const { return stage_ != Stage::kIdle; }
  // The answers. Each is ignored unless the run is waiting for it.
  void OnProfileCreated(const std::string& display_name,
                        const std::string& profile_id);
  void OnWindowReady(const std::string& space_id, int64_t window_id);
  void OnDataImported(bool success);
  // The Space whose window the run is waiting for, or empty.
  const std::string& awaited_window_space() const {
    return stage_ == Stage::kAwaitingWindow ? data_space_ : empty_;
  }

 private:
  enum class Stage {
    kIdle,
    kAwaitingProfile,
    kAwaitingWindow,
    kAwaitingImport,
  };
  void RequestNext();
  void BuildProfile(const PhiArcMigrationPlan::Profile& planned,
                    ProfileOutcome* outcome);
  // The profile is done: record it, move on.
  void FinishProfile();
  void Finish();

  RAW_PTR_EXCLUSION Host& host_;
  Stage stage_ = Stage::kIdle;
  // The pinned-tab scope the whole run lands Favorites by, read once at
  // Start; Settings also locks the scope while a run goes (the Mac's
  // SpacesSettingsView), so profiles migrated minutes apart agree.
  PhiPinScope pin_scope_ = PhiPinScope::kProfile;
  PhiArcMigrationPlan plan_;
  size_t next_ = 0;  // The profile in hand is plan_.profiles[next_ - 1].
  ProfileOutcome current_;
  std::string data_space_;  // The Space the data window shows.
  int64_t data_window_ = 0;
  Report report_;
  const std::string empty_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_H_
