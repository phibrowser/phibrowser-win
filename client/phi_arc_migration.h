// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_H_

#include <cstdint>
#include <functional>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_arc_migration_journal.h"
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

// The plan's counts once an earlier run's journal and what exists now are
// taken into account, as the run will find them: what it creates, and the
// Spaces already migrated (still there, or removed by the user since and
// not made again).
struct PhiArcJournalCounts {
  int profiles_new = 0;
  int spaces_new = 0;
  int spaces_already = 0;
};
// Whether the profile `recorded` names is now another one: Chromium handed
// its id to another profile after losing the one an earlier run made. It
// has another name (`name`) than the one asked for, and Spaces bound to it
// (`spaces`, sync-hidden ones too), none of them one this migration makes
// or made for it (derived from `arc_spaces`, the Arc Space ids planned, or
// from the journal, or recorded there). A user who renamed that profile and
// replaced all its Spaces looks the same: it is left alone too, and the
// report says so. A profile with no Space at all is taken as ours.
// The Arc Space ids of `planned`.
std::set<std::string> PhiArcSpaceIds(
    const PhiArcMigrationPlan::Profile& planned);
bool PhiArcLooksReassigned(const std::set<std::string>& arc_spaces,
                           const PhiArcJournalProfile& recorded,
                           const std::string& name,
                           const std::vector<std::string>& spaces);

PhiArcJournalCounts PhiArcCountAgainstJournal(
    const PhiArcMigrationPlan& plan,
    const PhiArcJournal& journal,
    const std::map<std::string, std::string>& existing_profiles,
    const std::set<std::string>& existing_spaces,
    const std::map<std::string, std::vector<std::string>>& profile_spaces);

// Profiles an earlier run made that Chromium no longer lists: lost when Phi
// closed before Chromium saved them, or deleted since. One nothing in Phi
// names any more (Phi deletes what a profile Chromium does not list leaves
// behind, at startup) is forgotten from `journal`, so its Arc profile is
// migrated again as a new one. One something still names is returned as
// lost: nothing is written to it, and Chromium may hand its id to the next
// profile created. `all_profiles` empty (the list could not be read) makes
// every recorded profile not in it lost.
std::set<std::string> PhiArcForgetGoneProfiles(
    PhiArcJournal* journal,
    const std::set<std::string>& all_profiles,
    const std::function<bool(const std::string&)>& has_data);

// The Phi icon storage value ("emoji:<id>" / "phi:<id>") standing for an
// Arc Space's icon (the Mac's BrowserMigrationSpaceIconResolver), or empty
// when Phi has nothing for it (the caller picks the default).
std::string PhiArcSpaceIconStorage(const PhiArcSpace& space);
// The built-in theme nearest the Space's Arc colour, or empty when Arc
// recorded none (the Space then follows the app-wide theme).
std::string PhiArcSpaceThemeId(const PhiArcSpace& space);

