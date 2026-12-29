// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

// The coordinator's half of "Migrate from Arc…" (PHI-2342): the entry
// point, the preview window's Start (phi_migration_window.h) with the
// already-migrated warning, the seams PhiArcMigration builds through
// (profiles, Spaces, a window per profile and the Arc import into it), the
// progress toast and the report. The plan and the run are
// phi_arc_migration.h.

#include <windows.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/json/json_reader.h"
#include "base/logging.h"
#include "base/rand_util.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_account_storage.h"
#include "client/phi_arc_migration.h"
#include "client/phi_arc_migration_ids.h"
#include "client/phi_arc_migration_journal.h"
#include "client/phi_browser_import.h"
#include "client/phi_client_analytics.h"
#include "client/phi_coordinator.h"
#include "client/phi_emoji.h"
#include "client/phi_file_io.h"
#include "client/phi_history_service.h"
#include "client/phi_i18n.h"
#include "client/phi_icons.h"
#include "client/phi_import_window.h"
#include "client/phi_local_store.h"
#include "client/phi_migration_window.h"
#include "client/phi_prompt.h"
#include "client/phi_shell_window.h"
#include "client/phi_theme.h"
#include "client/phi_toast.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

// A long report must not grow the dialog past the screen: its list stops
// here and ends with an ellipsis.
constexpr size_t kMaxReportLines = 10;
// The progress toast stays up until the next step replaces it.
constexpr int kProgressToastMs = 10 * 60 * 1000;
constexpr int kDoneToastMs = 1500;

constexpr wchar_t kMarkerFile[] = L"\\phi_arc_migrations";

std::wstring W(const std::string& s) {
  return base::UTF8ToWide(s);
}

std::wstring Line(const std::wstring& subject, const std::wstring& detail) {
  return PhiStrF("app.browserMigration.win.listLine", {subject, detail});
}

std::wstring Subject(const std::string& profile, const std::wstring& what) {
  return W(profile) + L" · " + what;
}

// `name` is `base` or a de-duplicated "base 2", "base 3"… (any ASCII case).
bool IsNameOrNumbered(const std::string& name, const std::string& base) {
  const std::string n = base::ToLowerASCII(name);
  const std::string b = base::ToLowerASCII(base);
  if (n == b) {
    return true;
  }
  if (n.size() <= b.size() + 1 || n.compare(0, b.size(), b) != 0 ||
      n[b.size()] != ' ') {
    return false;
  }
  return std::all_of(n.begin() + b.size() + 1, n.end(),
                     [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

void PhiCoordinator::RequestArcMigration() {
  if (!framework_ || !profile_service_ || !CanUseBrowser()) {
    return;
  }
  // The window the menu was used in: the foreground shell (a native popup
  // menu keeps it in front). Only a call with no shell in front (the
  // harness) falls back to the focused regular window.
  const HWND foreground = ::GetForegroundWindow();
  HWND invoker = nullptr;
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (foreground && controller->shell_hwnd() == foreground) {
      invoker = foreground;
    }
  }
  if (!invoker) {
    PhiShellWindow* focused = FocusedUserController();
    invoker = focused ? focused->shell_hwnd() : nullptr;
  }
  PhiMigrationSnapshot snapshot;
  if (RevalidateArcMigration(data_account_, invoker, &snapshot) !=
      PhiMigrationStartResult::kStarted) {
    return;
  }
  const PhiArcMigrationPlan plan = PhiPlanArcMigration(
      snapshot.sidebar, snapshot.arc_profiles, snapshot.taken_names);
  if (plan.profiles.empty()) {
    PhiNotice(invoker, PhiStr("app.browserMigration.title"),
              PhiStrF("app.browserMigration.preview.nothingToMigrate",
                      {L"Arc", L"Arc"})
                  .c_str());
    return;
  }
  PhiMigrationWindow::Open(this, std::move(snapshot), invoker);
}

PhiShellWindow* PhiCoordinator::ArcMigrationInvoker(HWND shell) const {
  if (!shell) {
    return nullptr;
  }
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->shell_hwnd() == shell) {
      return controller->is_incognito() || controller->ShowsIncognito()
                 ? nullptr
                 : controller;
    }
  }
  return nullptr;
}

PhiMigrationStartResult PhiCoordinator::RecheckArcMigrationState(
    const std::string& account_id,
    HWND invoker) {
  if (!framework_ || !profile_service_) {
    return PhiMigrationStartResult::kUnavailable;
  }
  if (!CanUseBrowser() || account_id != data_account_) {
    // Signed out, or another account: the preview was the old account's.
    PhiMigrationWindow::CloseForAccountChange();
    return PhiMigrationStartResult::kUnavailable;
  }
  const wchar_t* title = PhiStr("app.browserMigration.title");
  if (!ArcMigrationInvoker(invoker)) {
    // Off the record, or the window is gone. The menu greys the item in
    // incognito; this is the other doors' answer (the import's alert).
    PhiShellWindow* any = FocusedUserController();
    PhiAlert(::IsWindow(invoker) ? invoker
                                 : (any ? any->shell_hwnd() : nullptr),
             PhiStr("app.importBrowserData.unavailableInIncognito.title"),
             PhiStr("app.importBrowserData.unavailableInIncognito.message"),
             {{PhiStr("app.importBrowserData.unavailableInIncognito."
                      "dismissButton"),
               PhiAlertRole::kPrimary}},
             0, 0);
    return PhiMigrationStartResult::kUnavailable;
  }
  if ((arc_migration_ && arc_migration_->running()) || import_run_) {
    // One import at a time (the Mac's BrowserDataActivity).
    PhiNotice(invoker, title,
              PhiStr("app.browserMigration.preview.refusedRunning"));
    return PhiMigrationStartResult::kBusy;
  }
  return PhiMigrationStartResult::kStarted;
}

std::vector<std::string> PhiCoordinator::ArcMigrationTakenNames() {
  std::vector<std::string> taken;
  for (const PhiProfileSummary& profile : profile_service_->AllProfiles()) {
    taken.push_back(profile.name);
  }
  for (const PendingProfile& pending : profile_service_->pending()) {
    taken.push_back(pending.display_name);
  }
  taken.push_back(PhiPreferences::kAgentProfileName);
  return taken;
}

