// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_SESSION_RESTORE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_SESSION_RESTORE_H_

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_app_model.h"
#include "client/phi_ghost_spaces.h"
#include "client/phi_ids.h"

namespace phi_framework {
class PhiFramework;
}  // namespace phi_framework

namespace phi_client {

template <typename T>
class PhiStore;

// Lazy Space restore (docs/architecture-review.md §3.4, lane 1 §1.2 cluster
// 11): the saved window groups, the windows the last session parked, the
// cold-start plan, the reopen receipt and the last-active Space — one model,
// one file (PhiRestore.json).
//
// PHI-2444 (GitHub #39): the record is the Mac's, one entry per WINDOW
// GROUP (SpaceManager.SlotRestoreEntry), rebuilt from the live windows on
// every write (persistSlotsSnapshot) — never a per-Space "primary" row that
// outlives the window it named. A window closed by hand while another stays
// drops out of the next write; Exit and the last window's close freeze the
// record as the windows left it. Each group lands its own active Space at
// the next cold start and parks its other Space browsers behind it; a
// window switched to one of those Spaces materializes its OWN group's
// parked window (ParkedFor).
//
// Invariants (§3.4): deleting a Space erases its windows from the record and
// drops its parked windows on the session side too; parked windows no saved
// group claims are dropped once the restore settles, or the next unfiltered
// replay would bring them back as loose windows.
//
// The app phases are NOT this service's: it reports the milestones it
// reaches through Host and the coordinator owns the ladder.
class PhiSessionRestore {
 public:
  // One live user window, as the record keeps it.
  struct LiveGroup {
    SlotId slot;
    std::string active_space_id;
    std::vector<model::RememberedWindow> windows;  // This run's ids.
  };

  class Host {
   public:
    virtual ~Host() = default;
    // The Space the user is looking at RIGHT NOW, from the live user
    // windows, or empty when none is up (a cold start).
    virtual std::string ActiveSpaceOfLiveWindow() const = 0;
    // The Space holding the default role — what a fresh shell opens with.
    virtual std::string DefaultSpaceId() const = 0;
    // Whether the Space list still holds `space_id` (an id remembered from
    // the last run may have been deleted since).
    virtual bool HasSpace(const std::string& space_id) const = 0;
    // The Space list gained or lost a window id: re-push the wire's menu.
    virtual void PushSpaceMenu() = 0;
    // The cold start armed an eager set: if no user window is up once the
    // replay settles, open a default shell. Re-armed shorter once the park
    // list lands; disarmed by the first user window.
    virtual void ArmColdStartFallback(unsigned delay_ms) = 0;
    virtual void DisarmColdStartFallback() = 0;
    // The milestones. `NoteRestorePlanned` is reached from the plan
    // callback (armed or not), `NoteRestoring` from the first park receipt,
    // and `OnRestoreSettled` carries the rescue and the phase move.
    virtual void NoteRestorePlanned(const char* reason) = 0;
    virtual void NoteRestoring() = 0;
    // True once the restore's verdict is in (the coordinator's kSettled).
    virtual bool RestoreSettled() const = 0;
    virtual void OnRestoreSettled(const char* reason) = 0;
    // The live user windows as restore groups (this run's window ids), the
    // key window's first — or false when the record must not be rewritten
    // now: the app is quitting or closing, or no regular user window is up
    // (the last one closing freezes what it left; the Mac's write refusal).
    virtual bool CollectRestoreGroups(std::vector<LiveGroup>* out) = 0;
  };

  // How long the cold-start rescue waits for the replay to have its say,
  // and the shorter re-arm once the park list has landed.
  static constexpr unsigned kColdStartFallbackMs = 4000;
  static constexpr unsigned kColdStartSettleMs = 2000;

  using DirtyCallback = std::function<void()>;

  PhiSessionRestore(phi_framework::PhiFramework& framework,
                    Host& host,
                    DirtyCallback dirty);
  ~PhiSessionRestore();

  PhiSessionRestore(const PhiSessionRestore&) = delete;
  PhiSessionRestore& operator=(const PhiSessionRestore&) = delete;

