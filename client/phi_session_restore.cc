// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_session_restore.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "base/compiler_specific.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_store.h"

namespace phi_client {

PhiSessionRestore::PhiSessionRestore(phi_framework::PhiFramework& framework,
                                     Host& host,
                                     DirtyCallback dirty)
    : framework_(framework),
      host_(host),
      dirty_(std::move(dirty)),
      store_(std::make_unique<PhiStore<model::PhiRestoreModel>>()) {
  // The ghost view's mutations ride the coalesced-save timer like every
  // other client store.
  ghosts_.set_dirty_callback([this] { dirty_(); });
}

PhiSessionRestore::~PhiSessionRestore() = default;

void PhiSessionRestore::Load(const std::wstring& user_data_dir) {
  store_->Init(user_data_dir);
  store_->Load(&model_);
  // The groups the last session saved: what the cold start's replay is
  // read against, whatever this run's writes make of the record. A load
  // mid-run (another account's record) starts its links afresh.
  ghosts_.Freeze();
  slot_groups_.clear();
  closed_groups_.clear();
  arrived_.clear();
}

#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
bool PhiSessionRestore::WitnessDirectory(const std::wstring& dir) const {
  return store_->dir()==dir;
}
#endif

bool PhiSessionRestore::Save() {
  Refresh();
  return store_->Save(model_);
}

void PhiSessionRestore::PrepareForShutdown() {
  model_.last_active_space_id = LastActiveSpaceId();  // The live window's.
  Refresh();  // Refused once the app is closing: the record stays frozen.
}

bool PhiSessionRestore::WindowPending(
    const model::RememberedWindow& window) const {
  const BrowserId id{window.window_id};
  if (!id.valid() || arrived_.count(id.value)) {
    return false;  // Live this run: whichever window holds it speaks for it.
  }
  if (ghosts_.ParkedWindow(id) || ghosts_.AwaitingRebuild(id)) {
    return true;
  }
  return awaiting_eager_.count(id.value) > 0 ||
         unreported_profiles_.count(window.profile) > 0;
}

bool PhiSessionRestore::GroupLinked(int group) const {
  for (const auto& [slot, linked] : slot_groups_) {
    if (linked == group) {
      return true;
    }
  }
  return false;
}

int PhiSessionRestore::GroupOfSlot(SlotId slot) const {
  auto it = slot_groups_.find(slot.value);
  return it == slot_groups_.end() ? -1 : it->second;
}

void PhiSessionRestore::Refresh() {
  std::vector<LiveGroup> live;
  if (!host_.CollectRestoreGroups(&live)) {
    return;  // Frozen: quitting, closing, or no window up.
  }
  const std::vector<model::RestoreGroup>& saved = ghosts_.saved_groups();
  // A saved group's windows that may still come back, beside `group`'s
  // own (one window per Space: a live one wins).
  const auto carry = [&](int index, model::RestoreGroup* group) {
    for (const model::RememberedWindow& row : saved[index].windows) {
      const bool held = std::any_of(
          group->windows.begin(), group->windows.end(),
          [&](const model::RememberedWindow& w) {
            return w.space_id == row.space_id;
          });
      if (!held && WindowPending(row)) {
        group->windows.push_back(row);
      }
    }
  };
  std::vector<model::RestoreGroup> groups;
  std::set<int> spoken_for;
  for (LiveGroup& window : live) {
    model::RestoreGroup group{std::move(window.active_space_id),
                              std::move(window.windows)};
    const int index = GroupOfSlot(window.slot);
    if (index >= 0 && index < static_cast<int>(saved.size())) {
      spoken_for.insert(index);
      carry(index, &group);
    }
    if (!group.windows.empty()) {
      groups.push_back(std::move(group));
    }
  }
  if (groups.empty()) {
    return;  // Nothing live to write: never an empty record over a good one.
  }
  // Saved groups no live window speaks for (their own window has not come
  // back, or not yet): what they still hold rides along. A group closed by
  // hand this run does not.
  for (int index = 0; index < static_cast<int>(saved.size()); ++index) {
    if (spoken_for.count(index) || closed_groups_.count(index)) {
      continue;
    }
    model::RestoreGroup group{saved[index].active_space_id, {}};
    carry(index, &group);
    if (!group.windows.empty()) {
      groups.push_back(std::move(group));
    }
  }
  if (groups != model_.groups) {
    model_.groups = std::move(groups);
    dirty_();
  }
}

void PhiSessionRestore::LinkSlot(SlotId slot, int group) {
  if (!slot.valid() || group < 0 ||
      group >= static_cast<int>(ghosts_.saved_groups().size()) ||
      slot_groups_.count(slot.value) || GroupLinked(group)) {
    return;
  }
  slot_groups_[slot.value] = group;
  LOG(INFO) << "[PhiClient] restore: window slot " << slot.value
            << " is saved group " << group;
}

void PhiSessionRestore::NoteSlotGone(SlotId slot, bool closed_by_hand) {
  auto it = slot_groups_.find(slot.value);
  if (it == slot_groups_.end()) {
    return;
  }
  if (closed_by_hand) {
    closed_groups_.insert(it->second);
    LOG(INFO) << "[PhiClient] restore: saved group " << it->second
              << " closed with its window";
  }
  slot_groups_.erase(it);
}

const PhiGhostSpaces::Ghost* PhiSessionRestore::ParkedFor(
    SlotId slot,
    const std::string& space_id) const {
  const int own = GroupOfSlot(slot);
  if (own >= 0) {
    for (const PhiGhostSpaces::Ghost& ghost : ghosts_.parked()) {
      if (ghost.group == own && ghost.space_id == space_id) {
        return &ghost;
      }
    }
  }
  for (const PhiGhostSpaces::Ghost& ghost : ghosts_.parked()) {
    if (ghost.space_id == space_id && ghost.group != own &&
        !closed_groups_.count(ghost.group) && !GroupLinked(ghost.group)) {
      return &ghost;
    }
  }
  return nullptr;
}

std::string PhiSessionRestore::LastActiveSpaceId() const {
  // A live slot's current Space wins when there is one (a reopen mid-run);
  // at cold start there is no window yet, so answer what PhiRestore.json
  // remembers from the last run — falling back to the default Space when
  // that id was deleted since.
  const std::string live = host_.ActiveSpaceOfLiveWindow();
  return ResolveLastActiveSpace(live, model_.last_active_space_id,
                                !model_.last_active_space_id.empty() &&
                                    host_.HasSpace(model_.last_active_space_id),
                                host_.DefaultSpaceId());
}

void PhiSessionRestore::NoteActiveSpace(const std::string& space_id) {
  // Coalesced: a switch is one keypress, and the store rewrites the whole
  // file. The save timer folds a burst into one write; a shutdown flushes
  // it early (PrepareForShutdown).
  if (space_id.empty() || space_id == model_.last_active_space_id) {
    return;
  }
  model_.last_active_space_id = space_id;
  dirty_();
}

void PhiSessionRestore::OnColdStartRestorePlan(
    phi_framework::ColdStartPlan* plan,
    bool* armed) {
  // Refuse to gate until the Space records are actually loaded. Arming with
  // an empty set here would park every window the user expected to see; an
  // unfiltered replay is the correct fallback, and `*armed` arrives false.
  if (!plan || !armed || ghosts_.Empty()) {
    LOG(INFO) << "[PhiClient] ColdStartRestorePlan: NOT armed (records "
              << (ghosts_.Empty() ? "not loaded" : "loaded") << ")";
    host_.NoteRestorePlanned("unfiltered");
    return;
  }
  host_.NoteRestorePlanned("armed");
  // Each saved window group lands its own active Space's window (the Mac's
  // everyOnScreenEntry: after Exit every window, after the last window's
  // close that window); every other saved window parks behind its group
  // and materializes when that window switches to it. The ids go through
  // the framework's sink (api rule 6), never into its containers.
  const std::vector<int> eager = ghosts_.EagerWindowIds(
      [this](const std::string& space_id) { return host_.HasSpace(space_id); });
  for (int window_id : eager) {
    plan->AddEagerWindow(window_id);
    awaiting_eager_.insert(window_id);
  }
  unreported_profiles_ = ghosts_.Profiles();
  if (cold_start_space_.empty()) {
    // The launch's first plan names the Space and window a repair is judged
    // on. Each further profile's replay asks again (its plan names the
    // windows of this run by then) and must not reset what the first
    // profile's report found.
    cold_start_space_ = LastActiveSpaceId();
    cold_start_primary_ = ghosts_.LandingWindow(cold_start_space_)
                              .value_or(PhiGhostSpaces::Remembered());
  }
  *armed = true;
  LOG(INFO) << "[PhiClient] ColdStartRestorePlan: armed space="
            << LastActiveSpaceId() << " eager="
            << (eager.empty() ? 0 : eager.front());
  // A cold start has no settlement callback, so the "eager set matched
  // nothing" case (the ids named windows the session file no longer holds:
  // every window parks, none appears) is caught by a timer: once the
  // replay has had its say and no user window exists, open a default
  // shell. A user window arriving disarms it (NoteUserWindowUp).
  cold_start_armed_ = true;
  host_.ArmColdStartFallback(kColdStartFallbackMs);
}

void PhiSessionRestore::OnColdStartParkedWindows(
    const char* parked_json,
    const char* reporting_profile) {
  // Same shape as the reopen receipt's `parked`, so it feeds the one path.
  // Wrapped to match, since the cold start reports the list bare.
  base::DictValue receipt;
  std::optional<base::Value> parked = base::JSONReader::Read(
      parked_json ? parked_json : "[]", base::JSON_PARSE_RFC);
  if (parked && parked->is_list()) {
    // [{"profile": ..., "windowIds": [...]}]: the ids feed the repair's
    // double guard (OnColdStartReplayedWindows).
    for (const base::Value& entry : parked->GetList()) {
      const base::DictValue* d = entry.GetIfDict();
      const base::ListValue* ids = d ? d->FindList("windowIds") : nullptr;
      if (!ids) {
        continue;
      }
      for (const base::Value& id : *ids) {
        if (id.is_int()) {
          cold_start_reported_ids_.insert(id.GetInt());
        }
      }
    }
    receipt.Set("parked", std::move(*parked));
  } else {
    receipt.Set("parked", base::ListValue());
  }
  std::string json;
  base::JSONWriter::Write(receipt, &json);
  LOG(INFO) << "[PhiClient] ColdStartParked profile=" << reporting_profile
            << " parked=" << (parked_json ? parked_json : "(null)");
  ghosts_.ReplaceFromReceipt(json);
  if (reporting_profile) {
    unreported_profiles_.erase(reporting_profile);
  }
  host_.PushSpaceMenu();
  host_.NoteRestoring();
  if (host_.RestoreSettled()) {
    // The diversion landed AFTER the restore settled (a user shell's first
    // snapshot beat it): the settle-time orphan drop found nothing, so run
    // it for this receipt — the parked windows no Space claims must not be
    // replayed as loose windows by the next unfiltered restore.
    DropOrphanGhosts();
  }
  if (cold_start_armed_) {
    // The diversion landed; give the eager window (if any) a moment to be
    // built before deciding nothing came.
    host_.ArmColdStartFallback(kColdStartSettleMs);
  }
}

void PhiSessionRestore::OnColdStartReplayedWindows(
    const char* reporting_profile,
    const int32_t* window_ids,
    int count) {
  const std::string profile = reporting_profile ? reporting_profile : "";
  std::set<int64_t> replayed;
  for (int i = 0; window_ids && i < count; ++i) {
    // The api hands a C array; read it through the count it came with.
    replayed.insert(UNSAFE_BUFFERS(window_ids[i]));
  }
  cold_start_reported_ids_.insert(replayed.begin(), replayed.end());
  LOG(INFO) << "[PhiClient] ColdStartReplayed profile=" << profile
            << " count=" << count;
  if (!cold_start_armed_ || profile.empty()) {
    return;
  }
  // The replay read this profile's whole session file: when it did not
  // rebuild the last-active Space's own window and no report parked it, that
  // window is not coming: it stops being awaited (WindowPending), and the
  // repair opens the Space in the startup window (or the rescue's).
  if (ColdStartPrimaryMissing(cold_start_primary_.profile,
                              cold_start_primary_.window_id.value, profile,
                              replayed, cold_start_reported_ids_) &&
      host_.HasSpace(cold_start_space_)) {
    awaiting_eager_.erase(cold_start_primary_.window_id.value);
    cold_start_repair_space_ = cold_start_space_;
    LOG(WARNING) << "[PhiClient] cold start repair due: Space "
                 << cold_start_space_ << " lost window "
                 << cold_start_primary_.window_id.value;
    // Chromium's own startup window takes the repair when it comes (the
    // coordinator hosts it on this Space); with no window at all the
    // fallback's rescue does. Not sooner: the startup window may still be
    // on its way, and a rescue now would stand a second window beside it.
  }
}

void PhiSessionRestore::OnSessionRestoreSettled(const char* receipt_json) {
  last_receipt_ = receipt_json ? receipt_json : "";
  // REPLACE, never merge — the receipt describes the whole ghost store.
  ghosts_.ReplaceFromReceipt(last_receipt_);
  unreported_profiles_.clear();
  host_.PushSpaceMenu();
  // The receipt's verdict names the settle reason: an armed eager set that
  // matched nothing parks the whole session with no window up, and a replay
  // that never started restores nothing either. Settle rescues both (and is
  // a no-op rescue when a window is up).
  std::optional<base::DictValue> receipt =
      base::JSONReader::ReadDict(last_receipt_, base::JSON_PARSE_RFC);
  const bool matched_nothing =
      receipt && receipt->FindBool("eagerFilterMatchedNothing").value_or(false);
  const bool restored_any =
      receipt && receipt->FindBool("restoredAny").value_or(true);
  Settle(SettleReasonFor(matched_nothing, restored_any));
}

void PhiSessionRestore::Settle(const char* reason) {
  // After a receipt or the fallback timer, an eager window that has not
  // come is not coming (the session file no longer held it), and a profile
  // that has not reported its parked windows replays nothing more this
  // launch: their windows stop being pending (WindowPending). The first
  // user shell's snapshot settles the phase too, but it is no verdict on
  // the replay: it can beat a profile's park report (see
  // OnColdStartParkedWindows), and a window that report parks must still be
  // in its group's record when it lands. Those stay pending until each
  // profile reports or a receipt replaces the store.
  if (SettleLiftsGuards(reason)) {
    awaiting_eager_.clear();
    unreported_profiles_.clear();
  }
  // Parked windows no saved group claims (a window closed by hand, a group
  // closed last run, a Space deleted while its window sat parked) would be
  // replayed as loose windows by the next unfiltered restore; drop them
  // once the receipt is in, whichever path brought it.
  DropOrphanGhosts();
  // The rescue and the phase move are the coordinator's.
  host_.OnRestoreSettled(reason);
}

void PhiSessionRestore::BeginWindowlessRestore() {
  // The record this run froze (the last window's close) names this run's
  // windows, which is what the session file holds now: the replay is read
  // against it, as a cold start reads the file (the Mac's armed reopen
  // reloads the record first). No window is up, so no slot speaks for a
  // group.
  ghosts_.Freeze();
  slot_groups_.clear();
  closed_groups_.clear();
  arrived_.clear();
  // An unfiltered replay when nothing is saved, as at a cold start: arming
  // with nothing would park every window.
  const bool armed = !ghosts_.Empty();
  const std::vector<int> eager =
      armed ? ghosts_.EagerWindowIds([this](const std::string& space_id) {
        return host_.HasSpace(space_id);
      })
            : std::vector<int>();
  awaiting_eager_.insert(eager.begin(), eager.end());
  last_receipt_.clear();
  LOG(INFO) << "[PhiClient] windowless restore: armed=" << armed << " space="
            << LastActiveSpaceId() << " eager=" << eager.size();
  framework_.RestorePreviousSession("", armed,
                                    eager.empty() ? nullptr : eager.data(),
                                    static_cast<int>(eager.size()));
}

void PhiSessionRestore::BeginSkippedCrashRestore(
    const std::string& preferred_profile) {
  // Unlike the windowless reopen, the record is NOT frozen from this run:
  // the groups Load froze are the crashed session's windows, the ones the
  // session file still holds. This run's blank windows are in neither.
  arrived_.clear();
  const bool armed = !ghosts_.Empty();
  const std::vector<int> eager =
      armed ? ghosts_.EagerWindowIds([this](const std::string& space_id) {
        return host_.HasSpace(space_id);
      })
            : std::vector<int>();
  awaiting_eager_.insert(eager.begin(), eager.end());
  last_receipt_.clear();
  LOG(INFO) << "[PhiClient] skipped crash restore: armed=" << armed
            << " profile=" << preferred_profile << " eager=" << eager.size();
  framework_.RestorePreviousSession(preferred_profile.c_str(), armed,
                                    eager.empty() ? nullptr : eager.data(),
                                    static_cast<int>(eager.size()));
}

void PhiSessionRestore::OnColdStartFallbackTimer() {
  // The replay had its say and no user window disarmed this: the cold
  // start is settled either way (the rescue opens a shell when the eager
  // set matched nothing).
  host_.DisarmColdStartFallback();
  cold_start_armed_ = false;
  Settle("fallback");
}

void PhiSessionRestore::NoteUserWindowUp() {
  if (!cold_start_armed_) {
    return;
  }
  cold_start_armed_ = false;
  host_.DisarmColdStartFallback();
}

void PhiSessionRestore::NoteRestoredWindowArrived(BrowserId restored_from) {
  awaiting_eager_.erase(restored_from.value);
  arrived_.insert(restored_from.value);
  ghosts_.NoteRebuilt(restored_from);
  ghosts_.ClearParked(restored_from);
}

std::string PhiSessionRestore::OnGhostWindowRebuildFailed(
    const char* profile_basename,
    int32_t window_id,
    phi_framework::GhostRebuildFailure reason) {
  using phi_framework::GhostRebuildFailure;
  const std::string profile = profile_basename ? profile_basename : "";
  const bool keep = reason != GhostRebuildFailure::kNoSuchGhost;
  const char* name = reason == GhostRebuildFailure::kProfileNotLoaded
                         ? "profileNotLoaded"
                     : reason == GhostRebuildFailure::kRefusedForNow
                         ? "refusedForNow"
                         : "noSuchGhost";
  const std::optional<PhiGhostSpaces::Ghost> record =
      ghosts_.RebuildFailed(profile, BrowserId{window_id}, keep);
  const std::optional<std::string> space =
      record ? std::optional<std::string>(record->space_id) : std::nullopt;
  const bool kept = ghosts_.ParkedWindow(BrowserId{window_id}) != nullptr;
  LOG(WARNING) << "[PhiClient] ghost rebuild failed: profile=" << profile
               << " window=" << window_id << " reason=" << name << " space="
               << (space ? *space : std::string("(none)"))
               << (kept ? " record kept" : " record dropped");
  static constexpr size_t kMaxFailures = 16;
  if (rebuild_failures_.size() >= kMaxFailures) {
    rebuild_failures_.erase(rebuild_failures_.begin());
  }
  rebuild_failures_.push_back(
      {profile, window_id, name, space.value_or(std::string()), kept});
  if (space) {
    host_.PushSpaceMenu();
  }
  return space.value_or(std::string());
}

void PhiSessionRestore::ForgetSpace(const std::string& space_id) {
  for (const PhiGhostSpaces::Remembered& ghost : ghosts_.Forget(space_id)) {
    framework_.DropGhostWindow(ghost.profile.c_str(),
                               static_cast<int>(ghost.window_id.value));
  }
}

void PhiSessionRestore::DropOrphanGhosts() {
  for (const PhiGhostSpaces::Remembered& orphan : ghosts_.Orphans()) {
    LOG(INFO) << "[PhiClient] dropping parked window "
              << orphan.window_id.value << " (" << orphan.profile
              << "): no saved window group claims it";
    framework_.DropGhostWindow(orphan.profile.c_str(),
                               static_cast<int>(orphan.window_id.value));
  }
  ghosts_.ClearOrphans();
}

}  // namespace phi_client