PhiMigrationStartResult PhiCoordinator::RevalidateArcMigration(
    const std::string& account_id,
    HWND invoker,
    PhiMigrationSnapshot* fresh) {
  const PhiMigrationStartResult state =
      RecheckArcMigrationState(account_id, invoker);
  if (state != PhiMigrationStartResult::kStarted) {
    return state;
  }
  const wchar_t* title = PhiStr("app.browserMigration.title");
  // Read everything before showing or starting: a missing or malformed
  // sidebar is said here and nothing is created.
  PhiMigrationSnapshot snapshot;
  const PhiArcLoadStatus status = PhiLoadArcSidebar(
      base::WideToUTF8(PhiStr("oobe.importBrowserData.arc.untitledSpaceName")),
      &snapshot.sidebar);
  if (status == PhiArcLoadStatus::kNotInstalled) {
    PhiNotice(invoker, title, PhiStr("app.browserMigration.win.notFound"));
    return PhiMigrationStartResult::kUnavailable;
  }
  if (status == PhiArcLoadStatus::kUnreadable) {
    PhiNotice(invoker, title,
              PhiStrF("app.browserMigration.pick.unreadable", {L"Arc"})
                  .c_str());
    return PhiMigrationStartResult::kUnavailable;
  }
  snapshot.arc_profiles = PhiLoadChromiumProfiles(PhiImportSource::kArc);
  snapshot.taken_names = ArcMigrationTakenNames();
  snapshot.account_id = data_account_;
  // A journal this build cannot read: running anyway could land a second
  // copy of what it records, so nothing runs unless the user says so.
  const std::wstring journal_path = ArcMigrationJournalPath();
  const PhiArcJournalLoad journal =
      journal_path.empty() ? PhiArcJournalLoad::kAbsent
                           : PhiLoadArcJournal(journal_path, &snapshot.journal);
  if (journal == PhiArcJournalLoad::kBusy) {
    PhiNotice(invoker, title, PhiStr("app.browserMigration.journal.busy"));
    return PhiMigrationStartResult::kUnavailable;
  }
  if (journal == PhiArcJournalLoad::kNewer) {
    PhiNotice(invoker, title, PhiStr("app.browserMigration.journal.newer"));
    return PhiMigrationStartResult::kUnavailable;
  }
  if (journal == PhiArcJournalLoad::kUnreadable) {
    // A copy: `account_id` may be data_account_ itself, which follows an
    // account switch during the alert.
    const std::string asked_account = account_id;
    // Owned by the browser window, as the rerun confirmation is (see
    // StartArcMigration).
    const int choice = PhiAlert(
        ::IsWindow(invoker) ? invoker : nullptr, title,
        PhiStr("app.browserMigration.journal.unreadable"),
        {{PhiStr("app.browserMigration.journal.startOverButton"),
          PhiAlertRole::kPrimary},
         {PhiStr("app.browserMigration.rerun.cancelButton"),
          PhiAlertRole::kSecondary}},
        /*default_index=*/-1, /*cancel_index=*/1);
    if (choice != 0) {
      return PhiMigrationStartResult::kCancelled;
    }
    // The alert ran a modal loop: the account, the window or a run may
    // have changed meanwhile.
    const PhiMigrationStartResult again =
        RecheckArcMigrationState(asked_account, invoker);
    if (again != PhiMigrationStartResult::kStarted) {
      return again;
    }
    // Another window may have dealt with the journal meanwhile: only the
    // file the user was told about is set aside.
    PhiArcJournal probe;
    if (ArcMigrationJournalPath() != journal_path ||
        PhiLoadArcJournal(journal_path, &probe) !=
            PhiArcJournalLoad::kUnreadable) {
      return RevalidateArcMigration(asked_account, invoker, fresh);
    }
    if (!PhiSetArcJournalAside(journal_path)) {
      PhiNotice(invoker, title, PhiStr("app.browserMigration.journal.busy"));
      return PhiMigrationStartResult::kUnavailable;
    }
    LOG(INFO) << "[ArcMigration] the unreadable journal was set aside";
    // Read everything again: Arc's files and Phi's names may have changed
    // during the alert. Without a journal, the earlier migration is found
    // the way a migration from before the journal is.
    return RevalidateArcMigration(asked_account, invoker, fresh);
  }
  snapshot.has_journal = journal == PhiArcJournalLoad::kOk;
  // As the run will find it (PhiArcMigration::Start).
  PhiArcForgetGoneProfiles(&snapshot.journal, ArcMigrationAllProfileIds(),
                           [this](const std::string& id) {
                             return ArcMigrationProfileHasData(id);
                           });
  for (const auto& [id, name] : ArcMigrationProfiles()) {
    snapshot.existing_profiles[id] = name;
    snapshot.profile_spaces[id] = ArcMigrationSpacesOf(id);
  }
  for (const model::Space& space : space_manager_->spaces()) {
    if (local_store_.FindSpace(space.id)) {
      snapshot.existing_spaces.insert(space.id);
    }
  }
  // No journal: a migration from before it, or none.
  if (!snapshot.has_journal) {
    snapshot.migrated_space_ids = ArcMigratedSpaceIds(
        snapshot.sidebar,
        PhiPlanArcMigration(snapshot.sidebar, snapshot.arc_profiles,
                            snapshot.taken_names));
  }
  *fresh = std::move(snapshot);
  return PhiMigrationStartResult::kStarted;
}

namespace {

// Same item, same content, same children in the same order.
bool SameTree(const PhiImportBookmark& a, const PhiImportBookmark& b) {
  if (a.source_id != b.source_id || a.title != b.title || a.url != b.url ||
      a.folder != b.folder || a.secondary_url != b.secondary_url ||
      a.secondary_title != b.secondary_title || a.layout != b.layout ||
      a.children.size() != b.children.size()) {
    return false;
  }
  for (size_t i = 0; i < a.children.size(); ++i) {
    if (!SameTree(a.children[i], b.children[i])) {
      return false;
    }
  }
  return true;
}

bool SameList(const std::vector<PhiImportBookmark>& a,
              const std::vector<PhiImportBookmark>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (!SameTree(a[i], b[i])) {
      return false;
    }
  }
  return true;
}

// Same profiles, names, Spaces and items: what the user saw is what would
// run.
bool SamePlan(const PhiArcMigrationPlan& a, const PhiArcMigrationPlan& b) {
  if (a.profiles.size() != b.profiles.size() ||
      a.favorite_count != b.favorite_count ||
      a.bookmark_count != b.bookmark_count) {
    return false;
  }
  for (size_t i = 0; i < a.profiles.size(); ++i) {
    const PhiArcMigrationPlan::Profile& x = a.profiles[i];
    const PhiArcMigrationPlan::Profile& y = b.profiles[i];
    if (x.source_directory != y.source_directory ||
        x.display_name != y.display_name ||
        x.spaces.size() != y.spaces.size() ||
        !SameList(x.favorites, y.favorites)) {
      return false;
    }
    for (size_t j = 0; j < x.spaces.size(); ++j) {
      const PhiArcSpace& s = x.spaces[j];
      const PhiArcSpace& t = y.spaces[j];
      if (s.id != t.id || s.title != t.title ||
          s.icon_emoji != t.icon_emoji || s.icon_name != t.icon_name ||
          s.color_hex != t.color_hex || !SameTree(s.root, t.root)) {
        return false;
      }
    }
  }
  return true;
}

