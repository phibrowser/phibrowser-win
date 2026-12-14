// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_GHOST_SPACES_H_
#define PHIBROWSER_WIN_CLIENT_PHI_GHOST_SPACES_H_

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_app_model.h"
#include "client/phi_ids.h"

namespace phi_client {

// The windows the last session left PARKED ("ghosts") rather than rebuilt —
// the client half of lazy Space restore — read against the window groups
// that session saved (PhiRestore.json `groups`, the Mac's SlotRestoreEntry).
//
// The link between a Space and a parked window is the window's SessionID from
// the PREVIOUS run: each saved group names, per Space it held, the id its
// browser had, and that same id is what the session file (and so the ghost
// store) names. Materializing hands that id back to the framework, which
// rebuilds the window inside a ScopedRestoredFromWindowId scope so it can be
// re-attached to its Space — and, through the group, to the window it
// belongs to (PHI-2444: a parked window belongs to its (group, Space), not
// to "the Space's primary row").
//
// The saved groups are FROZEN when the record is read (Freeze): they hold
// previous-session ids, and the live record is rebuilt from this run's
// windows (PhiSessionRestore::Refresh) without touching them.
//
// TWO RULES FROM THE FRAMEWORK CONTRACT ARE LOAD-BEARING HERE:
//
//   * The settlement receipt is READ OFF THE WHOLE GHOST STORE, not off what
//     one replay diverted. A profile a reopen never replayed keeps whatever
//     an earlier one parked for it. So ReplaceFromReceipt REPLACES the park
//     set; merging would strand windows that the store no longer reports,
//     and an empty receipt is a meaningful answer ("nothing is parked"), not
//     a missing one.
//   * Materialize has THREE outcomes, not two. kRefusedForNow means "ask
//     again later" and the record MUST be kept, or the Space can never come
//     back; kNoSuchGhost means nothing will ever satisfy it and the record
//     MUST be dropped, or the Space is pinned on a materialization that
//     cannot succeed.
class PhiGhostSpaces {
 public:
  // A window remembered between runs.
  struct Remembered {
    std::string profile;  // On-disk basename, the ghost store's key.
    // The window's SessionID in the PREVIOUS session — a browser id that
    // names nothing live until the ghost materializes under it.
    BrowserId window_id;
  };
  // A parked window and the saved group and Space it belongs to.
  struct Ghost {
    std::string space_id;
    int group = -1;
    Remembered window;
  };

  // `model` is the restore model, which outlives this view.
  explicit PhiGhostSpaces(model::PhiRestoreModel* model);
  ~PhiGhostSpaces();

  PhiGhostSpaces(const PhiGhostSpaces&) = delete;
  PhiGhostSpaces& operator=(const PhiGhostSpaces&) = delete;

  // A change to what is stored does not write anything itself: it calls
  // this, and the owner folds the write into its coalesced-save timer.
  using DirtyCallback = std::function<void()>;
  void set_dirty_callback(DirtyCallback callback) {
    dirty_callback_ = std::move(callback);
  }

  // Takes the model's groups as the saved record the next replay is read
  // against (a load, or a windowless reopen replaying this run's record).
  void Freeze();
  const std::vector<model::RestoreGroup>& saved_groups() const {
    return saved_;
  }
  // True when nothing is saved — the client has no basis to gate a replay
  // on, so it must not try.
  bool Empty() const { return saved_.empty(); }
  // Every profile a saved window names.
  std::set<std::string> Profiles() const;

  // What the client should ARM as the eager set: the window ids it wants
  // rebuilt immediately (everything else parks). The Mac's cold start
  // (everyOnScreenEntry): each saved group lands the window of its own
  // active Space, the key group first; every other window parks behind its
  // group. A window whose Space `has_space` does not know is eager too —
  // deleted and not-yet-delivered look the same, and losing a window is
  // worse than showing an extra one (classifyRestoreWindows).
  std::vector<int> EagerWindowIds(
      const std::function<bool(const std::string&)>& has_space) const;
  // The window the key group lands on `space_id` with, if any (what a cold
  // start repair is judged on).
  std::optional<Remembered> LandingWindow(const std::string& space_id) const;

  // The saved group and Space a previous-session window id belongs to.
  std::optional<Ghost> SavedWindow(BrowserId window_id) const;

  // Takes the framework's settlement receipt and REPLACES the park set from
  // it. Window ids no saved group claims are kept as orphans, so they can
  // still be dropped rather than leaking.
  void ReplaceFromReceipt(const std::string& receipt_json);

  // The parked windows, in saved order.
  const std::vector<Ghost>& parked() const { return parked_; }
  // The parked record for a previous-session id, or null.
  const Ghost* ParkedWindow(BrowserId window_id) const;
  bool AnyParked(const std::string& space_id) const;
  // The window stopped being parked: it materialized (or is on its way),
  // was refused for good, or its Space moved profile.
  void ClearParked(BrowserId window_id);
  void ClearParkedSpace(const std::string& space_id);

  // MaterializeGhostWindow answered 0 and the window has not arrived yet:
  // it stops being offered as parked (a second switch must not ask twice),
  // but the record is held until the rebuild settles. For a ghost whose
  // profile was not loaded the framework loads it and rebuilds later, and
  // that rebuild can still fail (OnGhostWindowRebuildFailed, ABI 13). A
  // no-op when the window already arrived inside the call.
  void AwaitRebuild(BrowserId window_id);
  // The rebuilt window (its previous-session id) arrived: the held record
  // is done with.
  void NoteRebuilt(BrowserId window_id);
  // The deferred rebuild of `window_id` did not happen. `keep` (the profile
  // failed to load, or the rebuild was refused for now) puts the record
  // back as parked, so the next switch materializes again instead of
  // opening a fresh window beside the one the session file still holds —
  // unless a receipt parked it again meanwhile. Without `keep` (no such
  // ghost) the record is dropped. Returns the record, or nullopt when no
  // held record matches (`profile` must match too).
  std::optional<Ghost> RebuildFailed(const std::string& profile,
                                     BrowserId window_id,
                                     bool keep);
  bool AwaitingRebuild(BrowserId window_id) const {
    return awaiting_rebuild_.count(window_id) > 0;
  }
  // The held records, for the lazyRestore harness surface.
  std::vector<Ghost> AwaitingRebuilds() const;

  // The Space is gone (DeleteSpace): its windows leave every saved group
  // and the stored record, so its old window ids can neither match a
  // materialized window nor be named eager by the next cold start. Returns
  // its windows that were still PARKED, so the caller can drop them on the
  // framework side too.
  std::vector<Remembered> Forget(const std::string& space_id);

  // Every parked window that no saved group claims — dropped rather than
  // left to be replayed as a loose window by the next unfiltered restore.
  std::vector<Remembered> Orphans() const { return orphans_; }
  void ClearOrphans() { orphans_.clear(); }

 private:
  void MarkDirty() const;

  // The restore model (non-owning; it outlives this view). A plain pointer
  // across a client-only boundary, like the controller's host pointers.
  RAW_PTR_EXCLUSION model::PhiRestoreModel* const model_;
  DirtyCallback dirty_callback_;
  // The record the current replay is read against (previous-session ids).
  std::vector<model::RestoreGroup> saved_;
  // The subset that the last receipt says is parked right now.
  std::vector<Ghost> parked_;
  // Previous-session window id -> its record: materializations answered 0
  // whose window has not arrived (AwaitRebuild).
  std::map<BrowserId, Ghost> awaiting_rebuild_;
  std::vector<Remembered> orphans_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_GHOST_SPACES_H_