  // Binds and loads PhiRestore.json (a missing file imports what it
  // replaces; a corrupt one is quarantined and defaults stand).
  void Load(const std::wstring& user_data_dir);
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  bool WitnessDirectory(const std::wstring& dir) const;
#endif
  // Rebuilds the groups from the live windows (Refresh), then writes.
  bool Save();
  // The shutdown pass: the last-active Space is re-derived from the live
  // window before the file is written.
  void PrepareForShutdown();
  // Rebuilds the record's groups from the live windows (the Mac's
  // persistSlotsSnapshot): each live user window, with the parked windows
  // of the saved group it came back as that are still parked or still on
  // their way; then each saved group no live window speaks for and that
  // was not closed this run, with what it still has parked. A no-op while
  // Host::CollectRestoreGroups refuses (the record stays frozen). Marks the
  // model dirty when it changed.
  void Refresh();

  // --- The last-active Space ----------------------------------------------
  // A live slot's current Space when there is one (a reopen mid-run); at
  // cold start what PhiRestore.json remembers from the last run, falling
  // back to the default Space when that id was deleted since.
  std::string LastActiveSpaceId() const;
  // Notes the Space the user is in — on every switch; written by the
  // coalesced save. Empty and unchanged ids are no-ops.
  void NoteActiveSpace(const std::string& space_id);
  // --- The framework's restore callbacks ----------------------------------
  void OnColdStartRestorePlan(phi_framework::ColdStartPlan* plan, bool* armed);
  void OnColdStartParkedWindows(const char* parked_json,
                                const char* reporting_profile);
  // ABI 13, right after each OnColdStartParkedWindows: the previous-session
  // windows `reporting_profile`'s replay rebuilt. An eager id of this
  // profile missing here (and parked by no report) names a window the
  // session file no longer holds: it stops being awaited, and when that
  // was the last-active Space's own window the Space is due a repair:
  // Chromium's startup window (or, with none, the rescue's shell) shows it
  // instead of the default Space (the Mac's cold-start repair,
  // SpaceManager.applyColdStartReplayReceipt).
  void OnColdStartReplayedWindows(const char* reporting_profile,
                                  const int32_t* window_ids,
                                  int count);
  // The Space a cold start's repair should open, or empty; taken once, by
  // Chromium's startup window or the rescue (OpenDefaultShellIfNoUserWindow),
  // and dropped once the restore settles.
  const std::string& ColdStartRepairSpace() const {
    return cold_start_repair_space_;
  }
  std::string TakeColdStartRepairSpace() {
    return std::exchange(cold_start_repair_space_, std::string());
  }
  void OnSessionRestoreSettled(const char* receipt_json);
  // The kSettled work, reached from BOTH restore paths — the reopen
  // receipt, the cold start's fallback timer, or, when neither will fire,
  // the first user shell's first OnWindowChanged: drops the parked windows
  // no Space claims, then hands the rescue and the phase move to the Host.
  void Settle(const char* reason);
  // Replays the last session with no user window up, as a cold start does:
  // the last-active Space's windows come back and the rest park. It ends in
  // OnSessionRestoreSettled.
  void BeginWindowlessRestore();
  // PHI-2501: replays the session a crash left behind, whose restore the
  // framework's startup guard skipped (OnPostCrashRestoreSkipped), beside the
  // blank startup window still up. Read against the record as loaded at
  // startup, which names that session's windows: saving has stayed off since.
  // `preferred_profile` replays first. It ends in OnSessionRestoreSettled.
  void BeginSkippedCrashRestore(const std::string& preferred_profile);
  // The cold-start fallback fired: nothing disarmed it, so settle.
  void OnColdStartFallbackTimer();
  // A user window exists: the fallback has nothing to rescue.
  void NoteUserWindowUp();