// The live preview window that `owner` names, or null when it went away
// (it may be destroyed during a confirmation).
PhiMigrationWindow* LiveWindow(HWND owner) {
  PhiMigrationWindow* window = PhiMigrationWindow::Current();
  return window && ::IsWindow(owner) && window->hwnd() == owner ? window
                                                                : nullptr;
}

}  // namespace

PhiMigrationStartResult PhiCoordinator::StartArcMigration(
    PhiArcMigrationSelection selection,
    PhiMigrationSnapshot shown,
    HWND owner,
    HWND invoker) {
  const PhiArcMigrationPlan seen = PhiPlanArcMigration(
      shown.sidebar, shown.arc_profiles, shown.taken_names, selection);
  // A running Arc keeps each profile's cookie store locked, and the
  // importer would leave the cookies out without a word (PHI-2466): ask to
  // quit Arc first. Asked before the revalidation below, which reads Arc's
  // files again after this alert's modal loop.
  bool without_cookies = false;
  for (;;) {
    std::vector<std::string> locked;
    for (const PhiArcMigrationPlan::Profile& profile : seen.profiles) {
      if (PhiImportCookiesLocked(PhiImportSource::kArc,
                                 profile.source_directory)) {
        locked.push_back(profile.source_directory);
      }
    }
    if (locked.empty()) {
      break;
    }
    LOG(INFO) << "[ArcMigration] Arc's cookie store is locked for "
              << locked.size() << " profile(s): asking to quit Arc";
    const int choice = PhiAlert(
        ::IsWindow(invoker) ? invoker : nullptr,
        PhiStr("app.browserMigration.win.arcOpen.title"),
        PhiStr("app.browserMigration.win.arcOpen.message"),
        {{PhiStr("oobe.importBrowserData.windows.cookiesLocked.retryButton"),
          PhiAlertRole::kPrimary},
         {PhiStr("oobe.importBrowserData.windows.cookiesLocked."
                 "withoutCookiesButton"),
          PhiAlertRole::kSecondary},
         {PhiStr("prompt.cancel"), PhiAlertRole::kSecondary}},
        /*default_index=*/0, /*cancel_index=*/2);
    if (choice == 0) {
      continue;  // Try Again.
    }
    if (choice != 1) {
      LOG(INFO) << "[ArcMigration] cancelled: Arc is still running";
      return PhiMigrationStartResult::kCancelled;
    }
    LOG(INFO) << "[ArcMigration] the user chose to migrate without cookies";
    without_cookies = true;
    break;
  }
  PhiMigrationSnapshot fresh;
  PhiMigrationStartResult result =
      RevalidateArcMigration(shown.account_id, invoker, &fresh);
  if (result != PhiMigrationStartResult::kStarted) {
    return result;
  }
  auto refresh = [owner](PhiMigrationSnapshot snapshot) {
    if (PhiMigrationWindow* window = LiveWindow(owner)) {
      window->Refresh(std::move(snapshot));
    }
    return PhiMigrationStartResult::kStale;
  };
  PhiArcMigrationSelection kept =
      PhiArcKeepPresent(std::move(selection), fresh.sidebar);
  PhiArcMigrationPlan plan = PhiPlanArcMigration(
      fresh.sidebar, fresh.arc_profiles, fresh.taken_names, kept);
  // A Space added or removed in Arc changes the list the user ticked from,
  // even when the ticked part is the same: show it before running.
  if (plan.profiles.empty() || !SamePlan(plan, seen) ||
      PhiArcSelectAll(fresh.sidebar).ticked_space_ids !=
          PhiArcSelectAll(shown.sidebar).ticked_space_ids) {
    return refresh(std::move(fresh));
  }
  // What the summary said would be created: a profile an earlier run made
  // that changed since (now taken as another profile, or no longer) shows
  // before running.
  const PhiArcJournalCounts said = PhiArcCountAgainstJournal(
      seen, shown.journal, shown.existing_profiles, shown.existing_spaces,
      shown.profile_spaces);
  const PhiArcJournalCounts now = PhiArcCountAgainstJournal(
      plan, fresh.journal, fresh.existing_profiles, fresh.existing_spaces,
      fresh.profile_spaces);
  if (said.profiles_new != now.profiles_new ||
      said.spaces_new != now.spaces_new ||
      said.spaces_already != now.spaces_already) {
    return refresh(std::move(fresh));
  }
  PhiArcJournal journal = std::move(fresh.journal);
  if (fresh.MigratedBefore(kept)) {
    // The Mac's rerun confirmation: a second run makes a second set of what
    // an earlier run already brought over (only asked when a ticked Space
    // is one of those).
    // Owned by the browser window, as before the preview existed: an alert
    // owned by the preview would be destroyed with it (an account switch
    // closes the preview) and leave this loop waiting. The preview ignores
    // a second Start meanwhile.
    const int again = PhiAlert(
        ::IsWindow(invoker) ? invoker : nullptr,
        PhiStrF("app.browserMigration.rerun.title", {L"Arc"}).c_str(),
        PhiStr("app.browserMigration.rerun.message"),
        {{PhiStr("app.browserMigration.rerun.confirmButton"),
          PhiAlertRole::kPrimary},
         {PhiStr("app.browserMigration.rerun.cancelButton"),
          PhiAlertRole::kSecondary}},
        /*default_index=*/-1, /*cancel_index=*/1);
    if (again != 0) {
      LOG(INFO) << "[ArcMigration] the user kept the earlier migration";
      return PhiMigrationStartResult::kCancelled;
    }
    // The alert ran a modal loop: check again what it may have changed on
    // Phi's side (account, window, a run started, profile names). Arc's
    // files were read just before the alert and are not read again.
    result = RecheckArcMigrationState(shown.account_id, invoker);
    if (result != PhiMigrationStartResult::kStarted) {
      return result;
    }
    PhiMigrationSnapshot after = fresh;
    after.taken_names = ArcMigrationTakenNames();
    PhiArcMigrationPlan again_plan = PhiPlanArcMigration(
        after.sidebar, after.arc_profiles, after.taken_names, kept);
    if (again_plan.profiles.empty() || !SamePlan(again_plan, plan)) {
      return refresh(std::move(after));
    }
    plan = std::move(again_plan);
  }
  if (!arc_migration_) {
    arc_migration_ = std::make_unique<PhiArcMigration>(*this);
  }
  arc_migration_account_ = data_account_;
  if (!arc_migration_->Start(std::move(plan), std::move(journal))) {
    return PhiMigrationStartResult::kBusy;
  }
  arc_migration_history_limit_ = kept.history_limit;
  arc_migration_without_cookies_ = without_cookies;
  // Settings locks the pinned-tab scope while the run goes.
  NotifySettingsObservers(PhiSettingsChange::kPreferences);
  return PhiMigrationStartResult::kStarted;
}