// Seconds since 1970, the clock PhiArcJournalProfile::history_at uses.
double PhiArcNowSeconds();
// How long after the importer's done a profile's history is taken to be on
// disk, Phi having stayed up: Chromium commits history at most 10 s after
// a write (HistoryBackend's kCommitIntervalSeconds), with a margin.
inline constexpr double kPhiArcHistorySettleSeconds = 15;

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
    std::string space_id;  // Empty when it was not created nor found.
    int bookmarks_in_source = 0;
    int bookmarks_saved = 0;   // Added by this run.
    int bookmarks_failed = 0;  // Could not be written.
    bool removed_since = false;  // Migrated before, removed by the user.
  };
  struct ProfileOutcome {
    std::string display_name;
    std::string profile_id;  // Empty when it was not created nor found.
    int pins_in_source = 0;
    int pins_added = 0;
    int pins_failed = 0;
    DataOutcome data = DataOutcome::kNotAttempted;
    // Arc was running and its cookie store locked: the rest came over, the
    // cookies did not (PHI-2466).
    bool cookies_skipped = false;
    // A run stopped after asking for this profile, and which Phi profile
    // it made cannot be told for sure: nothing was written to any.
    bool unresolved = false;
    // The profile an earlier run made is no longer listed by Chromium, but
    // its Spaces or pins remain. Nothing was written to it.
    bool lost = false;
    // The recorded profile id now names another profile
    // (PhiArcLooksReassigned).
    // Nothing was written to it.
    bool reassigned = false;
    std::vector<SpaceOutcome> spaces;
  };
  struct Report {
    std::vector<ProfileOutcome> profiles;
    int favorites_left_behind = 0;
    int profiles_created = 0;
    int spaces_created = 0;
    // A rerun: what an earlier run already landed (profiles and Spaces
    // reused, bookmarks and pinned tabs found), and what the user removed
    // since and is not brought back.
    int profiles_reused = 0;
    int spaces_reused = 0;
    int already_present = 0;
    int removed_since = 0;
    // Pinned tabs not landed: the pinned-tab scope is not the one an
    // earlier run used, and landing again would copy them a second time.
    bool pin_scope_changed = false;
    // The journal could not be written: the run stopped there.
    bool journal_failed = false;
    // Things that need the user's attention (the Mac's problem count).
    int problems = 0;
    std::string first_space_id;
    std::string first_space_title;
    // Arc profiles (directories) whose history this run imported less than
    // kPhiArcHistorySettleSeconds before it ended: once Phi has stayed up
    // that long, the host records them as on disk (PHI-2465).
    std::vector<std::string> history_unsettled;
  };
  // What a profile's history holds from before an import was asked for.
  enum class HistoryProbe {
    kEmpty,    // Nothing: the import never reached disk, or never ran.
    kFound,
    kUnknown,  // The history could not be read.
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
    // The current account's profiles a migration may write to (agent
    // profiles left out): id and display name.
    virtual std::vector<std::pair<std::string, std::string>>
    ArcMigrationProfiles() = 0;
    // Creates a Space with id `space_id`, bound to `profile_id`; true once
    // the store holds it. `icon` empty = the default; `theme_id` empty =
    // follow the app theme.
    virtual bool ArcMigrationCreateSpace(const std::string& space_id,
                                         const std::string& name,
                                         const std::string& profile_id,
                                         const std::string& icon,
                                         const std::string& theme_id) = 0;
    // Whether `space_id` exists in the current account, bound to
    // `profile_id`.
    virtual bool ArcMigrationHasSpace(const std::string& space_id,
                                      const std::string& profile_id) = 0;
    // The Space ids bound to `profile_id`, sync-hidden ones included.
    virtual std::vector<std::string> ArcMigrationSpacesOf(
        const std::string& profile_id) = 0;
    // Every profile Chromium lists, agent profiles included; empty when the
    // list cannot be read.
    virtual std::set<std::string> ArcMigrationAllProfileIds() = 0;
    // Whether a Space (sync-hidden ones too) or a profile-wide pin is still
    // bound to `profile_id`: what Phi's startup cleanup of a profile
    // Chromium does not list removes, or keeps when the account has sync
    // state.
    virtual bool ArcMigrationProfileHasData(const std::string& profile_id) = 0;
    // Whether Chromium has `profile_id` on disk (Local State): one it has not
    // saved yet is lost if Phi is closed now.
    virtual bool ArcMigrationProfilePersisted(const std::string& profile_id) = 0;
    // Waits until ArcMigrationProfilePersisted; answered by
    // OnProfilePersisted (false after a timeout).
    virtual void ArcMigrationAwaitPersisted(const std::string& profile_id) = 0;
    // Queues the journal's write, off the UI thread; answered by
    // OnJournalSaved(seq) once it is on disk. False (the user switched to
    // another account since Start, or nowhere to write) stops the run, as
    // does a write that fails.
    virtual bool ArcMigrationSaveJournal(const PhiArcJournal& journal,
                                         uint64_t seq) = 0;
    virtual PhiTabStore& ArcMigrationTabStore() = 0;
    // Opens `space_id` (bound to `profile_id`) in a background window;
    // answered by OnWindowReady (0 when no window came).
    virtual void ArcMigrationOpenWindow(const std::string& profile_id,
                                        const std::string& space_id) = 0;
    // Imports Arc's history (unless `with_history` is false), and its
    // cookies and extensions (unless `with_rest` is false), from Arc's
    // profile `source_directory` into `window_id`'s profile; answered by
    // OnDataImported.
    virtual void ArcMigrationImportData(int64_t window_id,
                                        const std::string& profile_id,
                                        const std::string& space_id,
                                        const std::string& source_directory,
                                        bool with_history,
                                        bool with_rest) = 0;
    // Whether `profile_id` (loaded: its data window is open) has a history
    // visit older than `before` (seconds since 1970); answered by
    // OnHistoryProbed.
    virtual void ArcMigrationProbeHistory(const std::string& profile_id,
                                          double before) = 0;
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
  // `journal` is what earlier runs recorded for this account (empty for
  // none): what they landed is found again instead of copied twice.
  bool Start(PhiArcMigrationPlan plan, PhiArcJournal journal);
  bool running() const { return stage_ != Stage::kIdle; }
  // The answers. Each is ignored unless the run is waiting for it.
  void OnProfileCreated(const std::string& display_name,
                        const std::string& profile_id);
  void OnProfilePersisted(const std::string& profile_id, bool persisted);
  void OnWindowReady(const std::string& space_id, int64_t window_id);
  // `started` false: the import was refused before anything ran.
  void OnDataImported(bool success,
                      bool started = true,
                      bool cookies_skipped = false);
  void OnHistoryProbed(HistoryProbe probe);
  // The journal writes up to `seq` landed (`ok`) or one of them failed.
  void OnJournalSaved(uint64_t seq, bool ok);
  // The Space whose window the run is waiting for, or empty.
  const std::string& awaited_window_space() const {
    return stage_ == Stage::kAwaitingWindow ? data_space_ : empty_;
  }

 private:
  enum class Stage {
    kIdle,
    kAwaitingProfile,
    kAwaitingPersist,
    kAwaitingWindow,
    kAwaitingProbe,
    kAwaitingImport,
    kAwaitingJournal,
    kWorking,  // Between answers: landing, or about to ask.
  };
  void RequestNext();
  // The profile is known (created, found again, or adopted): land into it.
  void ContinueWithProfile(const std::string& profile_id);
  // The profiles that may be the one an interrupted run asked for;
  // `unsaved`: how many more would be, once Chromium has saved them.
  std::vector<std::string> RequestedProfileCandidates(
      const PhiArcMigrationPlan::Profile& planned,
      const PhiArcJournalProfile& recorded,
      int* unsaved);
  // Whether another Arc profile's record already names `profile_id`.
  bool ClaimedByAnother(const PhiArcMigrationPlan::Profile& planned,
                        const std::string& profile_id) const;
  // The profile's target is on disk: its Spaces, its pins, then its data.
  void LandProfile();
  // The Spaces landed into, in order.
  std::vector<std::string> LandSpaces(
      const PhiArcMigrationPlan::Profile& planned,
      ProfileOutcome* outcome);
  // Then `next`; the profile is finished instead when their scope can't
  // be recorded.
  void LandPins(const std::vector<std::string>& spaces,
                std::function<void()> next);
  void WritePins(const std::vector<std::string>& spaces);
  // The browser data, through a window on the profile's first Space.
  void StartData();
  // Records the import as asked for, then asks for it in data_window_.
  void RequestData(bool with_history, bool with_rest);
  // Queues the journal's write; false (and the run marked to stop) when it
  // can't be. Enough for what records a step already taken: a later run
  // finds that again on its own.
  bool SaveJournal();
  // For what records a step about to be taken: `next` runs once the
  // journal is on disk, and the profile in hand is finished instead when
  // it can't be written.
  void SaveJournalThen(std::function<void()> next);
  // `next` once every write queued so far has landed, `failed` instead
  // when one of them failed.
  void WhenJournalSaved(std::function<void()> next,
                        std::function<void()> failed);
  void JournalFailed();
  PhiArcJournalProfile& Recorded(const PhiArcMigrationPlan::Profile& planned) {
    return journal_.profiles[planned.source_directory];
  }
  // The profile is done: record it, move on.
  void FinishProfile();
  // Once every journal write has landed, so the next run reads them all.
  void Finish();
  void ReportFinished();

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
  // The journal's data state before this run requested the import.
  PhiArcJournalProfile::Data data_before_ = PhiArcJournalProfile::Data::kNone;
  double history_at_before_ = 0;
  // When this run saw each Arc profile's history import end (by directory),
  // until kPhiArcHistorySettleSeconds have passed and SaveJournal records
  // the history as on disk.
  std::map<std::string, double> history_done_at_;
  Report report_;
  PhiArcJournal journal_;
  uint64_t journal_posted_ = 0;  // The last write queued.
  uint64_t journal_saved_ = 0;   // The last write known on disk.
  std::function<void()> after_journal_;
  std::function<void()> journal_failed_;
  std::set<std::string> lost_ids_;  // See Start.
  std::string persist_id_;          // The profile kAwaitingPersist waits on.
  const std::string empty_;
};

// Bookmarks of one Arc Space landed into a Phi Space so that landing again
// adds only what is missing: each bookmark gets the id derived from its Arc
// item (PhiArcTargetGuid), one already there is left as it is, and one in
// `landed` (an earlier run's) that is gone was removed by the user and is
// not brought back. `newly_landed` receives every Arc id now in the Space.
struct PhiArcLandCounts {
  int added = 0;
  int present = 0;
  int removed = 0;
  int failed = 0;
};
PhiArcLandCounts PhiLandArcSpaceOnce(PhiTabStore& store,
                                     const std::string& profile_id,
                                     const std::string& space_id,
                                     const PhiArcSpace& space,
                                     const std::set<std::string>& landed,
                                     std::set<std::string>* newly_landed);

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_H_
