// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

// The coordinator's half of "Migrate from Arc…" (PHI-2342): the entry
// point, the already-migrated warning, the confirmation, the seams
// PhiArcMigration builds through (profiles, Spaces, a window per profile
// and the Arc import into it), the progress toast and the report. The plan
// and the run are phi_arc_migration.h.

#include <windows.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/logging.h"
#include "base/rand_util.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_account_storage.h"
#include "client/phi_arc_migration.h"
#include "client/phi_browser_import.h"
#include "client/phi_client_analytics.h"
#include "client/phi_coordinator.h"
#include "client/phi_emoji.h"
#include "client/phi_file_io.h"
#include "client/phi_i18n.h"
#include "client/phi_icons.h"
#include "client/phi_import_window.h"
#include "client/phi_local_store.h"
#include "client/phi_prompt.h"
#include "client/phi_shell_window.h"
#include "client/phi_theme.h"
#include "client/phi_toast.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

// A long Arc sidebar must not grow the dialog past the screen: the lists
// stop here and end with an ellipsis.
constexpr size_t kMaxListedProfiles = 8;
constexpr size_t kMaxListedSpaces = 6;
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
  PhiShellWindow* focused = FocusedUserController();
  HWND owner = focused ? focused->shell_hwnd() : nullptr;
  if (!framework_ || !profile_service_) {
    return;
  }
  const wchar_t* title = PhiStr("app.browserMigration.title");
  if ((arc_migration_ && arc_migration_->running()) || import_run_) {
    // One import at a time (the Mac's BrowserDataActivity).
    PhiNotice(owner, title,
              PhiStr("app.browserMigration.preview.refusedRunning"));
    return;
  }
  // Read everything before asking: a missing or malformed sidebar is said
  // here and nothing is created.
  PhiArcSidebar sidebar;
  const PhiArcLoadStatus status = PhiLoadArcSidebar(
      base::WideToUTF8(PhiStr("oobe.importBrowserData.arc.untitledSpaceName")),
      &sidebar);
  if (status == PhiArcLoadStatus::kNotInstalled) {
    PhiNotice(owner, title, PhiStr("app.browserMigration.win.notFound"));
    return;
  }
  if (status == PhiArcLoadStatus::kUnreadable) {
    PhiNotice(owner, title,
              PhiStrF("app.browserMigration.pick.unreadable", {L"Arc"})
                  .c_str());
    return;
  }
  std::vector<std::string> taken;
  for (const PhiProfileSummary& profile : profile_service_->AllProfiles()) {
    taken.push_back(profile.name);
  }
  for (const PendingProfile& pending : profile_service_->pending()) {
    taken.push_back(pending.display_name);
  }
  taken.push_back(PhiPreferences::kAgentProfileName);
  PhiArcMigrationPlan plan = PhiPlanArcMigration(
      sidebar, PhiLoadChromiumProfiles(PhiImportSource::kArc), taken);
  if (plan.profiles.empty()) {
    PhiNotice(owner, title,
              PhiStrF("app.browserMigration.preview.nothingToMigrate",
                      {L"Arc", L"Arc"})
                  .c_str());
    return;
  }
  // The Mac warns only when the account has more than one Space: with a
  // lone Space left nothing of an earlier migration would be doubled.
  const bool migrated_before =
      space_manager_->spaces().size() > 1 && ArcMigratedBefore(plan);

  // The confirmation: what will be created, per profile.
  std::wstring message = PhiStr("app.browserMigration.pick.subtitle");
  if (migrated_before) {
    message += L"\n\n";
    message += PhiStrF("app.browserMigration.preview.alreadyMigratedBanner",
                       {L"Arc"});
  }
  message += L"\n\n";
  message += PhiStrF(
      "app.browserMigration.preview.summary",
      {PhiStrN("app.browserMigration.preview.profileCount",
               static_cast<long long>(plan.profiles.size())),
       PhiStrN("app.browserMigration.preview.spaceCount", plan.space_count)});
  for (size_t i = 0; i < plan.profiles.size(); ++i) {
    if (i == kMaxListedProfiles) {
      message += L"\n…";
      break;
    }
    const PhiArcMigrationPlan::Profile& profile = plan.profiles[i];
    std::wstring names;
    for (size_t j = 0; j < profile.spaces.size(); ++j) {
      if (j == kMaxListedSpaces) {
        names += L", …";
        break;
      }
      names += (j ? L", " : L"") + W(profile.spaces[j].title);
    }
    message += L"\n" + Line(W(profile.display_name), names);
  }
  if (plan.favorites_left_behind > 0) {
    // The Mac greys such a profile in its preview: say it before the run,
    // not only in the report.
    std::wstring names;
    for (const std::string& name : plan.left_behind_profiles) {
      names += (names.empty() ? L"" : L", ") + W(name);
    }
    message += L"\n\n" +
               PhiStrN("app.browserMigration.win.favoritesLeftBehind",
                       plan.favorites_left_behind, {names});
  }
  if (plan.unknown_profile_spaces > 0) {
    message += L"\n\n" +
               PhiStrF("app.browserMigration.preview.defaultProfileBound",
                       {W(plan.unknown_profile_target)});
  }
  message += L"\n\n";
  message += PhiStr("app.browserMigration.win.windowsNote");
  const int choice =
      PhiAlert(owner, title, message.c_str(),
               {{PhiStr("app.browserMigration.preview.startButton"),
                 PhiAlertRole::kPrimary},
                {PhiStr("app.browserMigration.preview.cancelButton"),
                 PhiAlertRole::kSecondary}},
               /*default_index=*/0, /*cancel_index=*/1);
  if (choice != 0) {
    return;
  }
  if (migrated_before) {
    // The Mac's rerun confirmation: a second run makes a second set.
    const int again = PhiAlert(
        owner, PhiStrF("app.browserMigration.rerun.title", {L"Arc"}).c_str(),
        PhiStr("app.browserMigration.rerun.message"),
        {{PhiStr("app.browserMigration.rerun.confirmButton"),
          PhiAlertRole::kPrimary},
         {PhiStr("app.browserMigration.rerun.cancelButton"),
          PhiAlertRole::kSecondary}},
        /*default_index=*/-1, /*cancel_index=*/1);
    if (again != 0) {
      LOG(INFO) << "[ArcMigration] the user kept the earlier migration";
      return;
    }
  }
  // The alerts ran modal loops: re-check what they may have changed.
  if (!framework_ || import_run_ ||
      (arc_migration_ && arc_migration_->running())) {
    return;
  }
  if (!arc_migration_) {
    arc_migration_ = std::make_unique<PhiArcMigration>(*this);
  }
  if (arc_migration_->Start(std::move(plan))) {
    // Settings locks the pinned-tab scope while the run goes.
    NotifySettingsObservers(PhiSettingsChange::kPreferences);
  }
}