bool PhiCoordinator::ArcMigrationRunning() const {
  return arc_migration_ && arc_migration_->running();
}

base::DictValue PhiCoordinator::ArcMigrationLastReport() const {
  return arc_migration_report_account_ == data_account_
             ? arc_migration_report_.Clone()
             : base::DictValue();
}

bool PhiCoordinator::ArcMigrationAvailable() const {
  return !ArcMigrationRunning() && PhiArcSidebarAvailable();
}

// --- The posted continuations ------------------------------------------------

void PhiCoordinator::PostArcMigrationStep(std::function<void()> step) {
  arc_migration_steps_.push_back(std::move(step));
  if (arc_migration_steps_.size() == 1 &&
      (!msg_hwnd_ ||
       !::SetTimer(msg_hwnd_, kArcMigrationStepTimer, 1, nullptr))) {
    LOG(ERROR) << "[ArcMigration] no message window to post a step to";
  }
}

void PhiCoordinator::RunArcMigrationSteps() {
  // Steps posted while these run go to the next turn.
  std::vector<std::function<void()>> steps;
  steps.swap(arc_migration_steps_);
  for (std::function<void()>& step : steps) {
    step();
  }
}

// --- Profiles and Spaces -------------------------------------------------------

void PhiCoordinator::ArcMigrationRequestProfile(
    const std::string& display_name) {
  // From the message loop: this may be called from inside OnProfileCreated,
  // the framework's own callback.
  PostArcMigrationStep([this, display_name] {
    if (!profile_service_) {
      if (arc_migration_) {
        arc_migration_->OnProfileCreated(display_name, std::string());
      }
      return;
    }
    PendingProfile pending;
    pending.display_name = display_name;
    pending.then = PendingProfile::Then::kArcMigration;
    RequestProfile(std::move(pending));
  });
}

void PhiCoordinator::ArcMigrationProfileCreated(const std::string& display_name,
                                                const std::string& profile_id) {
  PostArcMigrationStep([this, display_name, profile_id] {
    if (arc_migration_) {
      arc_migration_->OnProfileCreated(display_name, profile_id);
    }
  });
}

std::vector<std::pair<std::string, std::string>>
PhiCoordinator::ArcMigrationProfiles() {
  std::vector<std::pair<std::string, std::string>> out;
  if (!profile_service_) {
    return out;
  }
  for (const PhiProfileSummary& profile : profile_service_->Profiles()) {
    if (!preferences_.IsAgentProfile(profile.id, profile.name)) {
      out.emplace_back(profile.id, profile.name);
    }
  }
  return out;
}

bool PhiCoordinator::ArcMigrationHasSpace(const std::string& space_id,
                                          const std::string& profile_id) {
  // In the model and in the store: a Space only in memory is not there.
  const model::Space* space = space_manager_->Find(space_id);
  return space && space->profile_id == profile_id &&
         local_store_.FindSpace(space_id) != nullptr;
}

std::vector<std::string> PhiCoordinator::ArcMigrationSpacesOf(
    const std::string& profile_id) {
  std::vector<std::string> out;
  for (const model::Space& space : space_manager_->spaces()) {
    if (space.profile_id == profile_id) {
      out.push_back(space.id);
    }
  }
  for (const model::Space& space : space_manager_->hidden_spaces()) {
    if (space.profile_id == profile_id) {
      out.push_back(space.id);
    }
  }
  return out;
}

std::set<std::string> PhiCoordinator::ArcMigrationAllProfileIds() {
  std::set<std::string> out;
  if (!profile_service_) {
    return out;
  }
  for (const PhiProfileSummary& profile : profile_service_->AllProfiles()) {
    out.insert(profile.id);
  }
  return out;
}

bool PhiCoordinator::ArcMigrationProfileHasData(
    const std::string& profile_id) {
  // What CleanUpOrphanedProfileData removes, or keeps on an account with
  // sync state.
  for (const model::Space& space : space_manager_->spaces()) {
    if (space.profile_id == profile_id) {
      return true;
    }
  }
  for (const model::Space& space : space_manager_->hidden_spaces()) {
    if (space.profile_id == profile_id) {
      return true;
    }
  }
  for (const auto& [guid, row] : local_store_.tabs()) {
    if (row.profile_id == profile_id &&
        row.type == store::RowType::kPinnedTab && !row.space_id) {
      return true;
    }
  }
  return false;
}

bool PhiCoordinator::ArcMigrationProfilePersisted(
    const std::string& profile_id) {
  // Chromium's list of profiles (profile.info_cache in Local State), as on
  // disk: a profile not there yet is lost if Phi is closed now, and its id
  // handed to the next profile created.
  std::string bytes;
  if (profile_id.empty() || user_data_dir_.empty() ||
      PhiReadFile(user_data_dir_ + L"\\Local State", &bytes) !=
          PhiReadStatus::kOk) {
    return false;  // Also mid-replace: the next poll reads again.
  }
  std::optional<base::DictValue> state =
      base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
  const base::DictValue* cache =
      state ? state->FindDictByDottedPath("profile.info_cache") : nullptr;
  return cache && cache->FindDict(profile_id) != nullptr;
}

void PhiCoordinator::ArcMigrationAwaitPersisted(const std::string& profile_id) {
  arc_migration_persist_profile_ = profile_id;
  arc_migration_persist_tries_ = 0;
  if (!msg_hwnd_ || !::SetTimer(msg_hwnd_, kArcMigrationPersistTimer,
                                kArcMigrationPersistPollMs, nullptr)) {
    LOG(ERROR) << "[ArcMigration] no message window to wait on";
    PostArcMigrationStep([this, profile_id] {
      if (arc_migration_) {
        arc_migration_->OnProfilePersisted(profile_id, false);
      }
    });
  }
}

void PhiCoordinator::PollArcMigrationPersisted() {
  const std::string id = arc_migration_persist_profile_;
  const bool saved = data_account_ == arc_migration_account_ &&
                     ArcMigrationProfilePersisted(id);
  if (!saved && ++arc_migration_persist_tries_ < kArcMigrationPersistTries &&
      data_account_ == arc_migration_account_) {
    return;
  }
  ::KillTimer(msg_hwnd_, kArcMigrationPersistTimer);
  arc_migration_persist_profile_.clear();
  LOG(INFO) << "[ArcMigration] profile " << id
            << (saved ? " saved by Chromium" : " not saved in time");
  if (arc_migration_) {
    arc_migration_->OnProfilePersisted(id, saved);
  }
}