  // --- The window groups and their parked windows ------------------------
  // The saved group and Space a previous-session window id belongs to.
  std::optional<PhiGhostSpaces::Ghost> SavedWindow(BrowserId window_id) const {
    return ghosts_.SavedWindow(window_id);
  }
  // A restored window (previous-session id) was announced: it is live now,
  // neither awaited nor parked.
  void NoteRestoredWindowArrived(BrowserId restored_from);
  // `slot` is the window saved group `group` came back as (the Mac's
  // restoredSlotsByIndex): its parked windows are this window's to
  // materialize and its still-parked windows ride in this window's group.
  // Ignored when another live window already speaks for the group, or
  // `slot` already speaks for one.
  void LinkSlot(SlotId slot, int group);
  // `slot` is gone. `closed_by_hand` (another user window stays up, no quit
  // running): its saved group is closed for good — its parked windows are
  // offered to no other window and leave the record, and the next cold
  // start drops them (the Mac's closed-group retirement).
  void NoteSlotGone(SlotId slot, bool closed_by_hand);
  // The parked window a switch of `slot` to `space_id` materializes, or
  // null: the one of the slot's own saved group; failing that, one of a
  // saved group no live window speaks for and not closed this run (a group
  // whose own window did not come back — a blank startup window or the
  // repair takes it over, as dev did); otherwise none (fresh).
  const PhiGhostSpaces::Ghost* ParkedFor(SlotId slot,
                                         const std::string& space_id) const;
  // The parked record for a previous-session id, or null.
  const PhiGhostSpaces::Ghost* ParkedWindow(BrowserId window_id) const {
    return ghosts_.ParkedWindow(window_id);
  }
  bool AnyParked(const std::string& space_id) const {
    return ghosts_.AnyParked(space_id);
  }
  // The parked window was materialized or refused for good: stop offering
  // it. ClearParkedSpace: every parked window of a Space that moved to
  // another profile.
  void ClearParked(BrowserId window_id) { ghosts_.ClearParked(window_id); }
  void ClearParkedSpace(const std::string& space_id) {
    ghosts_.ClearParkedSpace(space_id);
  }
  // MaterializeGhostWindow answered 0: the record is held, not dropped,
  // until the window arrives or OnGhostWindowRebuildFailed settles it.
  void AwaitRebuild(BrowserId window_id) { ghosts_.AwaitRebuild(window_id); }
  // ABI 13: the deferred rebuild of `window_id` did not happen. The Mac's
  // three outcomes: kProfileNotLoaded and kRefusedForNow keep the record
  // (parked again), kNoSuchGhost drops it. Returns the Space it belonged
  // to, or empty when no held record matches.
  std::string OnGhostWindowRebuildFailed(
      const char* profile_basename,
      int32_t window_id,
      phi_framework::GhostRebuildFailure reason);
  // The held records (lazyRestore.ghosts).
  std::vector<PhiGhostSpaces::Ghost> AwaitingRebuilds() const {
    return ghosts_.AwaitingRebuilds();
  }
  // The rebuild failures reported this run, oldest first (capped), for the
  // lazyRestore harness surface: {profile, windowId, reason, space}.
  struct RebuildFailure {
    std::string profile;
    int32_t window_id = 0;
    std::string reason;
    std::string space_id;  // Empty when no held record matched.
    bool kept = false;     // The record is parked again.
  };
  const std::vector<RebuildFailure>& rebuild_failures() const {
    return rebuild_failures_;
  }
  // The Space is gone: erase its windows from every group, and drop its
  // PARKED windows on the session side too — the next unfiltered restore
  // would otherwise replay them as loose windows of a Space that no longer
  // exists.
  void ForgetSpace(const std::string& space_id);

  // --- The harness surface (agentSpace.lazyRestore.*) ---------------------
  // The last lazy-restore receipt, verbatim.
  const std::string& last_receipt() const { return last_receipt_; }
  void ClearLastReceipt() { last_receipt_.clear(); }
  // The record as it stands (lazyRestore.ghosts `record`), and the saved
  // groups the current replay is read against.
  const model::PhiRestoreModel& record() const { return model_; }
  const std::vector<model::RestoreGroup>& saved_groups() const {
    return ghosts_.saved_groups();
  }
  // The saved group `slot` speaks for, or -1.
  int GroupOfSlot(SlotId slot) const;

 private:
  // Drops (framework side) and forgets the parked windows no saved group
  // claims.
  void DropOrphanGhosts();
  // Whether a saved window may still come back this run: not arrived, and
  // parked, rebuilding, still eager-awaited, or of a profile whose cold
  // start has not reported what it parked. Such a window stays in its
  // group's record (persistedWindowMap's "unclaimed").
  bool WindowPending(const model::RememberedWindow& window) const;
  bool GroupLinked(int group) const;

  // The framework command interface; handed over at construction and never
  // null (across a module boundary, so not a raw_ptr).
  RAW_PTR_EXCLUSION phi_framework::PhiFramework& framework_;
  RAW_PTR_EXCLUSION Host& host_;
  DirtyCallback dirty_;