bool PhiCoordinator::ArcMigrationRunning() const {
  return arc_migration_ && arc_migration_->running();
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

std::string PhiCoordinator::ArcMigrationCreateSpace(
    const std::string& name,
    const std::string& profile_id,
    const std::string& icon,
    const std::string& theme_id) {
  // spaces.create's write (phi_verbs_spaces.cc) without its analytics: a
  // migrated Space is not one the user made in the create form.
  if (profile_id.empty() ||
      preferences_.IsAgentProfile(profile_id, ProfileDisplayName(profile_id))) {
    return std::string();
  }
  const std::string id = store::NewUppercaseUuid();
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
  spaces_model().spaces.push_back(std::move(space));
  // Now: the bookmarks and pins that follow need the Space's store row.
  SaveNow(StoreDomain::kSpaces);
  if (!theme_id.empty()) {
    SetSpaceTheme(id, theme_id);
  }
  RebuildSpacePalettes();
  NoteSpaceListChanged();
  return id;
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
    const std::string& source_directory) {
  PostArcMigrationStep([this, window_id, profile_id, space_id,
                        source_directory] {
    if (!arc_migration_ || !arc_migration_->running()) {
      return;
    }
    // Import from another browser ▸ Arc's own run (StartBrowserImport):
    // history, cookies (when Arc's key allows) and extensions; Arc's
    // bookmarks are the sidebar the migration already landed.
    PhiImportRequest request;
    request.from_arc_migration = true;
    request.target.profile_id = profile_id;
    request.target.space_id = space_id;
    request.target.window_id = window_id;
    request.sources = {PhiImportSource::kArc};
    std::vector<PhiImportDataType> types =
        PhiImportOfferedTypes(PhiImportSource::kArc);
    std::erase(types, PhiImportDataType::kBookmarks);
    request.types[PhiImportSource::kArc] = types;
    PhiArcSpace source;
    source.profile_directory = source_directory;
    request.arc_space = std::move(source);
    if (types.empty() || !StartBrowserImport(request)) {
      LOG(WARNING) << "[ArcMigration] the Arc import did not start";
      PostArcMigrationStep([this] {
        if (arc_migration_) {
          arc_migration_->OnDataImported(false);
        }
      });
    }
  });
}

void PhiCoordinator::NoteArcMigrationImportDone(bool success) {
  PostArcMigrationStep([this, success] {
    if (arc_migration_) {
      arc_migration_->OnDataImported(success);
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
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kProfiles);
  NotifySettingsObservers(PhiSettingsChange::kPreferences);  // Scope unlocked.
  // The progress toast gives way to the finished state at once.
  if (PhiShellWindow* focused = FocusedUserController()) {
    PhiShowToast(focused->shell_hwnd(), Palette(),
                 PhiStr("app.browserMigration.report.heading"),
                 std::wstring(), kDoneToastMs);
  }
  PostArcMigrationStep([this, report = std::move(report)] {
    ShowArcMigrationReport(report);
  });
}

void PhiCoordinator::ShowArcMigrationReport(
    const PhiArcMigration::Report& report) {
  std::wstring message;
  if (report.profiles_created > 0 || report.spaces_created > 0) {
    message = PhiStrF(
        "app.browserMigration.report.summaryCreated",
        {PhiStrN("app.browserMigration.report.profileCount",
                 report.profiles_created),
         PhiStrN("app.browserMigration.report.spaceCount",
                 report.spaces_created)});
  } else {
    message = PhiStr("app.browserMigration.report.summaryNothingCreated");
  }
  // What did not come across, one line each (the Mac's problem card).
  std::vector<std::wstring> lines;
  for (const PhiArcMigration::ProfileOutcome& profile : report.profiles) {
    if (profile.profile_id.empty()) {
      lines.push_back(
          Line(W(profile.display_name),
               PhiStr("app.browserMigration.report.profileNotCreated")));
      continue;
    }
    for (const PhiArcMigration::SpaceOutcome& space : profile.spaces) {
      const std::wstring subject =
          Subject(profile.display_name, W(space.title));
      if (space.space_id.empty()) {
        lines.push_back(Line(
            subject, PhiStr("app.browserMigration.report.spaceNotCreated")));
      } else if (space.bookmarks_saved == 0 && space.bookmarks_in_source > 0) {
        lines.push_back(Line(
            subject, PhiStr("app.browserMigration.report.bookmarksNoneSaved")));
      } else if (space.bookmarks_saved < space.bookmarks_in_source) {
        lines.push_back(
            Line(subject, PhiStrN("app.browserMigration.report.bookmarkCount",
                                  space.bookmarks_saved)));
      }
    }
    if (profile.pins_added < profile.pins_in_source) {
      lines.push_back(Line(
          Subject(profile.display_name,
                  PhiStr("app.browserMigration.report.labelPinnedTabs")),
          PhiStrF("app.browserMigration.report.pinnedTabsDropped",
                  {PhiFormatNumber(static_cast<long long>(
                       profile.pins_in_source - profile.pins_added)),
                   PhiFormatNumber(
                       static_cast<long long>(profile.pins_in_source))})));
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
  // Per account, as the Mac keeps its migrated-sources list.
  std::wstring dir = PhiEnsureAccountDir(user_data_dir_, data_account_);
  if (dir.empty()) {
    dir = user_data_dir_;
  }
  return dir.empty() ? std::wstring() : dir + kMarkerFile;
}

bool PhiCoordinator::ArcMigratedBefore(const PhiArcMigrationPlan& plan) {
  std::string marker;
  const std::wstring path = ArcMigrationMarkerPath();
  if (!path.empty() && PhiReadFileBytes(path, &marker) &&
      !base::TrimWhitespaceASCII(marker, base::TRIM_ALL).empty()) {
    return true;
  }
  // No record (another device's migration, synced; or one from before the
  // record existed): a Phi profile named after an Arc profile that holds a
  // Space named after one of its Arc Spaces.
  for (const PhiArcMigrationPlan::Profile& planned : plan.profiles) {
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
            return true;
          }
        }
      }
    }
  }
  return false;
}

void PhiCoordinator::RecordArcMigration(
    const PhiArcMigration::Report& report) {
  const std::wstring path = ArcMigrationMarkerPath();
  if (path.empty()) {
    return;
  }
  // One line per run: when, and the profiles it made.
  std::string bytes;
  PhiReadFileBytes(path, &bytes);
  std::string line = "arc\t" + std::to_string(PhiNowUnixMs());
  for (const PhiArcMigration::ProfileOutcome& profile : report.profiles) {
    if (!profile.profile_id.empty()) {
      line += "\t" + profile.profile_id;
    }
  }
  bytes += line + "\n";
  if (!PhiWriteFileAtomic(path, bytes)) {
    LOG(WARNING) << "[ArcMigration] could not record the migration";
  }
}

}  // namespace phi_client