bool PhiCoordinator::ArcMigrationSaveJournal(const PhiArcJournal& journal,
                                             uint64_t seq) {
  // The run belongs to the account it started on: once the user switched,
  // the save is refused and the run stops before writing to the new one.
  if (data_account_ != arc_migration_account_) {
    LOG(WARNING) << "[ArcMigration] the account changed: stopping";
    return false;
  }
  const std::wstring path = ArcMigrationJournalPath();
  if (path.empty() || !msg_hwnd_) {
    return false;
  }
  // Off the UI thread (#37 review): a large journal takes tens of
  // milliseconds to write and flush, about twice per Space.
  if (!EnsureArcJournalWriter()) {
    return false;
  }
  arc_journal_writer_->Post(path, journal, seq);
  ::SetTimer(msg_hwnd_, kArcJournalPollTimer, kArcJournalPollMs, nullptr);
  return true;
}

bool PhiCoordinator::EnsureArcJournalWriter() {
  if (!msg_hwnd_) {
    return false;
  }
  if (!arc_journal_writer_) {
    const HWND hwnd = msg_hwnd_;
    arc_journal_writer_ = std::make_unique<PhiArcJournalWriter>([hwnd] {
      // A full message queue is retried briefly, since a lost notice would
      // leave the run waiting for good (the poll timer is the fallback). A
      // window that is gone never takes it: no retry, so a write still
      // queued then costs no wait (PHI-2465).
      for (int i = 0; i < 50; ++i) {
        if (::PostMessageW(hwnd, kArcJournalSavedMessage, 0, 0)) {
          return;
        }
        if (::GetLastError() == ERROR_INVALID_WINDOW_HANDLE ||
            !::IsWindow(hwnd)) {
          return;
        }
        ::Sleep(20);
      }
      LOG(ERROR) << "[ArcMigration] journal notice not posted";
    });
  }
  return true;
}

void PhiCoordinator::TakeArcJournalResults() {
  if (!arc_journal_writer_) {
    return;
  }
  if (!arc_migration_ || !arc_migration_->running()) {
    ::KillTimer(msg_hwnd_, kArcJournalPollTimer);
  }
  // What waits on these writes runs now: not once the user switched to
  // another account (it would land there), nor once Phi is closing (after
  // the shutdown flush, nothing it records would be written).
  const bool go_on = data_account_ == arc_migration_account_ &&
                     phase_ < AppPhase::kClosing;
  if (!go_on) {
    LOG(WARNING) << "[ArcMigration] account changed or closing: stopping";
  }
  for (const PhiArcJournalWriter::Result& result :
       arc_journal_writer_->TakeResults()) {
    if (result.seq == 0) {
      continue;  // SettleArcMigrationHistory's: no run waits on it.
    }
    if (arc_migration_) {
      arc_migration_->OnJournalSaved(result.seq, result.ok && go_on);
    }
  }
}

bool PhiCoordinator::ArcMigrationCreateSpace(const std::string& space_id,
                                             const std::string& name,
                                             const std::string& profile_id,
                                             const std::string& icon,
                                             const std::string& theme_id) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return false;
  // spaces.create's write (phi_verbs_spaces.cc) without its analytics: a
  // migrated Space is not one the user made in the create form.
  if (profile_id.empty() || space_id.empty() ||
      space_manager_->Find(space_id) ||
      preferences_.IsAgentProfile(profile_id, ProfileDisplayName(profile_id))) {
    return false;
  }
  const std::string& id = space_id;
  std::string stored_icon = icon;
  if (!PhiIconIsValid(stored_icon)) {
    const auto& catalog = PhiIconCatalogAll();
    stored_icon =
        catalog.empty()
            ? std::string(kPhiDefaultSpaceIcon)
            : "phi:" + std::string(
                           catalog[base::RandGenerator(catalog.size())].id);
  }
  model::Space space{id, name, profile_id, stored_icon};
  if (!theme_id.empty()) {
    space.color_hex = PhiThemeOverlayHex(theme_id);
  }
  mutable_spaces_model().spaces.push_back(std::move(space));
  // Now: the bookmarks and pins that follow need the Space's store row.
  SaveNow(StoreDomain::kSpaces);
  if (!local_store_.FindSpace(id)) {
    // Not stored: take it back out of the model, so nothing lands in it and
    // a later run creates it again.
    auto& spaces = mutable_spaces_model().spaces;
    spaces.erase(std::remove_if(spaces.begin(), spaces.end(),
                                [&id](const model::Space& s) {
                                  return s.id == id;
                                }),
                 spaces.end());
    NoteSpaceListChanged();
    return false;
  }
  if (!theme_id.empty()) {
    SetSpaceTheme(id, theme_id);
  }
  RebuildSpacePalettes();
  NoteSpaceListChanged();
  return true;
}

// --- Browser data: a window per profile, the Arc import into it ------------------

void PhiCoordinator::ArcMigrationOpenWindow(const std::string& profile_id,
                                            const std::string& space_id) {
  PostArcMigrationStep([this, profile_id, space_id] {
    if (!arc_migration_ || arc_migration_->awaited_window_space() != space_id) {
      return;
    }
    if (!framework_ || !CanUseBrowser()) {
      arc_migration_->OnWindowReady(space_id, 0);
      return;
    }
    // A shell of its own, behind the user's window and never activated
    // (spaces.openTab's background open); FinishRequestedSpaceBrowser
    // reports it. The framework has no failure callback, so a deadline
    // ends the wait.
    PendingCreation creation;
    creation.space_id = space_id;
    creation.background = true;
    creation.arc_migration = true;
    LOG(INFO) << "[ArcMigration] opening a window for the browser data";
    if (msg_hwnd_) {
      ::SetTimer(msg_hwnd_, kArcMigrationWindowTimer,
                 kArcMigrationWindowTimeoutMs, nullptr);
    }
    RequestSpaceBrowser(profile_id, std::move(creation));
  });
}

void PhiCoordinator::NoteArcMigrationWindow(BrowserId browser,
                                            const std::string& space_id) {
  // Inside the new browser's creation announcement: too early to start an
  // import in it, so the migration hears of it a turn later.
  if (msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kArcMigrationWindowTimer);
  }
  const int64_t window = browser.value;
  PostArcMigrationStep([this, space_id, window] {
    if (arc_migration_) {
      arc_migration_->OnWindowReady(space_id, window);
    }
  });
}

void PhiCoordinator::OnArcMigrationWindowTimeout() {
  if (!arc_migration_) {
    return;
  }
  const std::string space = arc_migration_->awaited_window_space();
  if (!space.empty()) {
    LOG(WARNING) << "[ArcMigration] the browser-data window never came";
    arc_migration_->OnWindowReady(space, 0);
  }
}