  // PhiRestore.json: the remembered windows, the parked list and the
  // last-active Space. The store is held behind a pointer so this header
  // stays host-clean.
  model::PhiRestoreModel model_;
  std::unique_ptr<PhiStore<model::PhiRestoreModel>> store_;
  // The saved groups and the windows they left parked — a view over
  // `model_` (declared above, so it outlives it).
  PhiGhostSpaces ghosts_{&model_};
  // Live slot -> the saved group it came back as.
  std::map<int64_t, int> slot_groups_;
  // Saved groups whose window was closed by hand this run.
  std::set<int> closed_groups_;
  // Previous-session ids that arrived this run.
  std::set<int64_t> arrived_;
  // The last lazy-restore receipt, verbatim (the lazyRestore.* harness verbs
  // read it and clear it before a replay).
  std::string last_receipt_;
  // True from OnColdStartRestorePlan arming a filter until a user window
  // exists — the window the fallback timer checks for.
  bool cold_start_armed_ = false;
  // The cold start's eager window ids (previous-session) not announced yet;
  // emptied by a receipt or the fallback settle (SettleLiftsGuards).
  std::set<int64_t> awaiting_eager_;
  // The profiles the armed cold start has not heard a parked report from
  // yet (one arrives per profile as its diversion lands); emptied by a
  // receipt or the fallback settle (SettleLiftsGuards), never by the first
  // user shell's snapshot, which a report can trail.
  std::set<std::string> unreported_profiles_;
  // The armed cold start's last-active Space and its landing window (the
  // eager id a repair is judged on), and every previous-session id a
  // cold-start report named, parked or replayed: one seen anywhere is held
  // by some profile, so it is never repaired over (the Mac's double guard).
  std::string cold_start_space_;
  PhiGhostSpaces::Remembered cold_start_primary_;
  std::set<int64_t> cold_start_reported_ids_;
  std::string cold_start_repair_space_;
  std::vector<RebuildFailure> rebuild_failures_;

 public:
  // Whether a profile's replay report says the cold start's primary window
  // is gone for good: the report is that window's profile's, the replay
  // did not rebuild it and no report parked it.
  static bool ColdStartPrimaryMissing(const std::string& primary_profile,
                                      int64_t primary_window_id,
                                      const std::string& reporting_profile,
                                      const std::set<int64_t>& replayed,
                                      const std::set<int64_t>& reported) {
    return primary_window_id != 0 && primary_profile == reporting_profile &&
           !replayed.count(primary_window_id) &&
           !reported.count(primary_window_id);
  }

  // --- Pure helpers (host-tested; test/model/session_restore_test.cc) ------
  // What a reopen receipt says the settle reason is. `matchedNothing` (an
  // armed eager set that matched no window) and a replay that restored
  // nothing both leave the session with no window up and must be rescued;
  // anything else is an ordinary receipt. Bare strings, so the rule is
  // testable without JSON: the caller decodes.
  static const char* SettleReasonFor(bool eager_filter_matched_nothing,
                                     bool restored_any) {
    if (eager_filter_matched_nothing) {
      return "matchednothing";
    }
    return restored_any ? "receipt" : "nothingrestored";
  }
  // Whether a settle with this reason is a verdict on the replay — a
  // receipt ("receipt", "matchednothing", "nothingrestored") or the cold
  // start's fallback timer ("fallback") — and so ends the wait for the
  // eager windows and the unreported profiles (WindowPending). The first
  // user shell's snapshot ("window") is not one: a profile's park report
  // may still land after it, and a window it parks must still be in its
  // group's record when it does (2026-10-14 review H3).
  static bool SettleLiftsGuards(const char* reason) {
    return reason && std::string_view(reason) != "window";
  }
  // The last-active Space, given what the live window says and what the
  // file remembers. The live window always wins; a remembered id that no
  // longer names a Space falls back to the default.
  static std::string ResolveLastActiveSpace(const std::string& live_space,
                                            const std::string& remembered,
                                            bool remembered_still_exists,
                                            const std::string& default_space) {
    if (!live_space.empty()) {
      return live_space;
    }
    if (!remembered.empty() && remembered_still_exists) {
      return remembered;
    }
    return default_space;
  }
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_SESSION_RESTORE_H_