void PhiCoordinator::ArcMigrationImportData(
    int64_t window_id,
    const std::string& profile_id,
    const std::string& space_id,
    const std::string& source_directory,
    bool with_history,
    bool with_rest) {
  PostArcMigrationStep([this, window_id, profile_id, space_id,
                        source_directory, with_history, with_rest] {
    if (!arc_migration_ || !arc_migration_->running()) {
      return;
    }
    // Import from another browser ▸ Arc's own run (StartBrowserImport):
    // history, cookies (when Arc's key allows) and extensions; Arc's
    // bookmarks are the sidebar the migration already landed.
    PhiImportRequest request;
    request.from_arc_migration = true;
    request.history_limit = arc_migration_history_limit_;
    request.target.profile_id = profile_id;
    request.target.space_id = space_id;
    request.target.window_id = window_id;
    request.sources = {PhiImportSource::kArc};
    std::vector<PhiImportDataType> types =
        PhiImportOfferedTypes(PhiImportSource::kArc);
    std::erase(types, PhiImportDataType::kBookmarks);
    if (arc_migration_without_cookies_) {
      std::erase(types, PhiImportDataType::kCookies);
    }
    if (!with_rest) {
      // History alone: cookies and extensions came with an earlier import.
      std::erase_if(types, [](PhiImportDataType type) {
        return type != PhiImportDataType::kHistory;
      });
    }
    if (!with_history) {
      std::erase(types, PhiImportDataType::kHistory);
      if (types.empty()) {
        // History was all there was to bring, and it is in already.
        PostArcMigrationStep([this] {
          if (arc_migration_) {
            arc_migration_->OnDataImported(true);
          }
        });
        return;
      }
    }
    request.types[PhiImportSource::kArc] = types;
    PhiArcSpace source;
    source.profile_directory = source_directory;
    request.arc_space = std::move(source);
    if (types.empty() || !StartBrowserImport(request)) {
      LOG(WARNING) << "[ArcMigration] the Arc import did not start";
      PostArcMigrationStep([this] {
        if (arc_migration_) {
          arc_migration_->OnDataImported(false, /*started=*/false);
        }
      });
    }
  });
}

void PhiCoordinator::ArcMigrationProbeHistory(const std::string& profile_id,
                                              double before) {
  const uint64_t probe = ++arc_history_probe_;
  if (msg_hwnd_) {
    ::SetTimer(msg_hwnd_, kArcHistoryProbeTimer, kArcHistoryProbeTimeoutMs,
               nullptr);
  }
  PhiHistoryQuery query;
  query.kind = "visits";
  query.begin = 0;
  query.end = std::min(before, PhiArcNowSeconds());
  query.limit = 1;
  PhiHistoryService::Get().Query(
      profile_id, query, [this, probe](const PhiHistoryResults& page) {
        PhiArcMigration::HistoryProbe result =
            PhiArcMigration::HistoryProbe::kUnknown;
        if (page.status == PhiHistoryStatus::kOk) {
          result = page.visits.empty()
                       ? PhiArcMigration::HistoryProbe::kEmpty
                       : PhiArcMigration::HistoryProbe::kFound;
        } else {
          LOG(WARNING) << "[ArcMigration] history probe status "
                       << static_cast<int>(page.status);
        }
        PostArcMigrationStep([this, probe, result] {
          if (probe != arc_history_probe_) {
            return;  // Timed out, or a newer probe asked since.
          }
          ++arc_history_probe_;
          if (msg_hwnd_) {
            ::KillTimer(msg_hwnd_, kArcHistoryProbeTimer);
          }
          if (arc_migration_) {
            arc_migration_->OnHistoryProbed(result);
          }
        });
      });
}

void PhiCoordinator::OnArcHistoryProbeTimeout() {
  ++arc_history_probe_;  // A late reply is ignored.
  LOG(WARNING) << "[ArcMigration] the history probe never answered";
  if (arc_migration_) {
    arc_migration_->OnHistoryProbed(PhiArcMigration::HistoryProbe::kUnknown);
  }
}

void PhiCoordinator::SettleArcMigrationHistory() {
  std::vector<std::string> dirs = std::move(arc_history_unsettled_);
  arc_history_unsettled_.clear();
  // A run going now writes the whole journal itself (and probes what is
  // still unsettled); another account's journal is not this one.
  if (dirs.empty() || (arc_migration_ && arc_migration_->running()) ||
      data_account_ != arc_history_unsettled_account_ ||
      phase_ >= AppPhase::kClosing) {
    return;
  }
  const std::wstring path = ArcMigrationJournalPath();
  PhiArcJournal journal;
  if (path.empty() ||
      PhiLoadArcJournal(path, &journal) != PhiArcJournalLoad::kOk) {
    return;
  }
  bool changed = false;
  for (const std::string& dir : dirs) {
    auto it = journal.profiles.find(dir);
    if (it != journal.profiles.end() &&
        it->second.data == PhiArcJournalProfile::Data::kDone &&
        it->second.history_at > 0) {
      it->second.history_at = 0;
      changed = true;
    }
  }
  // Only into an idle writer: queued behind a run's write for the same
  // file, it would be merged into it.
  if (!changed || !EnsureArcJournalWriter() ||
      !arc_journal_writer_->Flush(0)) {
    return;
  }
  LOG(INFO) << "[ArcMigration] imported history settled on disk";
  // seq 0: no run waits on it (TakeArcJournalResults).
  arc_journal_writer_->Post(path, std::move(journal), 0);
}

void PhiCoordinator::NoteArcMigrationImportDone(bool success,
                                                bool started,
                                                bool cookies_skipped) {
  PostArcMigrationStep([this, success, started, cookies_skipped] {
    if (arc_migration_) {
      arc_migration_->OnDataImported(success, started, cookies_skipped);
    }
  });
}

void PhiCoordinator::ArcMigrationSettleWindow(int64_t window_id) {
  // Left open on purpose (phi_arc_migration.h): closing a new profile's only
  // window shuts the profile down while its cookies are still being written
  // and its extensions are still installing ("Extension import aborted
  // (profile shutting down)" on gmk, 2026-12-04). It stays where it was
  // shown, behind the user's window, on the profile's first migrated Space.
  LOG(INFO) << "[ArcMigration] browser data imported; window " << window_id
            << " stays open on the profile's first Space";
}

// --- Progress and the report --------------------------------------------------------

void PhiCoordinator::ArcMigrationProgress(
    const PhiArcMigration::Progress& progress) {
  PhiShellWindow* focused = FocusedUserController();
  if (!focused || !focused->shell_hwnd()) {
    return;
  }
  const std::wstring position =
      PhiStrF("app.browserMigration.run.unitPositionProfile",
              {PhiFormatNumber(static_cast<long long>(progress.index)),
               PhiFormatNumber(static_cast<long long>(progress.count))});
  const std::wstring what =
      progress.stage == PhiArcMigration::Progress::Stage::kCreating
          ? PhiStrF("app.browserMigration.run.creatingUnit",
                    {W(progress.profile_name)})
          : PhiStrF("oobe.importBrowserData.progress.importingBrowser",
                    {L"Arc"}) +
                L" · " + W(progress.profile_name);
  PhiShowToast(focused->shell_hwnd(), Palette(),
               PhiStr("app.browserMigration.run.heading"),
               what + L" · " + position, kProgressToastMs);
}

void PhiCoordinator::ArcMigrationFinished(PhiArcMigration::Report report) {
  base::DictValue props;
  props.Set("source_browser", "arc");
  props.Set("profiles_created", report.profiles_created);
  props.Set("spaces_created", report.spaces_created);
  CaptureAnalytics(kAnalyticsModuleImport, kEventBrowserMigrationFinished,
                   std::move(props));
  if (report.profiles_created > 0) {
    RecordArcMigration(report);
  }
  arc_history_unsettled_ = report.history_unsettled;
  arc_history_unsettled_account_ = arc_migration_account_;
  if (!arc_history_unsettled_.empty() && msg_hwnd_) {
    ::SetTimer(msg_hwnd_, kArcHistorySettleTimer,
               static_cast<UINT>(kPhiArcHistorySettleSeconds * 1000), nullptr);
  }
  arc_migration_report_account_ = arc_migration_account_;
  arc_migration_report_ = base::DictValue();
  arc_migration_report_.Set("profilesCreated", report.profiles_created);
  arc_migration_report_.Set("spacesCreated", report.spaces_created);
  arc_migration_report_.Set("profilesReused", report.profiles_reused);
  arc_migration_report_.Set("spacesReused", report.spaces_reused);
  arc_migration_report_.Set("alreadyPresent", report.already_present);
  arc_migration_report_.Set("removedSince", report.removed_since);
  arc_migration_report_.Set("pinScopeChanged", report.pin_scope_changed);
  arc_migration_report_.Set("journalFailed", report.journal_failed);
  arc_migration_report_.Set("problems", report.problems);
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kProfiles);
  NotifySettingsObservers(PhiSettingsChange::kPreferences);  // Scope unlocked.
  // The report belongs to the account the run started on: after a switch
  // it is kept for that account's agents, not shown in another's windows.
  if (data_account_ != arc_migration_account_) {
    return;
  }
  // The progress toast gives way to the finished state at once.
  if (PhiShellWindow* focused = FocusedUserController()) {
    PhiShowToast(focused->shell_hwnd(), Palette(),
                 PhiStr("app.browserMigration.report.heading"),
                 std::wstring(), kDoneToastMs);
  }
  // Compared with the account this run started on, not with a later run's.
  PostArcMigrationStep([this, account = arc_migration_account_,
                        report = std::move(report)] {
    if (data_account_ == account) {
      ShowArcMigrationReport(report);
    }
  });
}

void PhiCoordinator::ShowArcMigrationReport(
    const PhiArcMigration::Report& report) {
  // Bookmarks and pinned tabs this run added (a rerun adds only these).
  int added = 0;
  for (const PhiArcMigration::ProfileOutcome& profile : report.profiles) {
    added += profile.pins_added;
    for (const PhiArcMigration::SpaceOutcome& space : profile.spaces) {
      added += space.bookmarks_saved;
    }
  }
  std::wstring message;
  if (report.profiles_created > 0 || report.spaces_created > 0) {
    message = PhiStrF(
        "app.browserMigration.report.summaryCreated",
        {PhiStrN("app.browserMigration.report.profileCount",
                 report.profiles_created),
         PhiStrN("app.browserMigration.report.spaceCount",
                 report.spaces_created)});
  } else if (added > 0) {
    message =
        PhiStrN("app.browserMigration.report.summaryAddedMissing", added);
  } else {
    message = PhiStr("app.browserMigration.report.summaryNothingCreated");
  }
  // A rerun: what was there already, what the user removed since.
  if (report.already_present > 0) {
    message += L"\n" + PhiStrF("app.browserMigration.report.alreadyPresent",
                               {PhiFormatNumber(static_cast<long long>(
                                   report.already_present))});
  }
  if (report.removed_since > 0) {
    message += L"\n" + PhiStrF("app.browserMigration.report.removedSince",
                               {PhiFormatNumber(static_cast<long long>(
                                   report.removed_since))});
  }
  // What did not come across, one line each (the Mac's problem card).
  std::vector<std::wstring> lines;
  if (report.journal_failed) {
    lines.push_back(PhiStr("app.browserMigration.report.journalFailed"));
  }
  if (report.pin_scope_changed) {
    lines.push_back(PhiStr("app.browserMigration.report.pinScopeChanged"));
  }
  for (const PhiArcMigration::ProfileOutcome& profile : report.profiles) {
    if (profile.lost) {
      lines.push_back(Line(W(profile.display_name),
                           PhiStr("app.browserMigration.report.profileLost")));
      continue;
    }
    if (profile.reassigned) {
      lines.push_back(
          Line(W(profile.display_name),
               PhiStr("app.browserMigration.report.profileReassigned")));
      continue;
    }
    if (profile.unresolved) {
      lines.push_back(
          Line(W(profile.display_name),
               PhiStr("app.browserMigration.report.profileUnresolved")));
      continue;
    }
    if (profile.profile_id.empty()) {
      lines.push_back(
          Line(W(profile.display_name),
               PhiStr("app.browserMigration.report.profileNotCreated")));
      continue;
    }
    for (const PhiArcMigration::SpaceOutcome& space : profile.spaces) {
      const std::wstring subject =
          Subject(profile.display_name, W(space.title));
      if (space.removed_since) {
        continue;
      }
      if (space.space_id.empty()) {
        lines.push_back(Line(
            subject, PhiStr("app.browserMigration.report.spaceNotCreated")));
      } else if (space.bookmarks_failed >= space.bookmarks_in_source &&
                 space.bookmarks_failed > 0) {
        lines.push_back(Line(
            subject, PhiStr("app.browserMigration.report.bookmarksNoneSaved")));
      } else if (space.bookmarks_failed > 0) {
        lines.push_back(Line(
            subject,
            PhiStrN("app.browserMigration.report.bookmarkCount",
                    space.bookmarks_in_source - space.bookmarks_failed)));
      }
    }
    if (profile.pins_failed > 0) {
      lines.push_back(Line(
          Subject(profile.display_name,
                  PhiStr("app.browserMigration.report.labelPinnedTabs")),
          PhiStrF("app.browserMigration.report.pinnedTabsDropped",
                  {PhiFormatNumber(static_cast<long long>(profile.pins_failed)),
                   PhiFormatNumber(
                       static_cast<long long>(profile.pins_in_source))})));
    }
    if (profile.cookies_skipped) {
      lines.push_back(
          Line(W(profile.display_name),
               PhiStr("app.browserMigration.win.report.cookiesSkipped")));
    }
    if (profile.data == PhiArcMigration::DataOutcome::kFailed) {
      lines.push_back(Line(
          Subject(profile.display_name,
                  PhiStr("app.browserMigration.report."
                         "labelBrowserDataAndExtensions")),
          PhiStr("app.browserMigration.report.browserDataFailed")));
    }
  }
  if (report.favorites_left_behind > 0) {
    lines.push_back(PhiStrN("app.browserMigration.report.pinnedTabsLeftBehind",
                            report.favorites_left_behind));
  }
  if (report.problems > 0) {
    message += L"\n" + PhiStrN("app.browserMigration.report.summaryProblems",
                               report.problems);
  }
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i == kMaxReportLines) {
      message += L"\n…";
      break;
    }
    message += (i == 0 ? L"\n\n" : L"\n") + lines[i];
  }

  PhiShellWindow* focused = FocusedUserController();
  HWND owner = focused ? focused->shell_hwnd() : nullptr;
  std::vector<PhiAlertAction> actions;
  const bool can_go = !report.first_space_id.empty() && focused &&
                      space_manager_->Find(report.first_space_id);
  if (can_go) {
    actions.push_back({PhiStrF("app.browserMigration.report.goToSpaceButton",
                               {W(report.first_space_title)}),
                       PhiAlertRole::kPrimary});
  }
  actions.push_back({PhiStr("app.browserMigration.report.doneButton"),
                     can_go ? PhiAlertRole::kSecondary
                            : PhiAlertRole::kPrimary});
  const int done_index = can_go ? 1 : 0;
  const int choice =
      PhiAlert(owner, PhiStr("app.browserMigration.report.heading"),
               message.c_str(), actions, /*default_index=*/0, done_index);
  if (can_go && choice == 0) {
    // The window may have gone while the alert was up.
    if (PhiShellWindow* now = FocusedUserController()) {
      if (space_manager_->Find(report.first_space_id)) {
        RequestSwitchSpace(now->slot().value, report.first_space_id);
      }
    }
  }
}

// --- Migrated before? ----------------------------------------------------------------

std::wstring PhiCoordinator::ArcMigrationMarkerPath() {
  return ArcMigrationMarkerPath(data_account_);
}

std::wstring PhiCoordinator::ArcMigrationMarkerPath(
    const std::string& account) {
  // Per account, as the Mac keeps its migrated-sources list.
  std::wstring dir = PhiEnsureAccountDir(user_data_dir_, account);
  if (dir.empty()) {
    dir = user_data_dir_;
  }
  return dir.empty() ? std::wstring() : dir + kMarkerFile;
}

std::wstring PhiCoordinator::ArcMigrationJournalPath() {
  std::wstring dir = PhiEnsureAccountDir(user_data_dir_, data_account_);
  if (dir.empty()) {
    dir = user_data_dir_;
  }
  return dir.empty() ? std::wstring() : PhiArcJournalPath(dir);
}

std::set<std::string> PhiCoordinator::ArcMigratedSpaceIds(
    const PhiArcSidebar& sidebar,
    const PhiArcMigrationPlan& full_plan) {
  std::set<std::string> migrated;
  // The Mac warns only when the account has more than one Space: with a
  // lone Space left nothing of an earlier migration would be doubled.
  if (space_manager_->spaces().size() <= 1) {
    return migrated;
  }
  std::string marker;
  const std::wstring path = ArcMigrationMarkerPath();
  if (!path.empty() && PhiReadFileBytes(path, &marker)) {
    // One line per run (RecordArcMigration). A "v2" line names the Arc
    // Spaces it brought over; an older line does not, so it counts for
    // every Space, as before.
    // A line is tab-separated: "arc", the time, then (v2) "v2", profile ids
    // and "space:<Arc id>" fields.
    size_t start = 0;
    while (start < marker.size()) {
      size_t end = marker.find('\n', start);
      if (end == std::string::npos) {
        end = marker.size();
      }
      std::vector<std::string> fields;
      size_t field_start = start;
      while (field_start <= end) {
        size_t tab = marker.find('\t', field_start);
        if (tab == std::string::npos || tab > end) {
          tab = end;
        }
        std::string field(base::TrimWhitespaceASCII(
            marker.substr(field_start, tab - field_start), base::TRIM_ALL));
        if (!field.empty()) {
          fields.push_back(std::move(field));
        }
        field_start = tab + 1;
      }
      start = end + 1;
      if (fields.empty()) {
        continue;
      }
      if (fields.size() < 3 || fields[2] != "v2") {
        for (const PhiArcSpace& space : sidebar.spaces) {
          migrated.insert(space.id);
        }
        return migrated;
      }
      for (const std::string& field : fields) {
        if (field.rfind("space:", 0) == 0) {
          migrated.insert(field.substr(6));
        }
      }
    }
  }
  // No record of it (another device's migration, synced; or one from before
  // the record existed): a Phi profile named after the Arc profile holds a
  // Space named after the Arc Space.
  for (const PhiArcMigrationPlan::Profile& planned : full_plan.profiles) {
    for (const PhiProfileSummary& profile : profile_service_->Profiles()) {
      if (!IsNameOrNumbered(profile.name, planned.source_name)) {
        continue;
      }
      for (const model::Space& space : space_manager_->spaces()) {
        if (space.profile_id != profile.id) {
          continue;
        }
        for (const PhiArcSpace& arc : planned.spaces) {
          if (space.name == arc.title) {
            migrated.insert(arc.id);
          }
        }
      }
    }
  }
  return migrated;
}

void PhiCoordinator::RecordArcMigration(
    const PhiArcMigration::Report& report) {
  // The account the run started on, even if the user switched since.
  const std::wstring path = ArcMigrationMarkerPath(arc_migration_account_);
  if (path.empty()) {
    return;
  }
  // One line per run: when ("v2": this format), the profiles it made and
  // the Arc Spaces it brought over ("space:<Arc id>").
  std::string bytes;
  PhiReadFileBytes(path, &bytes);
  std::string line = "arc\t" + std::to_string(PhiNowUnixMs()) + "\tv2";
  for (const PhiArcMigration::ProfileOutcome& profile : report.profiles) {
    if (!profile.profile_id.empty()) {
      line += "\t" + profile.profile_id;
    }
    for (const PhiArcMigration::SpaceOutcome& space : profile.spaces) {
      if (!space.space_id.empty() && !space.source_id.empty()) {
        line += "\tspace:" + space.source_id;
      }
    }
  }
  bytes += line + "\n";
  if (!PhiWriteFileAtomic(path, bytes)) {
    LOG(WARNING) << "[ArcMigration] could not record the migration";
  }
}

}  // namespace phi_client
