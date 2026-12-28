// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_screenshot_media.h"
#include "client/phi_coordinator.h"
#include "client/phi_data_core_native_mutations.h"
#include "client/phi_data_core_startup.h"
#include "client/phi_data_core_linked_package.h"
#include "client/phi_data_core_auth_transport.h"
#include "client/phi_data_core_trace.h"
#include "base/rand_util.h"

#include <windows.h>

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/compiler_specific.h"
#include "base/json/json_reader.h"
#include "third_party/abseil-cpp/absl/functional/overload.h"
#include "base/json/json_writer.h"
#include "base/command_line.h"
#include "base/logging.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "client/phi_about_window.h"
#include "client/phi_agent_handoff_prompt.h"
#include "client/phi_agent_overlay.h"
#include "client/phi_agent_spaces.h"
#include "client/phi_client_analytics.h"
#include "client/phi_control_dispatcher.h"
#include "client/phi_create_space_window.h"
#include "client/phi_library.h"
#include "client/phi_extensions_popover.h"
#include "client/phi_features.h"
#include "client/phi_file_io.h"
#include "client/phi_guest_migration_win.h"
#include "client/phi_guest_transfer_policy.h"
#include "client/phi_history_service.h"
#include "client/phi_key_api_win.h"
#include "client/phi_tab_archive.h"
#include "client/phi_fonts.h"
#include "client/phi_i18n.h"
#include "client/phi_icons.h"
#include "client/phi_menu_paint.h"
#include "client/phi_metrics_consent.h"
#include "client/phi_modal_scope.h"
#include "client/phi_new_tab_page.h"
#include "client/phi_peek_panel.h"
#include "client/phi_popup_chrome.h"
#include "client/phi_prompt.h"
#include "client/phi_reader.h"
#include "client/phi_screenshot_area.h"
#include "client/phi_space_theme_panel.h"
#include "client/phi_startup_profile.h"
#include "client/phi_sync_settings_win.h"
#include "client/phi_telemetry.h"
#include "client/phi_theme_bus.h"
#include "client/phi_toast.h"
#include "client/phi_updater.h"
#include "client/phi_url_rules_window.h"
#include "client/phi_version.h"
#include "client/phi_data_core_startup_fence.h"

namespace phi_client {

namespace {
// The one coordinator, reachable from the static keyboard hook. The client
// creates exactly one for the process lifetime.
PhiCoordinator* g_coordinator = nullptr;
void ShowGuestTransferBlocked() {
  ::MessageBoxW(nullptr,
      PhiStr("account.guestTransferBlocked"),
      L"Phi Browser", MB_OK | MB_ICONWARNING);
}

}  // namespace

PhiCoordinator::PhiCoordinator() : tab_store_(local_store_) {
  g_coordinator = this;
  preferences_.BindCore(&core_ui_);
  tab_store_.BindReader(&core_tabs_);
  // The core worker schedules accepted local edits itself, with its 250 ms
  // coalescing window. A UI receipt is not a foreground transition: forcing
  // an immediate round here splits composite edits and interrupts discovery.
  core_ui_.SetViewChanged([this]{
    preferences_.CoreViewChanged();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
    auto snapshot=core_ui_.store().snapshot();
    if(core_binding_ && !core_unlock_started_ && snapshot && snapshot->available && snapshot->stale.empty()){
      data_core::host::Submission unlock;unlock.work=data_core::host::UnlockSync{snapshot->store};
      core_unlock_started_=core_binding_->Post(std::move(unlock),[](bool,uint64_t){});
    }
    if(framework_ && core_ui_.store().route()==data_core::BrowserStore::Route::kCore && snapshot && snapshot->stale.empty()){
      if(!guest_committed_account_.empty()){
        if(snapshot->available && snapshot->account==data_account_ &&
           guest_committed_account_==data_account_){
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
          // The isolated witness timer first tags a real framework tab.
          if(data_core::TracePath().empty() ||
             GetFileAttributesW((user_data_dir_+L"\\tag-witness").c_str())==INVALID_FILE_ATTRIBUTES)
#endif
            FinishGuestMigration(data_account_);
        }
      }else if(snapshot->available)UnbindTabsOfMissingRows();
    }
    if(framework_ && snapshot && snapshot->available && snapshot->stale.empty() && snapshot->spaces){
      if (core_reconcile_generation_ == snapshot->generation && core_binding_ &&
          snapshot->account == data_account_ && space_manager_) {
        core_reconcile_generation_ = 0;
        space_manager_->RetreatFromMissingSpaces();
        PushSpaceMenu();
      }
      // Startup creates Chromium's window synchronously; core views arrive on
      // this queue later. An empty initial Space must not leave that window
      // hidden forever, nor bind its cookies to another native Profile.
      for(auto* window:registry_.Controllers()){
        if(window->is_agent() || window->is_incognito() || !window->active_space().empty())continue;
        const auto browser=window->active_browser_id();const auto* native=window_model_.Get(browser);
        if(!native)continue;
        const data_core::model::SpaceView* target=nullptr;
        for(const auto& space:snapshot->spaces->spaces){
          if(space.profile!=native->profile_id || !space.profile_available)continue;
          if(!target || space.id==snapshot->spaces->default_space)target=&space;
        }
        if(target)window->BindDeferredCoreSpace(target->id,browser);
      }
    }
    if(snapshot && snapshot->available && snapshot->stale.empty())RememberStartupProfile();
    if(space_manager_)space_manager_->RebuildSpacePalettes();
    for(auto* window:registry_.Controllers())window->ApplyPalette();
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kSpaces);
    if(url_router_)SchedulePushRoutingTable();
  });
  tab_archive_ = std::make_unique<PhiTabArchive>(*this);
  // Every secondary window follows the app palette from here on.
  PhiSetPopupPalette(&preferences_.palette());
  // The preferences' fan-out (windows, framework mirrors, telemetry, the
  // settings window) is this class's observer; the Space manager's is
  // subscribed once it exists (OnFrameworkReady).
  preferences_.AddObserver(this);
  site_preview_store_ = std::make_unique<PhiSitePreviewStore>(this);
  // A live OS light/dark or contrast switch re-resolves every Space's
  // palette and repaints the shells, as a theme pick does (phi_theme_bus.h).
  PhiThemeBus::Get().AddObserver([this] {
    preferences_.RefreshPalette();  // Popups read it through a pointer.
    // Native menus that are not Phi-drawn (an EDIT's context menu, the
    // window menu) take uxtheme's app mode; keep it on the new appearance.
    PhiMenuApplyFrameMode(preferences_.palette().dark);
    if (space_manager_) {
      space_manager_->RebuildSpacePalettes();
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->ApplyPalette();
      }
    }
  });
}

PhiCoordinator::~PhiCoordinator() {
  // Complete pending UI cancellations while reply/notification dependencies
  // still exist. This does not release the runtime's writer fence.
  core_ui_.SetViewChanged({});
  core_ui_.SetLocalCommitted({});
  core_owner_alive_.reset();
  RetireCoreAccount();
  if(core_mailbox_)core_mailbox_->Close();
  // Normal account retirement joins off-UI. At final shutdown, keep PhiAuth
  // alive until every bounded HTTP call and runtime close has actually joined.
  for(auto& worker:core_retirements_)if(worker.joinable())worker.join();
  if(!core_native_pending_.empty()){
    // A native operation already dispatched to Chromium may not have answered
    // when final UI teardown begins. Keep its writer leases until OS process
    // death; merely dropping a callback is not proof that disk work stopped.
    static auto* shutdown_fences=new std::vector<std::shared_ptr<void>>;
    for(const auto& [id,pending]:core_native_pending_)shutdown_fences->push_back(pending.writer_fence);
  }
  site_preview_store_.reset();
  if (mouse_hook_) {
    ::UnhookWindowsHookEx(mouse_hook_);
  }
  if (session_hwnd_) {
    ::DestroyWindow(session_hwnd_);  // Its proc must not reach `this` after.
  }
  g_coordinator = nullptr;
}

namespace {
constexpr wchar_t kMsgClassName[] = L"PhiClientControlMsg";
constexpr wchar_t kSessionClassName[] = L"PhiClientSessionEnd";
// (WM_APP + 1 / + 2 were WM_PHI_CONTROL / WM_PHI_AUTHORIZE: the control
// verbs and consent decisions now marshal to PhiControlDispatcher's own
// message window.)
// A worker thread finished changing the Auth0 session state.
constexpr UINT WM_PHI_AUTH_CHANGED = WM_APP + 3;
// (WM_APP + 4 was WM_PHI_READER_SWEEP: the reader-panel settle now runs
// straight from OnWindowChanged, which contract rule 1 delivers after commit
// from a fresh task, coalesced per window — the deferral bought nothing the
// framework does not already do.)
// Reader View: hand a reader panel's page back to its origin window as a tab.
// Still DEFERRED: the panel's constructor runs RefreshState, and a panel
// born on a non-reader page would ask for this from inside
// OnBrowserWindowCreated, where creating a tab and closing a browser are
// forbidden (contract rule 2). wparam carries the panel window id.
constexpr UINT WM_PHI_READER_EXPAND = WM_APP + 5;
// Reader View: close a panel browser whose surface tab has gone. DEFERRED:
// OnPlaceholderModeChanged carries no rule-1 promise — it is reported from
// inside the tab removal that caused it, where closing a browser trips
// `!observers_.is_notifying_observers()`. wparam carries the panel window id.
constexpr UINT WM_PHI_READER_RETIRE = WM_APP + 6;
// The coalesced Space-menu / routing-table push (PushSpaceMenu): however
// many mutations ask in one turn, the framework hears once, on the next.
constexpr UINT WM_PHI_PUSH_SPACES = WM_APP + 8;
// The URL router's "ask first" chooser, DEFERRED out of the navigation-
// throttle callback it is requested from (a modal loop there is the lane 1
// §3.1 hazard); the router runs one queued ask per message.
constexpr UINT WM_PHI_ASK_SPACE = WM_APP + 9;
// Agent Autoview's re-evaluation, DEFERRED out of the verb handler or the
// teardown that reported the run-state edge: a window swap must not start
// inside either.
constexpr UINT WM_PHI_AUTOVIEW = WM_APP + 10;
// Opens the onboarding window on a turn of its own: OnFrameworkReady runs
// inside Chromium's startup, before its first window, and a window shown
// from there sits in front of that startup.
constexpr UINT WM_PHI_OPEN_ONBOARDING = WM_APP + 11;
// WinSparkle has launched the downloaded installer and wants the app gone
// (PhiUpdater's shutdown-request callback, posted from WinSparkle's own
// thread): QuitForUpdate closes every window through the normal paths.
constexpr UINT WM_PHI_QUIT_FOR_UPDATE = WM_APP + 12;
// A mouse button went down somewhere in a shell: dismiss the peek it landed
// outside of, and focus the split pane whose reader it landed in.
// DEFERRED out of the WH_MOUSE hook, where it used to run:
// closing the peek's browser inside the button-down hook — a focused window
// destroyed under a press in flight — cost the click itself, so a Shift-click
// meant to open the NEXT peek opened nothing. wparam is the window the
// button went down in, lparam the press's screen point (x, y packed).
constexpr UINT WM_PHI_DISMISS_PEEKS = WM_APP + 13;
// PhiUpdater::UpdateAvailable changed (posted from WinSparkle's thread):
// every window shows or drops its Update reminder.
constexpr UINT WM_PHI_UPDATE_STATE = WM_APP + 14;
// A user window came up: agent notification cards that waited for one show
// in it, on a turn after the shell finished hosting its browser.
constexpr UINT WM_PHI_REFRESH_CARDS = WM_APP + 15;
// The surface coordinator's deferred turn: closes of surface browsers and
// split opens from a surface that may not run on the stack that asked —
// a Peek replaced from inside OnBrowserWindowCreated (contract rule 2),
// "Open in Split View" from a surface page's own gesture, where that
// page's WebContents is on the stack (2026-10-14 review H1/H2).
constexpr UINT WM_PHI_SURFACE_TURN = WM_APP + 16;
// The mouse's back (XBUTTON1) / forward (XBUTTON2) button went down over a
// Peek card or the page pane around it (PHI-2335): the Peek's Back/Forward
// rule (PhiShellWindow::PeekBackForward), on a turn of its own — a Back on
// the Peek's first page closes the Peek's browser, which must not happen
// inside the hook. wparam is the window the button went down in, lparam 1
// for the forward button.
constexpr UINT WM_PHI_PEEK_SIDE_BUTTON = WM_APP + 17;
// A value under Chromium's usage-statistics consent key was written (posted
// by PhiMetricsConsentWatch from a thread-pool wait): the client's switch
// follows the stored consent (PHI-2394).
constexpr UINT WM_PHI_METRICS_CONSENT = WM_APP + 18;
constexpr UINT WM_PHI_CORE_DISPATCH = WM_APP + 19;
// The side button's release still owed to a press the hook took: swallowed
// too, wherever it lands, so the window under the pointer once the Peek is
// gone (the opener) gets no WM_APPCOMMAND back / forward from it.
bool g_swallow_side_button_up = false;
}  // namespace

void PhiCoordinator::OnFrameworkReady(phi_framework::PhiFramework* framework,
                                     const char* user_data_dir_utf8) {
  // A validated migration owns Chromium's startup mutex before any backup.
  // Release it only after this process owns the actual native singleton.
  if(!data_core::CompleteProductionStartupHandoff()){
    ::MessageBoxW(nullptr,L"Phi could not safely complete the startup handoff. Your data has been kept.",L"Phi Browser",MB_OK|MB_ICONWARNING);
    ::ExitProcess(ERROR_SHARING_VIOLATION);
  }
  framework_ = framework;
  // Every nested loop the client runs lets Chromium's tasks run in it from
  // now on (PHIBROWSER-WIN-7).
  PhiModalScope::SetFramework(framework);

  // Start the outbound telemetry pipeline. It reads phi_telemetry.json from
  // this directory and stays entirely inert — spooling nothing, sending
  // nothing — until a collector is named there.
  if (user_data_dir_utf8) {
    PhiTelemetry::Get().Start(base::UTF8ToWide(user_data_dir_utf8));
  }

  // Message-only window on the UI thread (this callback runs on it): the
  // coordinator's timers, the auth worker's completion and the deferred
  // reader-panel messages land here. Control verbs do not — the dispatcher
  // marshals them on a message window of its own.
  static bool class_registered = [] {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &PhiCoordinator::MsgWndProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = kMsgClassName;
    return ::RegisterClassExW(&wc) != 0;
  }();
  (void)class_registered;
  msg_hwnd_ = ::CreateWindowExW(0, kMsgClassName, L"", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr,
                                ::GetModuleHandleW(nullptr), this);
  // Logoff / shutdown reach top-level windows only (a message-only window
  // gets no broadcasts): a hidden popup of our own takes them. Never shown,
  // no owner, a tool window so it never shows on the taskbar.
  static bool session_class_registered = [] {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &PhiCoordinator::SessionWndProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = kSessionClassName;
    return ::RegisterClassExW(&wc) != 0;
  }();
  (void)session_class_registered;
  session_hwnd_ = ::CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kSessionClassName, L"", WS_POPUP,
      0, 0, 0, 0, nullptr, nullptr, ::GetModuleHandleW(nullptr), this);
  // The control plane (docs/architecture-review.md §3.4): the verb ladder,
  // peer consent and the deferred replies, behind the pipe server's
  // delegate. Built before anything can ask it to run a verb.
  dispatcher_ = std::make_unique<PhiControlDispatcher>(this, framework_);
  // The surfaces service can exist without the framework (the popup chrome
  // and the reader bridge are built with the coordinator); this is where it
  // learns the framework it acts through.
  surface_coordinator_.Init(framework_);
  // The Space manager and the URL router (docs/architecture-review.md
  // §3.4): built now that the framework is known (it hands itself over
  // and is never null), over the registry and window model declared
  // before them. Both mark the one Spaces file dirty; this class is their
  // host and the manager's observer.
  space_manager_ = std::make_unique<PhiSpaceManager>(
      registry_, window_model_, preferences_, *framework_, *this, local_store_,
      account_defaults_, [this] { ScheduleSave(StoreDomain::kSpaces); });
  space_manager_->AddObserver(this);
  url_router_ = std::make_unique<PhiUrlRouter>(
      space_manager_->mutable_model(), registry_, *framework_, *this,
      [this] { ScheduleSave(StoreDomain::kSpaces); });
  // Lazy Space restore (docs/architecture-review.md §3.4): the ghosts, the
  // cold-start plan and the last-active Space, over PhiRestore.json.
  session_restore_ = std::make_unique<PhiSessionRestore>(
      *framework_, *this, [this] { ScheduleSave(StoreDomain::kRestore); });
  // Chromium profiles (docs/architecture-review.md §3.4): the async
  // creation with tokens, the listing reads and the per-profile settings.
  profile_service_ = std::make_unique<PhiProfileService>(*framework_, *this);
  // Native History (PHI-2287): the History page's reads and deletions.
  PhiHistoryService::Get().Init(framework_);
  // Content blocking reads and writes through the framework from here on;
  // the launch snapshot's mirror is read below, with the settings.
  content_blocking_.Init(framework_, user_data_dir_utf8
                                         ? base::UTF8ToWide(user_data_dir_utf8)
                                         : std::wstring());
  content_blocking_.SetKnownProfiles([this] {
    std::set<std::string> ids;
    for (const PhiProfileSummary& profile :
         profile_service_->AllProfiles()) {
      ids.insert(profile.id);
    }
    return ids;
  });

  // Menu-bar accelerators (PhiKeyboardAccelerators): the service installs
  // its own thread-scoped WH_KEYBOARD hook on this thread and reads the
  // user's chord overrides from the preferences.
  accelerators_ =
      std::make_unique<PhiKeyboardAccelerators>(preferences_, *this);
  accelerators_->Install();
  mouse_hook_ = ::SetWindowsHookExW(WH_MOUSE, &MouseHookProc, nullptr,
                                    ::GetCurrentThreadId());

  // The agent Spaces, the shadow windows and the operating mask.
  agent_manager_.Init(framework_);
  if (msg_hwnd_) {
    ::SetTimer(msg_hwnd_, kAgentDriveSweepTimer,
               PhiAgentDriveRegistry::kSweepIntervalMs, nullptr);
  }

  const std::wstring user_data_dir =
      base::UTF8ToWide(user_data_dir_utf8 ? user_data_dir_utf8 : "");
  user_data_dir_ = user_data_dir;
  // The credential providers (PhiCredentialService): the real out-of-process
  // vault helper, with the local DPAPI dev vault as the --dev-hooks stand-in.
  credentials_.Init(user_data_dir);
  // The Auth0 session and the feedback outbox (PhiAccountAndFeedback) come
  // before the stores: the session decides WHICH account's data opens.
  account_.Init(framework_, user_data_dir, msg_hwnd_, WM_PHI_AUTH_CHANGED);
  if(auto upgrade=data_core::TakeProductionUpgrade(user_data_dir)){
    if(upgrade->guest_committed)guest_committed_account_=upgrade->request.account_storage_id;
    guest_rebind_=std::move(upgrade->guest_bindings);
    if(!StartPreparedCoreAccount(std::move(*upgrade))){
      ::MessageBoxW(nullptr,L"Phi could not mount the upgraded account. Your backup and data have been kept.",L"Phi Browser",MB_OK|MB_ICONWARNING);
      ::ExitProcess(ERROR_REVISION_MISMATCH);
    }
  }
  chromium_sync_.Bind(framework_,
                      [this] { return account_.AccessTokenForSync(); });
  LoadStores(user_data_dir);
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  if(user_data_dir_.starts_with(L"C:\\phi-cu-core-integration-") &&
     GetFileAttributesW((user_data_dir_+L"\\switch-witness").c_str())!=INVALID_FILE_ATTRIBUTES)
    ::SetTimer(msg_hwnd_,9081,500,nullptr);
#endif
  MirrorPinScope();  // The local store's settings row is the scope's truth.
  // Before the control pipe starts and before sign-in or sync can create a
  // profile: nothing new can take an orphaned id while it is cleaned.
  CleanUpOrphanedProfileData();
  // The framework mirrors (restore-on-startup, peek, display language) are
  // NOT pushed here: no profile is loaded yet, and OnProfileLoaded — which
  // follows this callback for every profile — is their one push point.
  Transition(AppPhase::kStoresLoaded, "loaded");
  PushSpaceMenu();  // The page context menu's "Open Link in Space" list.

  control_server_.Start(user_data_dir, dispatcher_.get(), framework_);
  notification_cards_ = std::make_unique<PhiNotificationCards>(
      // A decision is the asking agent session's alone (the Mac's
      // principal-scoped broadcastToAgent): every live connection of that
      // capability, no other agent's.
      [this](const std::string& capability_id,
             const std::string& payload_json) {
        control_server_.SendEventToConnections(
            "notification.response", payload_json,
            dispatcher().ConnectionsOfCapability(capability_id));
      },
      // The user's focused window, when one is on screen.
      [this]() -> HWND {
        PhiShellWindow* shell = FocusedUserController();
        return shell && ::IsWindowVisible(shell->shell_hwnd())
                   ? shell->shell_hwnd()
                   : nullptr;
      },
      [this] { return Palette(); },
      // The Mac's notification_card_action.
      [this](const char* action) {
        CaptureAnalytics(kAnalyticsModuleNotifications,
                         kEventNotificationCardAction,
                         PhiNotificationCardActionProperties(action));
      });

  // Background update checks (WinSparkle over the Mac's appcast pipeline).
  // A no-op when WinSparkle.dll is not deployed beside the client.
  PhiUpdater::Init(msg_hwnd_, WM_PHI_QUIT_FOR_UPDATE, WM_PHI_UPDATE_STATE);

  // The brand faces for the onboarding titles (and the profile card).
  PhiLoadPrivateFonts();
  // The onboarding gate: decided here, with the stores and the session
  // loaded and no window announced yet (Chromium's startup window follows
  // this callback).
  ResolveInitialAccess();
  SyncChromiumAccount();
  if constexpr (kPhiOssBuild) {
    // The Mac's OSS applicationDidFinishLaunching: Chromium's usage
    // statistics and crash reports off at every launch, whatever a profile
    // or the Windows user's usagestats value said.
    framework_->SetMetricsReportingEnabled(false);
  }
}

// static
LRESULT CALLBACK PhiCoordinator::SessionWndProc(HWND hwnd,
                                                UINT msg,
                                                WPARAM wparam,
                                                LPARAM lparam) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  auto* self = reinterpret_cast<PhiCoordinator*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_QUERYENDSESSION) {
    // Only a question — the logoff may still be cancelled. Save what is
    // dirty (a flushed store is never wrong) and change nothing else: no
    // phase move, no service stopped, so a cancelled logoff leaves a whole
    // app behind (and QuitForUpdate still runs).
    if (self) {
      self->FlushDirtyStores();
    }
    return TRUE;
  }
  if (msg == WM_ENDSESSION) {
    // wparam TRUE: the session IS ending, and no second chance follows —
    // the shutdown flush now. FALSE: the logoff was cancelled; nothing.
    if (self && wparam) {
      if (self->phase_ < AppPhase::kClosing) {
        self->Transition(AppPhase::kClosing, "endsession");
      }
      self->FlushForShutdown();
      // Chromium's own end of session (chrome::SessionEnding: every profile
      // marked "SessionEnded", prefs, Local State and the session written,
      // then the process ended) runs from its browser frame's WM_ENDSESSION,
      // and Windows sends that only to top-level windows. Phi hosts every
      // frame as a child of its shell, so it never came: Windows killed the
      // process, the profiles stayed "Crashed", and the next launch skipped
      // the restore and opened one blank window (GitHub issue 42). Hand the
      // message on, as the frame would have had it. Our stores are flushed
      // above; SessionEnding does not return.
      ForwardEndSessionToChromium(wparam, lparam);
    }
    return 0;
  }
  return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

namespace {

struct EndSessionForward {
  WPARAM wparam;
  LPARAM lparam;
  int sent = 0;
};

BOOL CALLBACK ForwardEndSessionToChild(HWND child, LPARAM param) {
  wchar_t cls[64] = {};
  ::GetClassNameW(child, cls, 64);
  // Chromium's views widgets (browser frames among them) are
  // Chrome_WidgetWin_<n>; only a browser frame's host acts on
  // WM_ENDSESSION, the others ignore it.
  if (std::wstring_view(cls).starts_with(L"Chrome_WidgetWin_") &&
      (::GetWindowLongPtrW(child, GWL_STYLE) & WS_CHILD)) {
    auto* forward = reinterpret_cast<EndSessionForward*>(param);
    ++forward->sent;
    ::SendMessageW(child, WM_ENDSESSION, forward->wparam, forward->lparam);
  }
  return TRUE;
}

BOOL CALLBACK ForwardEndSessionToTop(HWND top, LPARAM param) {
  ::EnumChildWindows(top, &ForwardEndSessionToChild, param);
  return TRUE;
}

}  // namespace

// static
void PhiCoordinator::ForwardEndSessionToChromium(WPARAM wparam,
                                                 LPARAM lparam) {
  EndSessionForward forward{wparam, lparam};
  LOG(INFO) << "[PhiClient] endsession: forwarding to Chromium's hosted frames";
  ::EnumThreadWindows(::GetCurrentThreadId(), &ForwardEndSessionToTop,
                      reinterpret_cast<LPARAM>(&forward));
  // Reached only when no hosted frame took it (no browser window is up):
  // a top-level Chromium window, if any, had the message from Windows.
  LOG(INFO) << "[PhiClient] endsession: " << forward.sent
            << " hosted Chromium window(s) told, the process is still up";
}

// static
LRESULT CALLBACK PhiCoordinator::MsgWndProc(HWND hwnd,
                                            UINT msg,
                                            WPARAM wparam,
                                            LPARAM lparam) {
  if(msg==WM_PHI_CORE_DISPATCH){
    auto* self=reinterpret_cast<PhiCoordinator*>(::GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (self) {
      auto mailbox = self->core_mailbox_;
      if (mailbox) mailbox->Drain();
    }
    return 0;
  }
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  if (msg == WM_TIMER) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
      return 0;
    }
    switch (wparam) {
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
      case 9081: {
        if(data_core::GuestWriterActive()){
          if(self->data_account_==kGuestAccountId && self->local_store_.is_open()){
            auto next=data_core::DiscoverSignedInUpgrade(self->user_data_dir_);
            if(next && next->request.account_storage_id=="synthetic|user")
              self->DeferGuestWriterHandoff(next->request.account_storage_id);
          }
          return 0;
        }
        auto snapshot=self->core_ui_.store().snapshot();
        if(!snapshot || !snapshot->available || !snapshot->stale.empty() || !self->core_binding_)return 0;
        auto current=data_core::DiscoverSignedInUpgrade(self->user_data_dir_);
        if(!current)return 0;
        auto id=current->request.account_storage_id;
        if(id!="synthetic|user" && id!="synthetic|second")return 0;
        if(!self->guest_committed_account_.empty() && snapshot->account==id &&
           id==self->data_account_ && GetFileAttributesW((self->user_data_dir_+L"\\tag-witness").c_str())!=INVALID_FILE_ATTRIBUTES){
          for(auto browser:self->window_model_.Browsers()){
            const auto* window=self->window_model_.Get(browser);
            if(window->tabs.empty())continue;
            auto tab=window->tabs.front().id;
            for(const auto& [old_id,new_id]:self->guest_rebind_){
              auto row=self->tab_store_.Find(new_id);
              if(!row || row->type!=PhiRowType::kBookmark)continue;
              auto expected=TagForPane(new_id,0);
              self->TagTab(browser,tab.value,TagForPane(old_id,0).c_str());
              self->FinishGuestMigration(id);
              for(const auto& bound:self->window_model_.Get(browser)->tabs)
                if(bound.id==tab && bound.tag==expected)data_core::Trace("guest tab rebound");
              return 0;
            }
          }
          return 0;
        }
        if(id!=self->data_account_){
          self->account_.ReloadSynthetic(self->user_data_dir_,hwnd,WM_PHI_AUTH_CHANGED);
        }else if(snapshot->account==id && self->account_defaults_.dir()==PhiAccountDirPath(self->user_data_dir_,id)){
          const auto expected=id=="synthetic|user"?"A":"B";
          const auto& dir=self->account_defaults_.dir();
          if(self->account_defaults_.GetString("witness")==expected &&
             self->tab_archive_->WitnessDirectory(dir+L"\\localDB") &&
             self->session_restore_->WitnessDirectory(dir))
            data_core::Trace(std::string("sidecars ")+expected+" generation "+std::to_string(snapshot->generation));
        }
        return 0;
      }
#endif
      case kCoreRemountTimer:
        self->TryCoreRemount();
        return 0;
      case kCoreCommandRetryTimer: {
        const auto now=::GetTickCount64();
        std::vector<std::function<void()>> ready;
        std::erase_if(self->core_retry_tasks_,[&](auto& task){
          if(task.first>now)return false;
          ready.push_back(std::move(task.second));return true;
        });
        if(self->core_retry_tasks_.empty())::KillTimer(hwnd,kCoreCommandRetryTimer);
        // Detach before callbacks: a callback may retire this account or queue
        // another retry. UiSession owns cancellation and generation checks.
        for(auto& task:ready)task();
        return 0;
      }
      case kAgentSpaceSweepTimer:
        self->SweepAgentSpaces();  // Agent-space keep-alive sweep (10s).
        return 0;
      case kAgentDriveSweepTimer:
        // Retires holds whose driver went quiet and takeovers that aged out.
        self->agent_manager_.drives().Sweep();
        return 0;
      case kSyncWriterRetryTimer:
        ::KillTimer(hwnd, kSyncWriterRetryTimer);
        self->UpdateSyncKeyService();
        return 0;
      case kSaveTimer:
        self->FlushDirtyStores();
        return 0;
      case kColdStartFallbackTimer:
        self->session_restore_->OnColdStartFallbackTimer();
        return 0;
      case kWindowlessRestoreTimer:
        self->ReleaseOpensWaitingForRestore("timer");
        return 0;
      case kAdoptParkedTimer:
        self->TryAdoptParkedWindow();
        return 0;
      case kExternalOpenTimer:
        ::KillTimer(hwnd, kExternalOpenTimer);
        self->DrainExternalUrls();
        return 0;
      case kParkedControllersTimer:
        self->ReleaseParkedControllers();
        return 0;
      case kQuitAbandonTimer:
        self->OnQuitAbandonTimer();
        return 0;
      case kArcMigrationStepTimer:
        ::KillTimer(hwnd, kArcMigrationStepTimer);
        self->RunArcMigrationSteps();
        return 0;
      case kArcMigrationWindowTimer:
        ::KillTimer(hwnd, kArcMigrationWindowTimer);
        self->OnArcMigrationWindowTimeout();
        return 0;
      case kArcMigrationPersistTimer:
        self->PollArcMigrationPersisted();
        return 0;
      case kArcJournalPollTimer:
        self->TakeArcJournalResults();
        return 0;
      case kArcHistoryProbeTimer:
        ::KillTimer(hwnd, kArcHistoryProbeTimer);
        self->OnArcHistoryProbeTimeout();
        return 0;
      case kArcHistorySettleTimer:
        ::KillTimer(hwnd, kArcHistorySettleTimer);
        self->SettleArcMigrationHistory();
        return 0;
      case kCrashOfferTimer:
        ::KillTimer(hwnd, kCrashOfferTimer);
        self->OfferSkippedCrashRestore();
        return 0;
      case kCrashRestoreDoneTimer:
        ::KillTimer(hwnd, kCrashRestoreDoneTimer);
        self->FinishSkippedCrashRestore();
        return 0;
      default:
        return 0;
    }
  }
  if (msg == WM_PHI_AUTOVIEW) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->AutoViewReevaluate();
    }
    return 0;
  }
  if (msg == WM_PHI_DISMISS_PEEKS) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const HWND target = reinterpret_cast<HWND>(wparam);
    if (self && ::IsWindow(target)) {
      const POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      self->surface_coordinator_.DismissPeeksForShell(
          ::GetAncestor(target, GA_ROOT), target, &pt);
      if (::IsWindow(target)) {
        self->surface_coordinator_.ActivatePaneUnderPress(target);
      }
      if (::IsWindow(target)) {
        self->surface_coordinator_.FocusSidecarUnderPress(target);
      }
      // Where the press left the keyboard, for the shell's activation
      // memory (PHI-2323).
      const HWND root = ::IsWindow(target) ? ::GetAncestor(target, GA_ROOT)
                                           : nullptr;
      for (PhiShellWindow* controller : self->registry_.Controllers()) {
        if (root && controller->shell_hwnd() == root) {
          controller->NoteKeyboardAfterPress();
        }
      }
    }
    return 0;
  }
  if (msg == WM_PHI_PEEK_SIDE_BUTTON) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const HWND target = reinterpret_cast<HWND>(wparam);
    const HWND root =
        ::IsWindow(target) ? ::GetAncestor(target, GA_ROOT) : nullptr;
    if (self && root) {
      for (PhiShellWindow* controller : self->registry_.Controllers()) {
        if (controller->shell_hwnd() == root) {
          controller->PeekBackForward(/*forward=*/lparam != 0);
          break;
        }
      }
    }
    return 0;
  }
  if (msg == WM_PHI_READER_RETIRE) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->surface_coordinator_.RetireReaderPanel(
          BrowserId{static_cast<int64_t>(wparam)});
    }
    return 0;
  }
  if (msg == WM_PHI_READER_EXPAND) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->surface_coordinator_.FinishReaderPanelExpand(
          BrowserId{static_cast<int64_t>(wparam)});
    }
    return 0;
  }
  if (msg == WM_PHI_METRICS_CONSENT) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->metrics_consent_watch_) {
      // Re-armed before the read, so a write in between signals again.
      self->metrics_consent_watch_->Arm();
      if (std::optional<bool> stored = PhiReadStoredMetricsConsent()) {
        self->AdoptStoredMetricsConsent(*stored);
      }
    }
    return 0;
  }
  if (msg == kArcJournalSavedMessage) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->TakeArcJournalResults();
    }
    return 0;
  }
  if (msg == WM_PHI_SURFACE_TURN) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->surface_coordinator_.RunDeferredSurfaceWork();
    }
    return 0;
  }
  if (msg == WM_PHI_OPEN_ONBOARDING) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && !self->CanUseBrowser()) {
      self->OpenOnboarding(
          static_cast<PhiOnboardingWindow::Page>(static_cast<int>(wparam)));
    }
    return 0;
  }
  if (msg == WM_PHI_REFRESH_CARDS) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->notification_cards_) {
      self->notification_cards_->Refresh();
    }
    return 0;
  }
  if (msg == WM_PHI_UPDATE_STATE) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      for (PhiShellWindow* controller : self->registry_.Controllers()) {
        controller->NoteUpdateAvailabilityChanged();
      }
    }
    return 0;
  }
  if (msg == WM_PHI_QUIT_FOR_UPDATE) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->QuitForUpdate();
    }
    return 0;
  }
  if (msg == WM_PHI_AUTH_CHANGED) {
    // The sign-in/refresh worker settled; the Account pane re-reads state,
    // and the feedback outbox learns whose jobs to work on.
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->account_.OnAuthChanged();
    }
    return 0;
  }
  if (msg == WM_PHI_PUSH_SPACES) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->FlushSpacePushes();
    }
    return 0;
  }
  if (msg == WM_PHI_ASK_SPACE) {
    auto* self = reinterpret_cast<PhiCoordinator*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->url_router_) {
      self->url_router_->RunPendingAsk();
    }
    return 0;
  }
  return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

void PhiCoordinator::FlushForShutdown() {
  // An onboarding still up is the funnel's app_terminated interruption
  // (the Mac's recordOOBEAppTermination); before the spool closes below.
  if (onboarding_) {
    onboarding_->NoteAppTerminating();
  }
  // Coalesced saves land now rather than on a timer that will never fire.
  // The restore file is written whether or not it is dirty: the last-active
  // Space is re-derived here from the live window, and the write is cheap
  // insurance for a ghost record noted inside the replay.
  session_restore_->PrepareForShutdown();  // The live window's Space.
  dirty_stores_ |= StoreBit(StoreDomain::kRestore);
  FlushDirtyStores();
  // The spool and the outbox worker: both are best-effort and idempotent
  // (a second call finds no thread to join and rewrites the same spool).
  metrics_consent_watch_.reset();
  PhiTelemetry::Get().Stop();
  account_.FlushForShutdown();
  // A migration's journal is what keeps a resume from copying twice.
  if (arc_journal_writer_ && !arc_journal_writer_->Flush(5000)) {
    LOG(WARNING) << "[ArcMigration] journal write still pending at shutdown";
  }
  PhiUpdater::Shutdown();
  if (phase_ < AppPhase::kFlushed) {
    Transition(AppPhase::kFlushed, "flushed");
  }
}

// static
const char* PhiCoordinator::AppPhaseName(AppPhase phase) {
  switch (phase) {
    case AppPhase::kBooting:
      return "booting";
    case AppPhase::kStoresLoaded:
      return "storesLoaded";
    case AppPhase::kRestorePlanned:
      return "restorePlanned";
    case AppPhase::kRestoring:
      return "restoring";
    case AppPhase::kSettled:
      return "settled";
    case AppPhase::kRunning:
      return "running";
    case AppPhase::kClosing:
      return "closing";
    case AppPhase::kFlushed:
      return "flushed";
  }
  return "unknown";
}

bool PhiCoordinator::Transition(AppPhase next, const char* reason) {
  if (next == phase_) {
    return false;
  }
  if (next < phase_) {
    // Refused, not clamped: a phase is a promise the rest of the coordinator
    // relies on (stores loaded, restore decided, flushed), and a caller that
    // wants to go back has misread where the app is.
    LOG(WARNING) << "[PhiLifecycle] refused " << AppPhaseName(phase_) << " -> "
                 << AppPhaseName(next) << " (" << reason << ")";
    return false;
  }
  LOG(INFO) << "[PhiLifecycle] " << AppPhaseName(phase_) << " -> "
            << AppPhaseName(next) << " (" << reason << ")";
  phase_ = next;
  if (next >= AppPhase::kClosing && tab_archive_) {
    tab_archive_->Stop();  // Quitting suspends Auto Archive (the Mac's).
  }
  return true;
}

void PhiCoordinator::ScheduleSave(StoreDomain domain) {
  const bool armed = dirty_stores_ != 0;
  dirty_stores_ |= StoreBit(domain);
  if (phase_ >= AppPhase::kFlushed || !msg_hwnd_) {
    // Past the flush nothing will run the timer, and before the message
    // window exists nothing can: write now rather than lose it.
    FlushDirtyStores();
    return;
  }
  if (!armed) {
    ::SetTimer(msg_hwnd_, kSaveTimer, kSaveDelayMs, nullptr);
  }
}

void PhiCoordinator::SaveNow(StoreDomain domain) {
  dirty_stores_ |= StoreBit(domain);
  FlushDirtyStores();
}

void PhiCoordinator::FlushDirtyStores() {
  if (msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kSaveTimer);
  }
  // Taken before writing: a Save* that marks a domain dirty again (none
  // does today) must land in the next flush, not loop this one.
  const uint32_t dirty = dirty_stores_;
  dirty_stores_ = 0;
  if (dirty & StoreBit(StoreDomain::kSettings)) {
    preferences_.Save();
  }
  if (dirty & StoreBit(StoreDomain::kSpaces)) {
    space_manager_->Save();
    // Every Space-list or rule change reaches here; keep the page context
    // menu's "Open Link in Space" list and the routing table in step.
    PushSpaceMenu();
  }
  if (dirty & StoreBit(StoreDomain::kRestore)) {
    if (!session_restore_->Save()) {
      // Keep the old account's pending state visible to a future drain and
      // retry rather than reporting it clean after a failed write.
      dirty_stores_ |= StoreBit(StoreDomain::kRestore);
    }
  }
  if (dirty & StoreBit(StoreDomain::kConsent)) {
    consent_store_.Save(consent_);
  }
  if (dirty_stores_ && msg_hwnd_ && phase_ < AppPhase::kFlushed) {
    ::SetTimer(msg_hwnd_, kSaveTimer, kSaveDelayMs, nullptr);
  }
}

void PhiCoordinator::MirrorProfileNames() {
  // The Mac keeps each Chromium profile's display name on its ProfileModel
  // row (upsertProfileDisplayNames), so the store — and a backup of it —
  // can name the profiles its Spaces are bound to.
  if (!framework_ || !local_store_.is_open()) {
    return;
  }
  std::optional<base::Value> list = base::JSONReader::Read(
      framework_->ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!list || !list->is_list()) {
    return;
  }
  std::map<std::string, std::string> names;
  for (const base::Value& entry : list->GetList()) {
    const base::DictValue* d = entry.GetIfDict();
    const std::string* id = d ? d->FindString("id") : nullptr;
    const std::string* name = d ? d->FindString("name") : nullptr;
    if (id && name && !id->empty()) {
      names[*id] = *name;
    }
  }
  local_store_.UpsertProfileDisplayNames(names);
}

void PhiCoordinator::OnProfileLoaded(const char* profile_id) {
  const std::string id = profile_id ? profile_id : "";
  LOG(INFO) << "[PhiClient] OnProfileLoaded " << id;
  if (!framework_ || id.empty()) {
    return;
  }
  MirrorProfileNames();
  // A profile the key layer has not seen (created, or loaded for the first
  // time): unlock and resolve again so it gets its account key.
  if (sync_keys_) {
    std::set<std::string> ids;
    for (const keys::LocalProfile& local : SyncLocalProfiles()) {
      ids.insert(local.profile_id);
    }
    if (ids != sync_profile_ids_) {
      sync_profile_ids_ = std::move(ids);
      sync_keys_->SilentUnlockAndResolve();
    }
  }
  // Per profile: Chromium's SessionStartupPref is the profile's own copy
  // of the app-wide "Restore last session" choice, so each one takes it as
  // it loads (a cold Space switch, CreateProfile, RequestBrowser included).
  framework_->SetRestoreOnStartup(id.c_str(),
                                  preferences_.RestoreLastSession());
  if (global_mirrors_pushed_) {
    return;
  }
  global_mirrors_pushed_ = true;
  // Global, once: the peek, Kiosk and new-tab switches live on the framework,
  // not a profile; the display language reconciles a PhiPreferences.json
  // edited while the browser was closed — Chromium read its own locale pref
  // long before this, and the first window is still to come, so it comes up
  // in the chosen language rather than flashing the old one.
  PhiPeekPanel::SetPanelSize(preferences_.PeekPanelSize());
  PushPeekPreferences();
  PushKioskPreferences();
  PushAppearance();
  PushNewTabPreferences();
  PushMiniPlayerPreference();
  PushDisplayLanguageToChromium();
}

void PhiCoordinator::CompleteProfileReply(int reply_id, std::string json) {
  dispatcher().CompletePendingReply(reply_id, std::move(json));
}

void PhiCoordinator::FillSpaceFormProfile(SlotId slot,
                                          const std::string& profile_id) {
  if (PhiShellWindow* controller = ControllerForSlot(slot)) {
    controller->OnSpaceFormProfileCreated(profile_id);
  }
}

void PhiCoordinator::OpenSpaceOnNewProfile(SlotId slot,
                                           const std::string& profile_id) {
  base::DictValue payload;
  payload.Set("name",
              "Space " + std::to_string(space_manager_->next_space_id()));
  payload.Set("profileId", profile_id);
  std::string json;
  base::JSONWriter::Write(payload, &json);
  const std::string created = dispatcher().ExecuteControlOnUi(
      "agentSpace.spaces.create", json,
      PhiControlDispatcher::ControlCaller::kInternal);
  std::optional<base::DictValue> r =
      base::JSONReader::ReadDict(created, base::JSON_PARSE_RFC);
  const std::string* space_id = r ? r->FindString("id") : nullptr;
  if (space_id) {
    RequestSwitchSpace(slot.value, *space_id);
  }
}

void PhiCoordinator::NoteProfilesChanged() {
  NotifySettingsObservers(PhiSettingsChange::kProfiles);
}

bool PhiCoordinator::AnySpaceUsesProfile(const std::string& profile_id) const {
  for (const Space& space : space_manager_->spaces()) {
    if (space.profile_id == profile_id) {
      return true;
    }
  }
  // A sync-hidden Space is still stored and bound: deleting its profile
  // would strand it (and its data) the moment it is un-hidden.
  for (const Space& space : space_manager_->hidden_spaces()) {
    if (space.profile_id == profile_id) {
      return true;
    }
  }
  // An agent Space or a shadow window browsing in it (the Mac's
  // profile_in_use for agent profiles): its window would lose its profile.
  for (const auto& [task_id, space] : agent_manager_.spaces().entries()) {
    if (space.profile_id == profile_id) {
      return true;
    }
  }
  for (const auto& [task_id, shadow] : agent_manager_.shadows()) {
    if (shadow.profile_id == profile_id) {
      return true;
    }
  }
  return false;
}

void PhiCoordinator::OpenAgentWindowOnProfile(PendingProfile request,
                                              const std::string& profile_id) {
  // The dedicated agent profile now exists: the agent or shadow window the
  // create verb asked for follows in it, answering the same deferred reply.
  RequestCreation(request.window_kind, profile_id, request.incognito,
                  BrowserId(), std::move(request.creation));
}

std::string PhiCoordinator::FindAgentProfile() {
  // By its recorded id (it may have been renamed), else by the reserved
  // name — which re-records it, so a profile found that way stays hidden
  // under any later name.
  const std::string recorded = preferences_.AgentProfileId();
  std::string by_name;
  for (const PhiProfileSummary& profile : profile_service_->AllProfiles()) {
    if (!recorded.empty() && profile.id == recorded) {
      return profile.id;
    }
    if (by_name.empty() && profile.name == PhiPreferences::kAgentProfileName) {
      by_name = profile.id;
    }
  }
  if (!by_name.empty()) {
    MarkAgentOnlyProfile(by_name, /*dedicated=*/true);
  }
  return by_name;
}

bool PhiCoordinator::AgentProfileCreationPending() const {
  for (const PendingProfile& pending : profile_service_->pending()) {
    if (pending.agent_profile) {
      return true;
    }
  }
  return false;
}

bool PhiCoordinator::IsAgentProfile(const std::string& profile_id,
                                    const std::string& display_name) const {
  return preferences_.IsAgentProfile(profile_id, display_name);
}

void PhiCoordinator::MarkAgentOnlyProfile(const std::string& profile_id,
                                          bool dedicated) {
  preferences_.MarkAgentOnlyProfile(profile_id, dedicated);
  NoteProfilesChanged();
}

void PhiCoordinator::UpdateSweepTimer() {
  if (!msg_hwnd_) {
    return;
  }
  const bool needed = !agent_manager_.Empty() || registry_.HasPending() ||
                      profile_service_->HasPending();
  if (needed) {
    // Re-arming a running timer only restarts its interval; a sweep delayed
    // by one tick is harmless, a sweep that never runs is not.
    ::SetTimer(msg_hwnd_, kAgentSpaceSweepTimer, kAgentSpaceSweepIntervalMs,
               nullptr);
  } else {
    ::KillTimer(msg_hwnd_, kAgentSpaceSweepTimer);
  }
}

HWND PhiCoordinator::CredentialPromptOwner() {
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->shell_hwnd()) {
      return controller->shell_hwnd();
    }
  }
  return nullptr;
}

void PhiCoordinator::NoteCredentialConsentChanged() {
  NotifySettingsObservers(PhiSettingsChange::kConsent);
}

void PhiCoordinator::PushSpaceMenu() {
  SchedulePush(kPushMenu | kPushRouting);
}

void PhiCoordinator::SchedulePushRoutingTable() {
  SchedulePush(kPushRouting);
}

void PhiCoordinator::SchedulePushSpaceMenu() {
  PushSpaceMenu();
}

void PhiCoordinator::SchedulePush(uint32_t bits) {
  const bool posted = pending_pushes_ != 0;
  pending_pushes_ |= bits;
  if (!msg_hwnd_ || !space_manager_) {
    FlushSpacePushes();  // Nothing to post to: push now.
    return;
  }
  if (!posted) {
    ::PostMessageW(msg_hwnd_, WM_PHI_PUSH_SPACES, 0, 0);
  }
}

void PhiCoordinator::FlushSpacePushes() {
  const uint32_t bits = pending_pushes_;
  pending_pushes_ = 0;
  if (!framework_ || !space_manager_) {
    return;
  }
  if (bits & kPushMenu) {
    space_manager_->PushSpaceMenuNow();
  }
  // The routing table shares the menu's trigger set (rules edits add one
  // more), the Mac's pushSpaceStateToChromium coupling.
  if (bits & (kPushMenu | kPushRouting)) {
    url_router_->PushRoutingTableNow();
  }
}

void PhiCoordinator::PostAskSpace() {
  if (msg_hwnd_) {
    ::PostMessageW(msg_hwnd_, WM_PHI_ASK_SPACE, 0, 0);
  }
}

void PhiCoordinator::RequestSpaceBrowser(const std::string& profile_id,
                                         PendingCreation pending) {
  if (!pending.slot.valid() && !CanUseBrowser()) {
    // No slot to join means a shell of its own, and behind the onboarding gate
    // that would only sit hidden.
    return;
  }
  // Through the request that rebuilds a parked Space's window: a fresh browser
  // would stand beside it, and the settle pass then drops the parked one's
  // tabs. One refused for now (a replay in flight) still opens the page,
  // doubled, rather than losing it.
  PendingCreation refused = pending;
  if (!RequestSpaceBrowser(std::move(pending), /*pending=*/nullptr) &&
      space_manager_->Find(refused.space_id)) {
    const bool incognito = model::IsIncognitoSpaceId(refused.space_id);
    RequestCreation(phi_framework::WindowKind::kSpace, profile_id, incognito,
                    BrowserId(), std::move(refused));
  }
}

std::string PhiCoordinator::ResolveIncognitoRouteSpace() {
  const std::vector<std::string> live = space_manager_->IncognitoSpaceIds();
  return live.empty() ? space_manager_->CreateIncognitoSpace() : live.front();
}

bool PhiCoordinator::OwnerForSlot(SlotId slot, std::string* profile_id,
                                  std::string* space_id) const {
  PhiShellWindow* controller = registry_.Get(slot);
  if (!controller) {
    return false;
  }
  // Off the record — an incognito window, or a shell showing an Incognito
  // Space — owns no rows. Every store write keyed on a slot (Ctrl+D,
  // AddBookmarkRow/Folder, a drop into the sidebar, a split, the verbs,
  // the Chrome import) resolves its owner here, and would otherwise file
  // an incognito page in the regular, synced store.
  if (registry_.IsIncognitoSlot(slot) || controller->is_incognito() ||
      model::IsIncognitoSpaceId(controller->active_space())) {
    return false;
  }
  *space_id = controller->active_space();
  *profile_id = "Default";
  if (const Space* space = space_manager_->Find(*space_id)) {
    *profile_id = space->profile_id;
  }
  return true;
}

std::string PhiCoordinator::LiveUrl(SlotId slot) const {
  const phi_framework::WindowSnapshot* window =
      window_model_.Get(ResolveBrowser(slot));
  return window ? window->nav.url : std::string();
}

std::string PhiCoordinator::CaptureFavicon(SlotId slot, int* width,
                                           int* height) {
  return CaptureFavicon(ResolveBrowser(slot), width, height);
}

std::string PhiCoordinator::CaptureFavicon(BrowserId browser, int* width,
                                           int* height) {
  *width = 0;
  *height = 0;
  if (!framework_) {
    return std::string();
  }
  const TabId active = ActiveTabId(browser);
  if (!active.valid()) {
    return std::string();
  }
  const unsigned char* pixels = framework_->TabFaviconBgraById(
      browser.value, active.value, width, height);
  if (!pixels || *width <= 0 || *height <= 0) {
    return std::string();
  }
  const size_t bytes =
      static_cast<size_t>(*width) * static_cast<size_t>(*height) * 4;
  // SAFETY: the framework reports the dimensions of the buffer it returned.
  const auto view = UNSAFE_BUFFERS(base::span<const uint8_t>(pixels, bytes));
  return base::Base64Encode(view);
}

namespace {

// Whether `bytes` is exactly a width x height BGRA image. A stored favicon
// whose size disagrees with its dimensions (a corrupt or synced-in row)
// would have the painter read past the end of the buffer: it is dropped.
bool BgraSizeMatches(size_t bytes, int width, int height) {
  return width > 0 && height > 0 &&
         bytes == static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
}

// Store row → chrome view, decoding the favicon ONCE here instead of at
// every consumer (the old JSON interface base64-round-tripped per rebuild).
PhiStoredRowView StoredRowView(const PhiRow& row) {
  PhiStoredRowView view;
  view.guid = row.guid;
  view.title = row.title;
  view.url = row.url;
  view.folder = row.type == PhiRowType::kBookmarkFolder;
  view.url_b = row.url_b;
  view.title_b = row.title_b;
  view.icon = row.icon;
  view.layout = row.layout;
  // The sidebar reads the store's raw bytes (PhiFaviconForm::kRaw), sized
  // and checked there; base64 is the fallback for any other reader.
  if (!row.favicon_raw.empty()) {
    if (BgraSizeMatches(row.favicon_raw.size(), row.favicon_width,
                        row.favicon_height)) {
      view.favicon_bgra.assign(row.favicon_raw.begin(), row.favicon_raw.end());
      view.favicon_width = row.favicon_width;
      view.favicon_height = row.favicon_height;
    }
  } else if (!row.favicon_base64.empty()) {
    std::string decoded;
    if (base::Base64Decode(row.favicon_base64, &decoded) &&
        BgraSizeMatches(decoded.size(), row.favicon_width,
                        row.favicon_height)) {
      view.favicon_bgra.assign(decoded.begin(), decoded.end());
      view.favicon_width = row.favicon_width;
      view.favicon_height = row.favicon_height;
    }
  }
  if (!row.favicon_b_raw.empty()) {
    if (BgraSizeMatches(row.favicon_b_raw.size(), row.favicon_b_width,
                        row.favicon_b_height)) {
      view.favicon_b_bgra.assign(row.favicon_b_raw.begin(),
                                 row.favicon_b_raw.end());
      view.favicon_b_width = row.favicon_b_width;
      view.favicon_b_height = row.favicon_b_height;
    }
  } else if (!row.favicon_b_base64.empty()) {
    std::string decoded;
    if (base::Base64Decode(row.favicon_b_base64, &decoded) &&
        BgraSizeMatches(decoded.size(), row.favicon_b_width,
                        row.favicon_b_height)) {
      view.favicon_b_bgra.assign(decoded.begin(), decoded.end());
      view.favicon_b_width = row.favicon_b_width;
      view.favicon_b_height = row.favicon_b_height;
    }
  }
  for (const PhiRow::ExtraPane& pane : row.more) {
    PhiStoredRowView::ExtraPane extra;
    extra.url = pane.url;
    extra.title = pane.title;
    std::string bytes = pane.favicon_raw;
    if (bytes.empty() && !pane.favicon_base64.empty() &&
        !base::Base64Decode(pane.favicon_base64, &bytes)) {
      bytes.clear();
    }
    if (BgraSizeMatches(bytes.size(), pane.favicon_width,
                        pane.favicon_height)) {
      extra.favicon_bgra.assign(bytes.begin(), bytes.end());
      extra.favicon_width = pane.favicon_width;
      extra.favicon_height = pane.favicon_height;
    }
    view.more.push_back(std::move(extra));
  }
  return view;
}

// A sidebar drop that joins a group, as the framework can carry it out
// (PHI-2179). The drop says "before `anchor` (0 = the end), in `group`", but
// the strip also holds tabs the list does not show, such as the tabs of open
// pinned cells and bookmarks, which collect at the end of the strip. "Before
// `anchor`" is a legal slot for a group member only inside the group's run or
// right after it. When the drop names the slot after the group's last member
// (the last row in the group, the end of the list, a collapsed group's
// header), an unseen tab can sit between that member and `anchor`. That
// asks Chromium for a slot outside the group and the tab strip aborts. Such a
// drop always means "last in the group", so it is anchored on the group's
// last member instead. Drops inside the run, and drops that join no group,
// are left as they are.
struct GroupMoveAnchor {
  int anchor = 0;
  bool after = false;
};

GroupMoveAnchor AnchorForGroupMove(
    const std::vector<phi_framework::TabSnapshot>& strip,
    int moving,
    int anchor,
    const char* group) {
  GroupMoveAnchor out{anchor, false};
  if (!group || !*group) {
    return out;
  }
  // The moving unit: the tab and the other panes of its split.
  std::string moving_split;
  for (const phi_framework::TabSnapshot& tab : strip) {
    if (tab.id.value == moving) {
      moving_split = tab.split_id;
      break;
    }
  }
  int last_member = 0;
  for (const phi_framework::TabSnapshot& tab : strip) {
    if (tab.group_id != group || tab.id.value == moving ||
        (!moving_split.empty() && tab.split_id == moving_split)) {
      continue;
    }
    if (anchor != 0 && tab.id.value == anchor) {
      return out;  // Inside the run: a slot the group already has.
    }
    last_member = tab.id.value;
  }
  if (last_member == 0) {
    return out;  // Nothing else in the group: the unit is the group.
  }
  return GroupMoveAnchor{last_member, /*after=*/true};
}

}  // namespace

void PhiCoordinator::NoteStoredRowSeen(const std::string& guid) {
  const store::Tab* row = local_store_.FindTab(guid);
  if (!row) {
    return;
  }
  // A pinned pair is seen as one: the Mac stamps both halves.
  const std::optional<std::string> partner =
      row->type == store::RowType::kPinnedTab ? row->split_partner_guid
                                              : std::nullopt;
  const store::TimeMs now = store::DefaultEnv().now();
  local_store_.SetLastSeen(guid, now);
  if (partner) {
    local_store_.SetLastSeen(*partner, now);
  }
}

std::vector<PhiStoredRowView> PhiCoordinator::PinnedRows(int64_t slot) const {
  std::vector<PhiStoredRowView> out;
  std::string profile_id, space_id;
  if (OwnerForSlot(SlotId{slot}, &profile_id, &space_id)) {
    for (const PhiRow& row : tab_store_.PinnedFor(profile_id, space_id,
                                                  PhiFaviconForm::kRaw)) {
      out.push_back(StoredRowView(row));
      UpgradeFavicon(SlotId{slot}, row.url, &out.back());
    }
  }
  return out;
}

std::vector<PhiStoredRowView> PhiCoordinator::BookmarkRows(
    int64_t slot,
    const std::string& parent_guid) const {
  std::vector<PhiStoredRowView> out;
  std::string profile_id, space_id;
  if (OwnerForSlot(SlotId{slot}, &profile_id, &space_id)) {
    for (const PhiRow& row :
         tab_store_.BookmarksFor(profile_id, space_id, parent_guid,
                                 PhiFaviconForm::kRaw)) {
      out.push_back(StoredRowView(row));
      UpgradeFavicon(SlotId{slot}, row.url, &out.back());
      // The sidebar folder preview shows when each page was last opened.
      if (const store::Tab* stored = local_store_.FindTab(row.guid);
          stored && stored->last_seen) {
        out.back().last_seen_ms = *stored->last_seen;
      }
    }
  }
  return out;
}

SlotId PhiCoordinator::SlotShowingSpace(const std::string& space_id) const {
  SlotId first;
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    if (controller->HasSpace(space_id)) {
      return controller->slot();
    }
    if (!first.valid()) {
      first = controller->slot();
    }
  }
  return first;
}

std::vector<PhiStoredRowView> PhiCoordinator::PinnedRowsForSpace(
    const std::string& space_id) const {
  std::vector<PhiStoredRowView> out;
  const Space* space = space_manager_->Find(space_id);
  if (!space || model::IsIncognitoSpaceId(space_id)) {
    return out;  // An Incognito Space keeps no rows.
  }
  const SlotId slot = SlotShowingSpace(space_id);
  for (const PhiRow& row : tab_store_.PinnedFor(space->profile_id, space_id,
                                                PhiFaviconForm::kRaw)) {
    out.push_back(StoredRowView(row));
    UpgradeFavicon(slot, row.url, &out.back());
  }
  return out;
}

std::vector<PhiStoredRowView> PhiCoordinator::BookmarkRowsForSpace(
    const std::string& space_id,
    const std::string& parent_guid) const {
  std::vector<PhiStoredRowView> out;
  const Space* space = space_manager_->Find(space_id);
  if (!space || model::IsIncognitoSpaceId(space_id)) {
    return out;
  }
  const SlotId slot = SlotShowingSpace(space_id);
  for (const PhiRow& row :
       tab_store_.BookmarksFor(space->profile_id, space_id, parent_guid,
                               PhiFaviconForm::kRaw)) {
    out.push_back(StoredRowView(row));
    UpgradeFavicon(slot, row.url, &out.back());
  }
  return out;
}

bool PhiCoordinator::RequestLibraryRow(const std::string& space_id,const std::string& parent,
    const std::string& title,const std::string& url,bool pin,bool folder,
    std::function<void(std::string)> done){
  if(!done || (pin && folder))return false;
  if(core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy){
    done(pin?AddPinnedToSpace(space_id,title,url):AddBookmarkToSpace(space_id,parent,title,url,folder));return true;
  }
  auto spaces=core_ui_.Spaces();if(!spaces)return false;
  std::string profile;
  for(const auto& row:spaces->spaces)if(row.id==space_id && row.profile_available)profile=row.profile;
  if(profile.empty())return false;
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto completed=[this,pin,done=std::move(done)](data_core::CommandWork::Result result){
    const auto* ids=result.status==data_core::CommandWork::Status::kCompleted && result.outcome ?
        std::get_if<data_core::host::Outcome::kCreated>(&result.outcome->kind):nullptr;
    auto view=core_ui_.store().snapshot();std::string saved;
    if(ids && ids->ids.size()==1 && view &&
        (pin ? view->pins && view->pins->Find(ids->ids.front()) : view->bookmarks && view->bookmarks->Find(ids->ids.front(),nullptr)))saved=ids->ids.front();
    done(std::move(saved));
  };
  if(pin)return core_ui_.CreatePin(std::move(operation),profile,space_id,title,url,std::nullopt,std::move(completed));
  const auto owner=space_id==store::kDefaultSpaceId?data_core::model::OwnerKey::DefaultSpace(profile):data_core::model::OwnerKey::Space(profile,space_id);
  return core_ui_.CreateBookmark(std::move(operation),owner,parent,title,url,folder,std::nullopt,std::move(completed));
}
std::string PhiCoordinator::AddPinnedToSpace(const std::string& space_id,
                                             const std::string& title,
                                             const std::string& url) {
  const Space* space = space_manager_->Find(space_id);
  if (!space || url.empty() || model::IsIncognitoSpaceId(space_id)) {
    return std::string();
  }
  const std::string guid = tab_store_.AddPinned(
      space->profile_id, space_id, !title.empty() ? title : url, url,
      std::string(), 0, 0);
  if (!guid.empty()) {
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  }
  return guid;
}

std::string PhiCoordinator::AddBookmarkToSpace(const std::string& space_id,
                                               const std::string& parent_guid,
                                               const std::string& title,
                                               const std::string& url,
                                               bool folder) {
  const Space* space = space_manager_->Find(space_id);
  if (!space || model::IsIncognitoSpaceId(space_id) ||
      (folder ? title.empty() : url.empty())) {
    return std::string();
  }
  const std::string guid = tab_store_.AddBookmark(
      space->profile_id, space_id, parent_guid,
      !title.empty() ? title : url, folder ? std::string() : url, folder,
      std::string(), 0, 0);
  if (!guid.empty()) {
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  }
  return guid;
}

bool PhiCoordinator::TransferPinToSpace(const std::string& guid,
                                        const std::string& space_id) {
  const std::optional<PhiRow> found = tab_store_.Find(guid);
  if (!found || found->type != PhiRowType::kPinnedTab ||
      found->space_id == space_id) {
    return false;
  }
  const Space* target = space_manager_->Find(space_id);
  if (!target || model::IsIncognitoSpaceId(space_id)) {
    return false;
  }
  // The pin's bound tabs in the source Space go back to being plain tabs:
  // the cell they were bound to leaves (another owner copies it under
  // fresh guids; the same owner only reorders, and the tags still match).
  const std::vector<BoundTab> bound = TabsBoundTo(guid);
  const std::string moved = local_store_.TransferPin(
      guid, found->profile_id, found->space_id, target->profile_id, space_id,
      INT_MAX);
  if (moved.empty()) {
    return false;
  }
  if (framework_ && moved != guid) {
    for (const BoundTab& b : bound) {
      TagTab(b.browser, b.tab.value, "");
    }
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

std::vector<SidebarStoredItem> PhiCoordinator::SidebarStoredItems(
    int64_t slot) const {
  std::vector<SidebarStoredItem> items;
  std::string profile_id, space_id;
  if (!OwnerForSlot(SlotId{slot}, &profile_id, &space_id)) return items;
  // Keys only: no favicon is read, let alone encoded, on this per-rebuild
  // path.
  for (const PhiRow& row : tab_store_.PinnedFor(profile_id, space_id,
                                                PhiFaviconForm::kNone)) {
    items.push_back({row.guid, SidebarStoredKind::kPin, {}, row.index,
                     !row.url_b.empty(), static_cast<int>(row.more.size())});
  }
  // Read the entire owned tree, including children of collapsed folders.
  // Expansion is presentation state and cannot decide whether a tab binds.
  for (const PhiRow& row : tab_store_.BookmarkTree(profile_id, space_id,
                                                   PhiFaviconForm::kNone)) {
    items.push_back({row.guid,
                     row.type == PhiRowType::kBookmarkFolder
                         ? SidebarStoredKind::kFolder
                         : SidebarStoredKind::kBookmark,
                     row.parent_guid, row.index, !row.url_b.empty(),
                     static_cast<int>(row.more.size())});
  }
  return items;
}

std::map<int, SidebarSurface> PhiCoordinator::AttachedSurfaces(
    int64_t browser) const {
  return surface_coordinator_.registry().Surfaces(BrowserId{browser});
}

BrowserId PhiCoordinator::PresentedPeekBrowser(int64_t browser) const {
  return surface_coordinator_.PresentedPeek(BrowserId{browser});
}

HWND PhiCoordinator::PresentedPeekHwnd(int64_t browser) const {
  return surface_coordinator_.PresentedPeekHwnd(BrowserId{browser});
}

HWND PhiCoordinator::PresentedPeekControlsHwnd(int64_t browser) const {
  return surface_coordinator_.PresentedPeekControlsHwnd(BrowserId{browser});
}

BrowserId PhiCoordinator::PresentedReaderBrowser(TabId origin) const {
  const PhiSurfacePanel* panel =
      surface_coordinator_.registry().ForOrigin(origin, SidebarSurface::kReader);
  return panel && ::IsWindowVisible(panel->hwnd())
             ? BrowserId{panel->window_id()}
             : BrowserId();
}

BrowserId PhiCoordinator::ShownSidecarBrowser(int64_t browser) const {
  return surface_coordinator_.ShownSidecarBrowser(BrowserId{browser});
}

std::vector<int64_t> PhiCoordinator::SurfaceBrowsersOver(
    int64_t browser) const {
  std::vector<int64_t> out;
  for (const PhiSurfacePanel* panel :
       surface_coordinator_.registry().OverWindow(BrowserId{browser})) {
    if (panel) {
      out.push_back(panel->window_id());
    }
  }
  return out;
}

HWND PhiCoordinator::ShownSidecarHwnd(int64_t browser) const {
  return surface_coordinator_.ShownSidecarHwnd(BrowserId{browser});
}

// ---- The sidebar's one mutator (docs/sidebar-architecture.md §5) ---------

namespace {

// Every pane of the row `key` stands for, as IdsJson's list.
std::string IdsJson(int a, int b);
std::string PaneIdsJson(const SidebarTree& tree, const SidebarKey& key) {
  std::string json = "[";
  for (int pane = 0; pane < kSidebarMaxPanes; ++pane) {
    const int tab = TabOfKey(tree, key, pane);
    if (tab != 0) {
      json += (json.size() > 1 ? "," : "") + std::to_string(tab);
    }
  }
  return json + "]";
}

std::string IdsJson(int a, int b) {
  std::string json = "[" + std::to_string(a);
  if (b != 0 && b != a) {
    json += "," + std::to_string(b);
  }
  return json + "]";
}

}  // namespace

bool PhiCoordinator::StoreCoreTabs(SlotId slot,TabId first,TabId second,bool bookmark,
    const std::string& parent,int index,bool bind,int reply_id){
  auto refused=[&]{if(reply_id>=0)CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");return false;};
  std::string profile,space;
  if(!framework_ || index<-1 || !OwnerForSlot(slot,&profile,&space))return refused();
  const BrowserId browser=ResolveBrowser(slot);std::vector<TabId> ids{first};
  if(second.valid() && second!=first){ids.push_back(second);auto more=LaterSplitPanes(browser,first,second);ids.insert(ids.end(),more.begin(),more.end());}
  std::vector<data_core::model::PaneView> panes;std::vector<std::string> tags;
  for(const auto id:ids){const auto* live=window_model_.FindTab(browser,id);if(!live || live->url.empty())return refused();panes.push_back({live->url,live->title});tags.push_back(live->tag);}
  const auto layout=ids.size()>1?LiveSplitLayout(browser,first):std::string();
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  std::weak_ptr<int> alive=core_owner_alive_;
  auto done=[this,alive,slot,browser,ids,panes,tags,bookmark,bind,reply_id](data_core::CommandWork::Result result){
    if(alive.expired())return;
    const auto* created=result.status==data_core::CommandWork::Status::kCompleted && result.outcome?
        std::get_if<data_core::host::Outcome::kCreated>(&result.outcome->kind):nullptr;
    const bool ok=created && created->ids.size()==(bookmark?1:ids.size()) && tab_store_.Find(created->ids.front());
    if(ok && bind && ResolveBrowser(slot)==browser){
      // The user can navigate, move or close a pane while the command runs.
      // Keep the saved copy, but never bind a changed live unit to stale pages.
      bool unchanged=true;
      for(size_t i=0;i<ids.size();++i){const auto* live=window_model_.FindTab(browser,ids[i]);if(!live || live->url!=panes[i].url || live->tag!=tags[i])unchanged=false;}
      if(unchanged)for(size_t i=0;i<ids.size();++i)TagTab(browser,ids[i].value,TagForPane(created->ids.front(),static_cast<int>(i)).c_str());
    }
    if(reply_id>=0){
      base::DictValue response;response.Set("ok",ok);if(ok)response.Set("guid",created->ids.front());else response.Set("error",data_core::CommandWork::Failure(result));
      std::string json;base::JSONWriter::Write(response,&json);CompleteProfileReply(reply_id,json);
    }else if(!ok)if(auto* shell=registry_.Get(slot))PhiShowToast(shell->shell_hwnd(),shell->CurrentPalette(),PhiStr("library.saveFailed"));
  };
  if(!core_ui_.CreateTabCell(std::move(operation),profile,space,parent,panes,bookmark,layout,
      index<0?std::nullopt:std::optional<int64_t>(index),std::move(done)))return refused();
  return true;
}

std::string PhiCoordinator::StoreTabsById(SlotId slot,
                                          TabId tab_a,
                                          TabId tab_b,
                                          bool as_bookmark,
                                          const std::string& parent_guid,
                                          int insert_index,
                                          bool bind) {
  std::string profile_id, space_id;
  if (!framework_ || !OwnerForSlot(slot, &profile_id, &space_id)) {
    return std::string();
  }
  const BrowserId browser = ResolveBrowser(slot);
  const phi_framework::TabSnapshot* a = window_model_.FindTab(browser, tab_a);
  if (!a || a->url.empty()) {
    return std::string();
  }
  const bool split = tab_b.valid() && tab_b != tab_a;
  const phi_framework::TabSnapshot* b =
      split ? window_model_.FindTab(browser, tab_b) : nullptr;
  if (split && (!b || b->url.empty())) {
    return std::string();
  }
  struct Icon {
    std::string base64;
    int width = 0, height = 0;
  };
  const auto favicon = [&](TabId tab_id) {
    Icon icon;
    const unsigned char* pixels = framework_->TabFaviconBgraById(
        browser.value, tab_id.value, &icon.width, &icon.height);
    if (pixels && icon.width > 0 && icon.height > 0) {
      const size_t bytes = static_cast<size_t>(icon.width) *
                           static_cast<size_t>(icon.height) * 4;
      // SAFETY: TabFaviconBgraById reports the buffer's own dimensions.
      const auto view =
          UNSAFE_BUFFERS(base::span<const uint8_t>(pixels, bytes));
      icon.base64 = base::Base64Encode(view);
    } else {
      icon.width = 0;
      icon.height = 0;
    }
    return icon;
  };
  const Icon icon_a = favicon(tab_a);
  const std::string layout = split ? LiveSplitLayout(browser, tab_a)
                                   : std::string();
  // Pins have no tree; a bookmark lands under `parent_guid`.
  const std::string guid =
      as_bookmark
          ? tab_store_.AddBookmark(profile_id, space_id, parent_guid, a->title,
                                   a->url, /*folder=*/false, icon_a.base64,
                                   icon_a.width, icon_a.height)
          : tab_store_.AddPinned(profile_id, space_id, a->title, a->url,
                                 icon_a.base64, icon_a.width, icon_a.height);
  if (guid.empty()) {
    return guid;
  }
  // A split of three or four: the panes after the second ride the cell.
  const std::vector<TabId> more =
      split ? LaterSplitPanes(browser, tab_a, tab_b) : std::vector<TabId>();
  if (split) {
    const Icon icon_b = favicon(tab_b);
    tab_store_.SetRowSecondary(guid, b->url, b->title, icon_b.base64,
                               icon_b.width, icon_b.height);
    std::vector<PhiRow::ExtraPane> extras;
    for (const TabId tab : more) {
      const phi_framework::TabSnapshot* live =
          window_model_.FindTab(browser, tab);
      if (!live || live->url.empty()) {
        continue;
      }
      const Icon icon = favicon(tab);
      extras.push_back({live->url, live->title, icon.base64, std::string(),
                        icon.width, icon.height});
    }
    tab_store_.SetRowExtraPanes(guid, extras);
    if (!layout.empty()) {
      tab_store_.SetRowLayout(guid, layout);
    }
  }
  if (insert_index >= 0) {
    tab_store_.Reorder(guid, insert_index);
  }
  if (bind) {
    // The Mac's updateTabCustomValue: the live tab(s) carry the cell's
    // guid and move into it.
    TagTab(browser, tab_a.value,
                              TagFor(guid, false).c_str());
    if (split) {
      TagTab(browser, tab_b.value,
                                TagFor(guid, true).c_str());
      for (size_t i = 0; i < more.size(); ++i) {
        TagTab(browser, more[i].value,
               TagForPane(guid, static_cast<int>(i) + 2).c_str());
      }
    }
  }
  registry_.InvalidateAll();
  return guid;
}

void PhiCoordinator::TagTab(BrowserId browser, int tab_id, const char* tag) {
  // A tag is snapshot state. The framework marks the window dirty and a
  // push follows, but the rebuild this gesture posts may run BEFORE that
  // push lands (a posted message vs a Chromium task), so pull now: the
  // binding must be right on the very next frame, not one frame later.
  if (!framework_) {
    return;
  }
  framework_->SetTabTagById(browser.value, tab_id, tag);
  window_model_.Refresh(framework_, browser);
}

TabId PhiCoordinator::OpenCell(BrowserId browser, const std::string& guid) {
  const std::optional<PhiRow> row = tab_store_.Find(guid);
  if (!framework_ || !row || row->url.empty() ||
      row->type == PhiRowType::kBookmarkFolder) {
    return TabId();
  }
  // Copied out: the store may move under the tag writes below.
  const std::string url_b = row->url_b;
  const std::string layout = row->layout;
  std::vector<std::string> more_urls;
  for (const PhiRow::ExtraPane& pane : row->more) {
    more_urls.push_back(pane.url);
  }
  const TabId a = framework_->OpenTab(browser, row->url.c_str());
  if (!a.valid()) {
    return TabId();
  }
  TagTab(browser, a.value, TagFor(guid, false).c_str());
  if (!url_b.empty()) {
    const TabId b = framework_->OpenTab(browser, url_b.c_str());
    if (b.valid()) {
      TagTab(browser, b.value,
                                TagFor(guid, true).c_str());
      const std::string split = framework_->CreateSplitViewForTabs(
          browser.value, a.value, b.value,
          layout.empty() ? "vertical" : layout.c_str());
      // The panes after the second join one at a time, in order.
      for (size_t i = 0; i < more_urls.size() && !split.empty(); ++i) {
        const TabId pane = framework_->OpenTab(browser, more_urls[i].c_str());
        if (!pane.valid()) {
          continue;
        }
        const int slot = static_cast<int>(i) + 2;
        TagTab(browser, pane.value, TagForPane(guid, slot).c_str());
        framework_->ActivateTabById(browser.value, a.value);
        framework_->AddTabToSplitById(browser, split.c_str(), pane, slot);
      }
    }
  }
  return a;
}

bool PhiCoordinator::MoveTabForDrop(BrowserId browser,
                                    int tab,
                                    int anchor,
                                    const char* group) {
  // The framework's own strip, read now: the cell branch may have just
  // opened the tab it moves, which the window model has not seen yet.
  PhiWindowModel::Snapshot strip;
  if (group && *group && PhiWindowModel::Pull(framework_, browser, &strip)) {
    const GroupMoveAnchor safe =
        AnchorForGroupMove(strip.tabs, tab, anchor, group);
    if (safe.after) {
      return framework_->MoveTabAfter(browser.value, tab, safe.anchor, group);
    }
  }
  return framework_->MoveTabBefore(browser.value, tab, anchor, group);
}

bool PhiCoordinator::ApplyMove(SlotId slot,
                               const SidebarMove& move,
                               const SidebarTree& tree) {
  const SidebarKey& key = move.key;
  const SidebarPlace& place = move.place;
  if (!framework_ || key.empty() || MoveIsNoop(tree, key, place)) {
    return false;
  }
  const BrowserId browser = ResolveBrowser(slot);
  const bool live = key.kind == SidebarKey::Kind::kTab ||
                    key.kind == SidebarKey::Kind::kSplit;
  const bool stored = key.kind == SidebarKey::Kind::kCell ||
                      key.kind == SidebarKey::Kind::kFolder;
  const SidebarCell* cell = stored ? tree.CellFor(key.id) : nullptr;
  if (stored && !cell) {
    return false;
  }
  const auto refresh = [&] { registry_.InvalidateAll(); };
  if (place.section == SidebarPlace::Section::kTabs) {
    const int anchor = PlaceAnchorTab(tree, place);
    const char* group = place.group_explicit ? place.group_id.c_str() : nullptr;
    if (live) {
      // A reorder (the pair moves as a unit inside the framework), possibly
      // joining or leaving a group on the way.
      const bool ok =
          MoveTabForDrop(browser, TabOfKey(tree, key, 0), anchor, group);
      refresh();
      return ok;
    }
    if (key.kind != SidebarKey::Kind::kCell) {
      return false;  // Folders and groups never become tabs.
    }
    // Unpin / un-bookmark into the list (the Mac's movePinnedTabOut /
    // moveBookmarkOut(toNormalTabs:)): the cell's tab(s) — opened first
    // when it was closed — become plain and land at the anchor; the cell
    // goes.
    TabId tab{cell->binding.tab_a ? cell->binding.tab_a
                                  : cell->binding.tab_b};
    if (!tab.valid()) {
      tab = OpenCell(browser, key.id);
    }
    RemoveStoredRow(key.id);  // Clears the tags; the tabs stay plain.
    if (tab.valid() && (anchor != 0 || group)) {
      MoveTabForDrop(browser, tab.value, anchor, group);
    }
    refresh();
    return true;
  }
  // A stored destination: the pinned grid or a bookmark folder.
  const bool as_bookmark = place.section == SidebarPlace::Section::kBookmarks;
  const std::string parent = as_bookmark ? place.parent_guid : std::string();
  if (live) {
    // The drag conversions (the Mac's moveNormalTab(toPinnd:/toBookmark:)):
    // the tab(s) become a bound cell at the anchor.
    const TabId tab_b{key.kind == SidebarKey::Kind::kSplit
                          ? TabOfKey(tree, key, 1)
                          : 0};
    if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)
      return StoreCoreTabs(slot,TabId{TabOfKey(tree,key,0)},tab_b,as_bookmark,parent,PlaceSiblingIndex(tree,place,""),true);
    return !StoreTabsById(slot, TabId{TabOfKey(tree, key, 0)}, tab_b,
                          as_bookmark, parent,
                          PlaceSiblingIndex(tree, place, ""),
                          /*bind=*/true)
                .empty();
  }
  const bool is_pin = cell->kind == SidebarStoredKind::kPin;
  if (is_pin == !as_bookmark) {
    // Same section: a reorder (pins) or a tree move (bookmarks, folders).
    const int index = PlaceSiblingIndex(tree, place, key.id);
    if(!is_pin && core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
      const auto row=tab_store_.Find(key.id);
      return row && MoveCoreBookmark(key.id,row->profile_id,row->space_id,parent,index);
    }
    const bool ok = is_pin ? tab_store_.Reorder(key.id, index)
                           : tab_store_.Move(key.id, parent, index);
    if (ok) {
      refresh();
      NotifySettingsObservers(PhiSettingsChange::kStoredRows);
    }
    return ok;
  }
  if (cell->kind == SidebarStoredKind::kFolder) {
    return false;  // A folder cannot become a pin.
  }
  // Across the two stored sections: the row changes kind, its live panes
  // following it (the Mac's movePinnedTabOut(toBookmark:) and
  // moveBookmarkOut(toPinnedTabs:)).
  return ConvertStoredRow(slot, key.id, as_bookmark, parent,
                          PlaceSiblingIndex(tree, place, ""));
}

bool PhiCoordinator::Apply(int64_t slot_number,
                           const SidebarCommand& command,
                           const SidebarTree& tree) {
  std::vector<std::string> extra_spaces;
  const char* action = UndoActionFor(command, tree, &extra_spaces);
  if (!action) {
    return ApplyCommand(slot_number, command, tree);
  }
  BeginUndoGesture(slot_number, action, extra_spaces);
  const bool ok = ApplyCommand(slot_number, command, tree);
  EndUndoGesture(slot_number);
  return ok;
}

bool PhiCoordinator::ApplyCommand(int64_t slot_number,
                                  const SidebarCommand& command,
                                  const SidebarTree& tree) {
  if (!framework_) {
    return false;
  }
  const SlotId slot{slot_number};
  const BrowserId browser = ResolveBrowser(slot);
  const auto refresh = [&] { registry_.InvalidateAll(); };
  // The Mac's splitAllowsPaneRearrangement, read from the other side: a
  // pinned cell or a bookmark stands for the split `key` names, so its panes
  // stay as saved. A bound pane carries its cell's tag. Asked of a row's
  // key only: a cell's own commands know what they store.
  const auto stored_split_row = [&](const SidebarKey& key) {
    if (key.kind == SidebarKey::Kind::kCell) {
      return false;
    }
    for (int pane = 0; pane < kSidebarMaxPanes; ++pane) {
      const int tab = TabOfKey(tree, key, pane);
      const phi_framework::TabSnapshot* live =
          tab ? window_model_.FindTab(browser, TabId{tab}) : nullptr;
      if (live && !live->tag.empty()) {
        return true;
      }
    }
    return false;
  };
  // The live split a key stands for: a split row's token, or a split cell's
  // live split when both panes are open.
  const auto split_of = [&](const SidebarKey& key) -> std::string {
    if (key.kind == SidebarKey::Kind::kSplit) {
      return key.id;
    }
    if (key.kind == SidebarKey::Kind::kCell) {
      if (const SidebarCell* cell = tree.CellFor(key.id)) {
        return cell->binding.split_id;
      }
    }
    if (key.kind == SidebarKey::Kind::kTab) {
      if (const phi_framework::TabSnapshot* tab =
              window_model_.FindTab(browser, TabId{key.tab_id()})) {
        return tab->split_id;
      }
    }
    return std::string();
  };
  // A pane dragged by its grip takes its share of the split along, where
  // Chromium keeps shares with their slots (the Mac's landPaneMove): the
  // shares read before the move go back afterwards, reordered as the panes
  // were.
  const auto shares_of = [&](int tab, std::string* split_id) {
    const phi_framework::SplitSnapshot* split =
        tab != 0 ? window_model_.SplitOfTab(browser, TabId{tab}) : nullptr;
    if (!split) {
      return std::vector<double>();
    }
    *split_id = split->id;
    return PhiSplitFractions(*split);
  };
  const auto put_shares = [&](const std::string& split_id,
                              const std::vector<double>& shares) {
    framework_->UpdateSplitFractions(browser.value, split_id.c_str(),
                                     shares.data(),
                                     static_cast<int>(shares.size()));
  };
  // A key's tab, opening a closed cell when the command needs a live one.
  const auto live_or_open = [&](const SidebarKey& key) {
    int tab = TabOfKey(tree, key, 0);
    if (tab == 0 && key.kind == SidebarKey::Kind::kCell) {
      tab = OpenCell(browser, key.id).value;
    }
    return tab;
  };
  return std::visit(
      absl::Overload{
          [&](const SidebarMove& move) { return ApplyMove(slot, move, tree); },
          [&](const SidebarActivate& cmd) {
            const int tab = TabOfKey(tree, cmd.key, cmd.pane);
            if (tab == 0) {
              return false;  // A closed cell: the controller opens it.
            }
            const bool ok = framework_->ActivateTabById(browser.value, tab);
            refresh();
            return ok;
          },
          [&](const SidebarClose& cmd) {
            // The close box on an Incognito Space's last tab ends the Space
            // (asked first), as Ctrl+W does.
            if (PhiShellWindow* shell = registry_.Get(slot);
                shell && shell->CloseTabEndsIncognitoSpace()) {
              return true;
            }
            // A plain tab or split row's close is one Undo step (the Mac's
            // CloseTabsUndoCommand); a pin's or bookmark's tab closes into
            // its cell, which stays, so it is not recorded.
            if (cmd.key.kind != SidebarKey::Kind::kCell &&
                !stored_split_row(cmd.key)) {
              std::vector<TabId> tabs;
              for (int pane = 0; pane < kSidebarMaxPanes; ++pane) {
                if (cmd.pane >= 0 && cmd.pane != pane) {
                  continue;
                }
                if (const int tab = TabOfKey(tree, cmd.key, pane); tab != 0) {
                  tabs.push_back(TabId{tab});
                }
              }
              if (tabs.empty()) {
                return false;
              }
              StartCloseTabs(browser, tabs);
              refresh();
              return true;
            }
            bool ok = false;
            for (int pane : {3, 2, 1, 0}) {  // Last first; ids hold either way.
              if (cmd.pane >= 0 && cmd.pane != pane) {
                continue;
              }
              const int tab = TabOfKey(tree, cmd.key, pane);
              if (tab != 0) {
                ok = framework_->CloseTabById(browser.value, tab) || ok;
              }
            }
            refresh();
            return ok;
          },
          [&](const SidebarRemoveCell& cmd) {
            if (cmd.key.kind != SidebarKey::Kind::kCell &&
                cmd.key.kind != SidebarKey::Kind::kFolder) {
              return false;
            }
            RemoveStoredRow(cmd.key.id);
            return true;
          },
          [&](const SidebarFormSplit& cmd) {
            const int a = live_or_open(cmd.a);
            const int b = live_or_open(cmd.b);
            if (a == 0 || b == 0 || a == b) {
              return false;
            }
            if (const phi_framework::SplitSnapshot* split =
                    window_model_.SplitOfTab(browser, TabId{a})) {
              // `a` is already a pane: `b` joins its split right after it
              // (the Mac's performSplitAction with a focused split). A full
              // split takes no more.
              const auto pane = std::find(split->tabs.begin(),
                                          split->tabs.end(), TabId{a});
              if (split->tabs.size() >= 4 || pane == split->tabs.end() ||
                  window_model_.SplitOfTab(browser, TabId{b})) {
                return false;
              }
              const std::string split_id = split->id;
              const int slot =
                  static_cast<int>(pane - split->tabs.begin()) + 1;
              TagTab(browser, b, "");
              const bool added = framework_->AddTabToSplitById(
                  browser, split_id.c_str(), TabId{b}, slot);
              refresh();
              return added;
            }
            const std::string created = CreateSidebarSplit(
                slot, browser, TabId{a}, TabId{b}, cmd.layout);
            refresh();
            return !created.empty();
          },
          [&](const SidebarBreakSplit& cmd) {
            const std::string split_id = split_of(cmd.key);
            if (split_id.empty() || stored_split_row(cmd.key)) {
              return false;  // The Mac's dissolveSplit refuses a stored one.
            }
            if (cmd.key.kind == SidebarKey::Kind::kCell) {
              // The cell stays as a closed split placeholder.
              for (int pane = 0; pane < kSidebarMaxPanes; ++pane) {
                if (const int tab = TabOfKey(tree, cmd.key, pane)) {
                  TagTab(browser, tab, "");
                }
              }
            }
            const bool ok = BreakSidebarSplit(slot, browser, split_id);
            refresh();
            return ok;
          },
          [&](const SidebarSwapPanes& cmd) {
            if (stored_split_row(cmd.key)) {
              return false;  // The Mac's reverseTabsInSplit, likewise.
            }
            const std::string split_id = split_of(cmd.key);
            std::string carried_split;
            std::vector<double> carried =
                cmd.carry_shares ? shares_of(TabOfKey(tree, cmd.key, 0),
                                             &carried_split)
                                 : std::vector<double>();
            bool ok = false;
            if (!split_id.empty()) {
              ok = framework_->SwapSplitView(browser.value, split_id.c_str());
            }
            if (ok && carried.size() >= 2 && carried_split == split_id) {
              std::reverse(carried.begin(), carried.end());
              put_shares(split_id, carried);
            }
            if (cmd.key.kind == SidebarKey::Kind::kCell) {
              // The stored panes and their tags follow the live order.
              const int a = TabOfKey(tree, cmd.key, 0);
              const int b = TabOfKey(tree, cmd.key, 1);
              // A pinned pair's cell is named by its first row, which the
              // swap changes: retag under the name it has now.
              const std::string cell = tab_store_.SwapPanes(cmd.key.id);
              ok = !cell.empty() || ok;
              const std::string& name = cell.empty() ? cmd.key.id : cell;
              if (a) TagTab(browser, a, TagFor(name, true).c_str());
              if (b) TagTab(browser, b, TagFor(name, false).c_str());
            }
            refresh();
            return ok;
          },
          [&](const SidebarRemovePane& cmd) {
            const int tab = TabOfKey(tree, cmd.key, cmd.pane);
            const bool ok =
                tab != 0 && !stored_split_row(cmd.key) &&
                framework_->RemoveTabFromSplitById(browser, TabId{tab});
            refresh();
            return ok;
          },
          [&](const SidebarMovePane& cmd) {
            // The Mac's moveTabInSplit: refused for a stored split and for
            // a slot the split does not have.
            const int tab = TabOfKey(tree, cmd.key, cmd.pane);
            std::string carried_split;
            std::vector<double> carried =
                cmd.carry_shares ? shares_of(tab, &carried_split)
                                 : std::vector<double>();
            const bool ok = tab != 0 && cmd.slot >= 0 &&
                            cmd.slot < kSidebarMaxPanes &&
                            TabOfKey(tree, cmd.key, cmd.slot) != 0 &&
                            !stored_split_row(cmd.key) &&
                            framework_->MoveTabInSplitById(
                                browser, TabId{tab}, cmd.slot);
            const auto from = static_cast<size_t>(cmd.pane);
            const auto to = static_cast<size_t>(cmd.slot);
            if (ok && from < carried.size() && to < carried.size()) {
              const double share = carried[from];
              carried.erase(carried.begin() + from);
              carried.insert(carried.begin() + to, share);
              put_shares(carried_split, carried);
            }
            refresh();
            return ok;
          },
          [&](const SidebarSetLayout& cmd) {
            bool ok = false;
            const std::string split_id = split_of(cmd.key);
            if (!split_id.empty()) {
              ok = framework_->UpdateSplitView(browser.value, split_id.c_str(),
                                               cmd.layout.c_str(), -1.0);
            }
            // The stored cell remembers the axis so the split reopens with
            // it — the cell itself, or the cell a split row's pane is bound to.
            std::string guid;
            if (cmd.key.kind == SidebarKey::Kind::kCell) {
              guid = cmd.key.id;
            } else {
              const int tab = TabOfKey(tree, cmd.key, 0);
              const auto owner = tree.owner_of.find(tab);
              if (owner != tree.owner_of.end()) {
                guid = owner->second.id;
              }
            }
            if (!guid.empty()) {
              ok = tab_store_.SetRowLayout(guid, cmd.layout) || ok;
            }
            refresh();
            return ok;
          },
          [&](const SidebarJoinGroup& cmd) {
            const int a = TabOfKey(tree, cmd.key, 0);
            if (a == 0) {
              return false;
            }
            const std::string ids = PaneIdsJson(tree, cmd.key);
            bool ok;
            if (cmd.group_id.empty()) {
              const char* created =
                  framework_->CreateTabGroupForTabs(browser.value, ids.c_str());
              ok = created && *created;
            } else {
              ok = framework_->AddTabsToGroup(browser.value, cmd.group_id.c_str(),
                                              ids.c_str());
            }
            refresh();
            return ok;
          },
          [&](const SidebarLeaveGroup& cmd) {
            const int a = TabOfKey(tree, cmd.key, 0);
            if (a == 0) {
              return false;
            }
            const std::string ids = PaneIdsJson(tree, cmd.key);
            const bool ok = framework_->RemoveTabsFromGroupByIds(browser.value, ids.c_str());
            refresh();
            return ok;
          },
          [&](const SidebarSetGroupCollapsed& cmd) {
            if (cmd.key.kind != SidebarKey::Kind::kGroup) {
              return false;
            }
            const bool ok = framework_->SetTabGroupCollapsed(
                browser.value, cmd.key.id.c_str(), cmd.collapsed);
            refresh();
            return ok;
          },
          [&](const SidebarBookmarkCopy& cmd) {
            const TabId tab_b{cmd.key.kind == SidebarKey::Kind::kSplit
                                  ? TabOfKey(tree, cmd.key, 1)
                                  : 0};
            if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)
              return StoreCoreTabs(slot,TabId{TabOfKey(tree,cmd.key,0)},tab_b,true,"",-1,false);
            return !StoreTabsById(slot, TabId{TabOfKey(tree, cmd.key, 0)},
                                  tab_b, /*as_bookmark=*/true, std::string(),
                                  /*insert_index=*/-1, /*bind=*/false)
                        .empty();
          },
          [&](const SidebarCloseSurface& cmd) {
            bool any = false;
            for (int pane = 0; pane < kSidebarMaxPanes; ++pane) {
              const TabId tab{TabOfKey(tree, cmd.key, pane)};
              if (tab.valid() && surfaces().ForOrigin(tab)) {
                CloseSurfacesForOrigin(tab);
                any = true;
              }
            }
            return any;
          },
          [&](const SidebarMoveToSpace& cmd) {
            if (cmd.key.kind == SidebarKey::Kind::kCell ||
                cmd.key.kind == SidebarKey::Kind::kFolder) {
              return MoveStoredRowToSpace(cmd.key.id, cmd.space_id, cmd.clone);
            }
            const TabId tab{TabOfKey(tree, cmd.key, 0)};
            if (!window_model_.FindTab(browser, tab)) {
              return false;
            }
            RequestTabToSpace(slot, tab, cmd.space_id, !cmd.clone);
            return true;
          },
          [&](const SidebarMoveRowsToSpace& cmd) {
            std::vector<TabId> tabs;
            bool acted = false;
            // A folder takes its subtree along; a selected row inside a
            // selected folder goes with the folder, not on its own (the
            // Mac's bookmarkRoots).
            std::set<std::string> folders;
            for (const SidebarKey& key : cmd.keys) {
              if (key.kind == SidebarKey::Kind::kFolder) {
                folders.insert(key.id);
              }
            }
            const auto inside_selected_folder = [&](const std::string& guid) {
              std::optional<PhiRow> row = tab_store_.Find(guid);
              for (int depth = 0; row && depth < 64; ++depth) {
                if (row->parent_guid.empty()) {
                  return false;
                }
                if (folders.count(row->parent_guid)) {
                  return true;
                }
                row = tab_store_.Find(row->parent_guid);
              }
              return false;
            };
            for (const SidebarKey& key : cmd.keys) {
              if (key.kind == SidebarKey::Kind::kCell ||
                  key.kind == SidebarKey::Kind::kFolder) {
                // A selected bookmark or folder: the stored row re-homes
                // (or copies) under the target Space's root.
                if (!inside_selected_folder(key.id)) {
                  acted = MoveStoredRowToSpace(key.id, cmd.space_id,
                                               cmd.clone) ||
                          acted;
                }
                continue;
              }
              const TabId tab{TabOfKey(tree, key, 0)};
              if (window_model_.FindTab(browser, tab)) {
                tabs.push_back(tab);
              }
            }
            if (tabs.empty()) {
              return acted;
            }
            RequestTabsToSpace(slot, tabs, cmd.space_id, !cmd.clone);
            return true;
          },
      },
      command);
}

void PhiCoordinator::UpgradeFavicon(SlotId slot,
                                    const std::string& url,
                                    PhiStoredRowView* view) const {
  if (!framework_) {
    return;
  }
  const int64_t browser = ResolveBrowser(slot).value;
  // The history-backed icon (async; misses schedule a fetch and repaint on
  // arrival) beats the 16px live-tab capture stored with the row — for
  // every pane of a split cell, not only the first (a split's pane B and
  // later panes kept their 16 px capture and drew it blurry).
  const auto upgrade = [&](const std::string& page_url,
                           std::vector<unsigned char>* bgra, int* stored_width,
                           int* stored_height) {
    if (page_url.empty()) {
      return;
    }
    int width = 0;
    int height = 0;
    const unsigned char* pixels = framework_->FaviconForUrlBgra(
        browser, page_url.c_str(), &width, &height);
    if (!pixels || width <= 0 || height <= 0 || width <= *stored_width) {
      return;
    }
    const size_t bytes =
        static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    // SAFETY: FaviconForUrlBgra reports the dimensions of the buffer it
    // just returned (scratch, valid until its next call: copied here).
    const auto span =
        UNSAFE_BUFFERS(base::span<const unsigned char>(pixels, bytes));
    bgra->assign(span.begin(), span.end());
    *stored_width = width;
    *stored_height = height;
  };
  upgrade(url, &view->favicon_bgra, &view->favicon_width,
          &view->favicon_height);
  upgrade(view->url_b, &view->favicon_b_bgra, &view->favicon_b_width,
          &view->favicon_b_height);
  for (PhiStoredRowView::ExtraPane& pane : view->more) {
    upgrade(pane.url, &pane.favicon_bgra, &pane.favicon_width,
            &pane.favicon_height);
  }
}

void PhiCoordinator::RequestOpen(int64_t slot, const std::string& url) {
  if (framework_ && !url.empty()) {
    framework_->OpenTab(ResolveBrowser(slot), url.c_str());
  }
}

std::string PhiCoordinator::LiveSplitLayout(BrowserId browser,
                                            TabId tab) const {
  const phi_framework::SplitSnapshot* split =
      window_model_.SplitOfTab(browser, tab);
  if (!split) {
    return std::string();
  }
  return split->layout == phi_framework::SplitLayout::kHorizontal
             ? "horizontal"
             : "vertical";
}

std::vector<TabId> PhiCoordinator::LaterSplitPanes(BrowserId browser,
                                                   TabId tab_a,
                                                   TabId tab_b) const {
  std::vector<TabId> later;
  const phi_framework::SplitSnapshot* split =
      window_model_.SplitOfTab(browser, tab_a);
  if (!split) {
    return later;
  }
  const std::vector<TabId> panes = PhiSplitPanes(*split);
  if (panes.size() < 3 ||
      std::find(panes.begin(), panes.end(), tab_b) == panes.end()) {
    return later;
  }
  for (const TabId pane : panes) {
    if (pane != tab_a && pane != tab_b) {
      later.push_back(pane);
    }
  }
  return later;
}

void PhiCoordinator::StoreSplitInternal(SlotId slot, TabId tab_a,
                                        TabId tab_b, bool as_bookmark,
                                        int insert_index,
                                        bool bind_bookmark) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    StoreCoreTabs(slot,tab_a,tab_b,as_bookmark,"",insert_index,!as_bookmark || bind_bookmark);return;
  }
  std::string profile_id, space_id;
  if (!framework_ || !OwnerForSlot(slot, &profile_id, &space_id)) {
    return;
  }
  const BrowserId browser = ResolveBrowser(slot);
  struct Pane {
    std::string title, url, favicon;
    int favicon_width = 0, favicon_height = 0;
  };
  const auto capture = [&](TabId tab, Pane* pane) {
    const phi_framework::TabSnapshot* live = window_model_.FindTab(browser, tab);
    if (!live) {
      return;
    }
    pane->title = live->title;
    pane->url = live->url;
    int width = 0, height = 0;
    const unsigned char* pixels = framework_->TabFaviconBgraById(
        browser.value, tab.value, &width, &height);
    if (pixels && width > 0 && height > 0) {
      const size_t bytes =
          static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
      // SAFETY: TabFaviconBgraById reports the buffer's own dimensions.
      const auto view =
          UNSAFE_BUFFERS(base::span<const uint8_t>(pixels, bytes));
      pane->favicon = base::Base64Encode(view);
      pane->favicon_width = width;
      pane->favicon_height = height;
    }
  };
  Pane a, b;
  capture(tab_a, &a);
  capture(tab_b, &b);
  if (a.url.empty() || b.url.empty()) {
    return;
  }
  // Remember the arrangement the live split is in, so pinning or
  // bookmarking a STACKED split reopens it stacked (the Mac persists the
  // layout on the stored rows, not just on live ones).
  std::string layout = LiveSplitLayout(browser, tab_a);
  // ONE row per split cell, pin or bookmark alike (docs/sidebar-architecture
  // §4.1): pane A is the row, pane B rides url_b/title_b/favicon_b. A live
  // pane binds by tag — TagFor(guid, false) / TagFor(guid, true). A pinned
  // split always binds; a split bookmark binds only on the drag path
  // (the Mac's bindLiveSplit), the menu leaves an independent copy.
  const std::string guid =
      as_bookmark
          ? tab_store_.AddBookmark(profile_id, space_id, std::string(),
                                   a.title, a.url, /*folder=*/false,
                                   a.favicon, a.favicon_width,
                                   a.favicon_height)
          : tab_store_.AddPinned(profile_id, space_id, a.title, a.url,
                                 a.favicon, a.favicon_width,
                                 a.favicon_height);
  if (!guid.empty()) {
    tab_store_.SetRowSecondary(guid, b.url, b.title, b.favicon,
                               b.favicon_width, b.favicon_height);
    // A split of three or four: the panes after the second ride the cell.
    const std::vector<TabId> more = LaterSplitPanes(browser, tab_a, tab_b);
    std::vector<PhiRow::ExtraPane> extras;
    for (const TabId tab : more) {
      Pane pane;
      capture(tab, &pane);
      if (!pane.url.empty()) {
        extras.push_back({pane.url, pane.title, pane.favicon, std::string(),
                          pane.favicon_width, pane.favicon_height});
      }
    }
    tab_store_.SetRowExtraPanes(guid, extras);
    if (!as_bookmark || bind_bookmark) {
      for (size_t i = 0; i < more.size(); ++i) {
        TagTab(browser, more[i].value,
               TagForPane(guid, static_cast<int>(i) + 2).c_str());
      }
    }
    if (insert_index >= 0) {
      tab_store_.Reorder(guid, insert_index);
    }
    if (!layout.empty()) {
      tab_store_.SetRowLayout(guid, layout);
    }
    if (!as_bookmark || bind_bookmark) {
      TagTab(browser, tab_a.value,
                                TagFor(guid, false).c_str());
      TagTab(browser, tab_b.value,
                                TagFor(guid, true).c_str());
    }
  }
  registry_.InvalidateAll();
}

// Every live tab, in every browser the model knows, whose tag binds it to
// the stored row `guid` — either pane. Across every browser because a
// profile- or app-scoped pin can be open in any of them.
std::vector<PhiCoordinator::BoundTab> PhiCoordinator::TabsBoundTo(
    const std::string& guid) const {
  std::vector<BoundTab> bound;
  for (const BrowserId browser : window_model_.Browsers()) {
    for (const phi_framework::TabSnapshot& tab :
         window_model_.Get(browser)->tabs) {
      SidebarTag parsed;
      if (ParseTag(tab.tag, &parsed) && parsed.guid == guid) {
        bound.push_back({browser, tab.id, parsed.pane});
      }
    }
  }
  return bound;
}

void PhiCoordinator::UnbindTabsOfMissingRows() {
  if (!framework_) {
    return;
  }
  // A synced delete removed rows under open tabs: those tabs become normal
  // tabs again, as RemoveStoredRow makes them.
  std::vector<BoundTab> stale;
  for (const BrowserId browser : window_model_.Browsers()) {
    for (const phi_framework::TabSnapshot& tab : window_model_.Get(browser)->tabs) {
      SidebarTag parsed;
      if (ParseTag(tab.tag, &parsed) && !parsed.guid.empty() &&
          !tab_store_.Find(parsed.guid)) {
        stale.push_back({browser, tab.id, parsed.pane});
      }
    }
  }
  for (const BoundTab& bound : stale) {
    TagTab(bound.browser, bound.tab.value, "");
  }
}

void PhiCoordinator::BeginGuestMigration(const std::string& target) {
  guest_rebind_.clear();
  guest_cleanup_pending_ = false;
  // Only the legacy route can use the LocalStore importer and its cleanup
  // journal. A retired core account must never write to the old store.
  if (core_ui_.store().route() != data_core::BrowserStore::Route::kLegacy) return;
  if (data_account_ != kGuestAccountId || target == kGuestAccountId) {
    return;
  }
  // The Guest store is read by path: its pending writes go first, then it
  // closes (the target opens after the import, in OpenDataAccount).
  FlushDirtyStores();
  local_store_.Close();
  const PhiGuestMigrationResult result = PhiMigrateGuestData(
      user_data_dir_, target,
      base::WideToUTF8(
          PhiStr("localData.bookmarks.importedFromGuestFolderTitle")));
  if (result.outcome == PhiGuestMigrationResult::Outcome::kImported) {
    guest_rebind_ = result.mappings.ModelGuids();
    guest_cleanup_pending_ = true;
  } else if (result.outcome != PhiGuestMigrationResult::Outcome::kNothing) {
    // The Guest data stays in the Guest account (kFailedGuestIntact) or
    // waits for a same-account retry at the next launch (kNeedsRecovery).
    LOG(ERROR) << "[PhiClient] guest data not moved: " << result.error;
  }
}

void PhiCoordinator::FinishGuestMigration(const std::string& target) {
  const bool legacy = core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy;
  if (!legacy) {
    if (!framework_ || target.empty() || target!=data_account_ || target!=guest_committed_account_)return;
    data_core::Trace("guest bindings "+std::to_string(guest_rebind_.size()));
    guest_committed_account_.clear();
    preferences_.SetGuestModeEnabled(false);
  }
  if (framework_ && !guest_rebind_.empty()) {
    // The Mac's rebindWindowControllers(migrationReceipt:): an open tab
    // bound to a Guest row follows it to the row it became.
    std::vector<std::pair<BoundTab, std::string>> moved;
    for (const BrowserId browser : window_model_.Browsers()) {
      for (const phi_framework::TabSnapshot& tab :
           window_model_.Get(browser)->tabs) {
        SidebarTag parsed;
        if (!ParseTag(tab.tag, &parsed)) {
          continue;
        }
        const auto mapped = guest_rebind_.find(parsed.guid);
        if (mapped != guest_rebind_.end() && mapped->second != parsed.guid) {
          moved.push_back({{browser, tab.id, parsed.pane},
                           TagForPane(mapped->second, parsed.pane)});
        }
      }
    }
    for (const auto& [bound, tag] : moved) {
      TagTab(bound.browser, bound.tab.value, tag.c_str());
    }
  }
  guest_rebind_.clear();
  UnbindTabsOfMissingRows();
  if (!legacy || !guest_cleanup_pending_) {
    return;
  }
  guest_cleanup_pending_ = false;
  std::string error;
  if (!PhiFinalizeGuestCleanup(user_data_dir_, target, &error)) {
    // The journal keeps it: the next launch retries (never a re-import).
    LOG(ERROR) << "[PhiClient] guest directory cleanup deferred: " << error;
  }
}

void PhiCoordinator::RemoveStoredRow(const std::string& guid) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
    core_ui_.DeleteTab(std::move(operation),guid,[](auto){});return;
  }
  if (tab_store_.Remove(guid)) {
    // Clear the identity tag from any tab bound to the removed row (either
    // pane) — it returns to the tab list as a normal tab, and a stale tag
    // would keep it excluded from tab groups (the Phi-managed rule).
    if (framework_) {
      for (const BoundTab& bound : TabsBoundTo(guid)) {
        TagTab(bound.browser, bound.tab.value, "");
      }
    }
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  }
}

bool PhiCoordinator::SetStoredRowIcon(const std::string& guid,
                                     const std::string& icon) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    data_core::UiSession::TabEdit edit;edit.icon=icon;return EditCoreStoredRow(guid,std::move(edit));
  }
  if (!tab_store_.SetRowIcon(guid, icon)) {
    return false;
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

bool PhiCoordinator::SetStoredRowUrl(const std::string& guid,
                                    const std::string& url) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    data_core::UiSession::TabEdit edit;edit.url=url;return EditCoreStoredRow(guid,std::move(edit));
  }
  if (!tab_store_.SetRowUrl(guid, url)) {
    return false;
  }
  // An open bound tab follows the edit in place, as on the Mac
  // (navigateOpenPinnedTab / 843817e5); one already there (Replace URL) is
  // left alone.
  if (framework_) {
    for (const auto& [browser, tab] :
         window_model_.TabsWithTag(TagFor(guid, false))) {
      const auto* live = window_model_.FindTab(browser, tab);
      if (live && live->url == url) {
        continue;
      }
      framework_->NavigateTabInPlace(browser.value, tab.value, url.c_str(),
                                     /*keep_current=*/false);
    }
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

std::vector<SidebarHost::StoredPane> PhiCoordinator::StoredSplitPanes(
    const std::string& guid) const {
  std::vector<StoredPane> panes;
  const std::optional<PhiRow> row = tab_store_.Find(guid);
  if (!row || row->url_b.empty()) {
    return panes;
  }
  panes.push_back({row->title, row->url});
  panes.push_back({row->title_b, row->url_b});
  for (const PhiRow::ExtraPane& pane : row->more) {
    panes.push_back({pane.title, pane.url});
  }
  return panes;
}

bool PhiCoordinator::SetStoredSplitPanes(const std::string& guid,
                                         const std::vector<StoredPane>& panes) {
  const std::optional<PhiRow> row = tab_store_.Find(guid);
  if (!row || row->url_b.empty() || panes.size() != 2 + row->more.size()) {
    return false;
  }
  for (const StoredPane& pane : panes) {
    if (pane.url.empty()) {
      return false;  // Every pane keeps an address.
    }
  }
  const std::vector<StoredPane> before = StoredSplitPanes(guid);
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    if(row->type!=PhiRowType::kBookmark)return false;
    std::vector<data_core::model::PaneView> core_panes;
    for(const auto& pane:panes)core_panes.push_back({pane.url,pane.title});
    std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
    std::weak_ptr<int> alive=core_owner_alive_;const auto space=row->space_id;
    return core_ui_.EditBookmarkPanes(std::move(operation),guid,core_panes,
        [this,alive,guid,space,before,panes](data_core::CommandWork::Result result){
      if(alive.expired())return;
      if(result.status!=data_core::CommandWork::Status::kCompleted){
        if(auto* shell=registry_.Get(SlotOfBrowser(BrowserForSpace(space))))
          PhiShowToast(shell->shell_hwnd(),shell->CurrentPalette(),PhiStr("library.saveFailed"));
        return;
      }
      // Navigate only the panes still bound to this row, after persistence.
      if(framework_)for(size_t i=0;i<panes.size();++i){
        if(before[i].url==panes[i].url)continue;
        for(const auto& [browser,tab]:window_model_.TabsWithTag(TagForPane(guid,static_cast<int>(i)))) {
          const auto* live=window_model_.FindTab(browser,tab);
          // A navigation after submission belongs to the user. Persist the
          // edit, but do not replace that newer page when the receipt arrives.
          if(live && live->url==before[i].url)
            framework_->NavigateTabInPlace(browser.value,tab.value,panes[i].url.c_str(),false);
        }
      }
    });
  }
  // Pane A is the cell's own row; B and the later panes ride it (or, for a
  // pin's B, its partner row). A pane that keeps its address keeps its
  // favicon.
  if (panes[0].url != row->url) {
    tab_store_.SetRowUrl(guid, panes[0].url);
  }
  if (!panes[0].title.empty() && panes[0].title != row->title) {
    tab_store_.RenameRow(guid, panes[0].title);
  }
  const bool same_b = panes[1].url == row->url_b;
  tab_store_.SetRowSecondary(guid, panes[1].url, panes[1].title,
                             same_b ? row->favicon_b_base64 : std::string(),
                             same_b ? row->favicon_b_width : 0,
                             same_b ? row->favicon_b_height : 0);
  std::vector<PhiRow::ExtraPane> extras;
  for (size_t i = 0; i < row->more.size(); ++i) {
    PhiRow::ExtraPane pane = row->more[i];
    const StoredPane& edited = panes[i + 2];
    if (edited.url != pane.url) {
      pane.favicon_base64.clear();
      pane.favicon_width = 0;
      pane.favicon_height = 0;
    }
    pane.url = edited.url;
    pane.title = edited.title;
    extras.push_back(std::move(pane));
  }
  tab_store_.SetRowExtraPanes(guid, extras);
  // An open split follows: each bound pane whose address changed loads it
  // (the Mac's navigateSplitPane).
  if (framework_) {
    for (size_t i = 0; i < panes.size() && i < before.size(); ++i) {
      if (panes[i].url == before[i].url) {
        continue;
      }
      for (const auto& [browser, tab] : window_model_.TabsWithTag(
               TagForPane(guid, static_cast<int>(i)))) {
        framework_->NavigateTabInPlace(browser.value, tab.value,
                                       panes[i].url.c_str(),
                                       /*keep_current=*/false);
      }
    }
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

bool PhiCoordinator::RewriteStoredSplit(
    const std::string& guid,
    const std::vector<PhiRow::ExtraPane>& panes) {
  // This legacy interface is synchronous. Core callers must use the atomic
  // command below and wait before publishing any live pane binding.
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return false;
  const std::optional<PhiRow> row = tab_store_.Find(guid);
  if (!row || row->url_b.empty() || panes.size() < 2 ||
      panes.size() > static_cast<size_t>(kSidebarMaxPanes)) {
    return false;
  }
  if (panes[0].url != row->url) {
    tab_store_.SetRowUrl(guid, panes[0].url);
  }
  if (!panes[0].title.empty() && panes[0].title != row->title) {
    tab_store_.RenameRow(guid, panes[0].title);
  }
  tab_store_.SetFavicon(guid, /*pane_b=*/false, panes[0].favicon_base64,
                        panes[0].favicon_width, panes[0].favicon_height);
  tab_store_.SetRowSecondary(guid, panes[1].url, panes[1].title,
                             panes[1].favicon_base64, panes[1].favicon_width,
                             panes[1].favicon_height);
  tab_store_.SetRowExtraPanes(
      guid, std::vector<PhiRow::ExtraPane>(panes.begin() + 2, panes.end()));
  return true;
}

namespace {

// The panes a split cell stores, each with its favicon, in slot order.
std::vector<PhiRow::ExtraPane> StoredPaneRecords(const PhiRow& row) {
  std::vector<PhiRow::ExtraPane> panes;
  panes.push_back({row.url, row.title, row.favicon_base64, std::string(),
                   row.favicon_width, row.favicon_height});
  panes.push_back({row.url_b, row.title_b, row.favicon_b_base64, std::string(),
                   row.favicon_b_width, row.favicon_b_height});
  for (const PhiRow::ExtraPane& pane : row.more) {
    panes.push_back(pane);
  }
  return panes;
}

}  // namespace

void PhiCoordinator::NoteStoredPaneClosing(int64_t browser_id, int tab_id) {
  const BrowserId browser{browser_id};
  const auto* tab = window_model_.FindTab(browser, TabId{tab_id});
  if (tab && !tab->tag.empty() && !tab->split_id.empty()) {
    stored_pane_closes_[browser_id][tab_id] = {tab->split_id, tab->tag};
  }
}

std::vector<TabId> PhiCoordinator::StoredPanesToDetach(
    const phi_framework::WindowSnapshot& snapshot) {
  const auto requests = stored_pane_closes_.find(snapshot.window.value);
  if (requests == stored_pane_closes_.end()) {
    return {};
  }
  std::set<TabId> detach;
  const auto incoming = [&](TabId id) {
    return std::ranges::find(snapshot.tabs, id, &TabSnapshot::id);
  };
  std::erase_if(requests->second, [&](const auto& request) {
    const TabId id{request.first};
    const StoredPaneClose& expected = request.second;
    const auto live = incoming(id);
    if (live != snapshot.tabs.end()) {
      return live->tag != expected.tag || live->split_id != expected.split_id;
    }
    const auto* before = window_model_.FindTab(snapshot.window, id);
    const auto* split = window_model_.FindSplit(snapshot.window, expected.split_id);
    SidebarTag cell;
    if (before && before->tag == expected.tag &&
        before->split_id == expected.split_id && split &&
        ParseTag(expected.tag, &cell)) {
      // Only a confirmed partial close frees the surviving panes. The cell
      // keeps its saved layout so it can still open the whole split.
      for (const TabId pane : PhiSplitPanes(*split)) {
        const auto survivor = incoming(pane);
        SidebarTag binding;
        if (survivor != snapshot.tabs.end() &&
            ParseTag(survivor->tag, &binding) && binding.guid == cell.guid) {
          detach.insert(pane);
        }
      }
    }
    return true;
  });
  if (requests->second.empty()) {
    stored_pane_closes_.erase(requests);
  }
  return {detach.begin(), detach.end()};
}

bool PhiCoordinator::CloseStoredSplitOfTab(int64_t browser_id, int tab_id) {
  const BrowserId browser{browser_id};
  const phi_framework::TabSnapshot* closing =
      window_model_.FindTab(browser, TabId{tab_id});
  SidebarTag tag;
  if (!framework_ || !closing || !ParseTag(closing->tag, &tag)) {
    return false;
  }
  const phi_framework::SplitSnapshot* split =
      window_model_.SplitOfTab(browser, TabId{tab_id});
  if (!split) {
    return false;  // A single stored tab: Ctrl+W closes just it.
  }
  // Copied: each close can change the model the split lives in.
  const std::vector<TabId> panes = PhiSplitPanes(*split);
  bool closed = false;
  for (const TabId pane : panes) {
    if (pane.value != tab_id) {
      closed = framework_->CloseTabById(browser_id, pane.value) || closed;
    }
  }
  // The focused pane last, so the strip does not activate a sibling pane
  // that is about to close (the Mac's split Close does the same).
  closed = framework_->CloseTabById(browser_id, tab_id) || closed;
  registry_.InvalidateAll();
  return closed;
}

void PhiCoordinator::NoteStoredPaneReplaced(int64_t browser_id,
                                            int evicted_tab,
                                            int incoming_tab) {
  const BrowserId browser{browser_id};
  const phi_framework::TabSnapshot* evicted =
      window_model_.FindTab(browser, TabId{evicted_tab});
  SidebarTag tag;
  if (!evicted || !ParseTag(evicted->tag, &tag) || !framework_) {
    return;
  }
  const std::optional<PhiRow> row = tab_store_.Find(tag.guid);
  if (!row || row->url_b.empty()) {
    return;
  }
  std::vector<PhiRow::ExtraPane> panes = StoredPaneRecords(*row);
  if (tag.pane >= static_cast<int>(panes.size())) {
    return;
  }
  // A pane that replaced another is saved as the page it shows. A tab
  // opened for the drop may not be in the model yet: pull the strip.
  phi_framework::WindowSnapshot strip;
  const phi_framework::TabSnapshot* incoming =
      window_model_.FindTab(browser, TabId{incoming_tab});
  if (!incoming && PhiWindowModel::Pull(framework_, browser, &strip)) {
    for (const phi_framework::TabSnapshot& tab : strip.tabs) {
      if (tab.id.value == incoming_tab) {
        incoming = &tab;
      }
    }
  }
  if (!incoming || incoming->url.empty()) {
    return;
  }
  PhiRow::ExtraPane saved;
  saved.url = incoming->url;
  saved.title = incoming->title.empty() ? incoming->url : incoming->title;
  int width = 0, height = 0;
  const unsigned char* pixels = framework_->TabFaviconBgraById(
      browser.value, incoming_tab, &width, &height);
  if (pixels && width > 0 && height > 0) {
    const size_t bytes =
        static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    // SAFETY: TabFaviconBgraById reports the buffer's own dimensions.
    const auto view = UNSAFE_BUFFERS(base::span<const uint8_t>(pixels, bytes));
    saved.favicon_base64 = base::Base64Encode(view);
    saved.favicon_width = width;
    saved.favicon_height = height;
  }
  panes[static_cast<size_t>(tag.pane)] = saved;
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    const TabId replacement{incoming_tab};
    const std::string replacement_url=incoming->url;
    const std::string replacement_tag=incoming->tag;
    std::weak_ptr<int> alive=core_owner_alive_;
    auto finished=[this,alive,browser,replacement,replacement_url,replacement_tag,
                   evicted_tab,tag](bool persisted){
      if(alive.expired() || !framework_)return;
      const auto* live=window_model_.FindTab(browser,replacement);
      if(live && live->url==replacement_url && live->tag==replacement_tag){
        if(persisted){
          const auto* old=window_model_.FindTab(browser,TabId{evicted_tab});
          if(old && old->tag==TagForPane(tag.guid,tag.pane))TagTab(browser,evicted_tab,"");
          TagTab(browser,replacement.value,TagForPane(tag.guid,tag.pane).c_str());
        }else{
          // A native replacement can inherit the old tag before persistence.
          // Keep the new live page, but don't claim it is the saved split.
          SidebarTag binding;
          if(ParseTag(live->tag,&binding) && binding.guid==tag.guid)
            TagTab(browser,replacement.value,"");
        }
      }
      if(!persisted)if(auto* shell=registry_.Get(SlotOfBrowser(browser)))
        PhiShowToast(shell->shell_hwnd(),shell->CurrentPalette(),PhiStr("library.saveFailed"));
      registry_.InvalidateAll();
    };
    // The pinned ABI has no atomic multi-Pin content edit. Never decompose
    // this operation into separate writes or touch the legacy database.
    if(row->type!=PhiRowType::kBookmark){finished(false);return;}
    std::vector<data_core::model::PaneView> core_panes;
    for(const auto& pane:panes)core_panes.push_back({pane.url,pane.title});
    std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
    if(!core_ui_.EditBookmarkPanes(std::move(operation),tag.guid,core_panes,
        [finished](data_core::CommandWork::Result result){
          finished(result.status==data_core::CommandWork::Status::kCompleted);
        }))finished(false);
    return;
  }
  if (!RewriteStoredSplit(tag.guid, panes)) {
    return;
  }
  TagTab(browser, evicted_tab, "");
  TagTab(browser, incoming_tab, TagForPane(tag.guid, tag.pane).c_str());
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
}

bool PhiCoordinator::IsTabAgentDriven(int tab_id) const {
  return agent_manager_.drives().IsMasked(tab_id);
}

bool PhiCoordinator::IsTabReclaimed(int tab_id) const {
  return agent_manager_.drives().IsReclaimed(tab_id);
}

void PhiCoordinator::RequestReclaimTab(int tab_id) {
  agent_manager_.drives().Reclaim(tab_id);
}

void PhiCoordinator::RequestReleaseTab(int tab_id) {
  agent_manager_.drives().Release(tab_id);
}

std::string PhiCoordinator::LastActiveSpaceId() const {
  return session_restore_->LastActiveSpaceId();
}

void PhiCoordinator::NoteActiveSpace(const std::string& space_id) {
  if (closing_all_windows_) {
    return;  // Frozen by QuitForUpdate on the focused window's Space.
  }
  if (PhiIsAgentSpaceId(space_id) || model::IsIncognitoSpaceId(space_id)) {
    // A hosted agent Space is never the one to restore first, and an
    // Incognito Space does not outlive the run (the slot is remembered on
    // its last regular Space, the Mac's persistableLandingSpaceId).
    return;
  }
  session_restore_->NoteActiveSpace(space_id);
  RememberStartupProfile();
  RefreshRestoreRecord();  // The window's landing Space.
}

// The live user window's Space, for the restore service's LastActiveSpaceId.
std::string PhiCoordinator::ActiveSpaceOfLiveWindow() const {
  // A regular window's regular Space, the foreground one first: an
  // incognito window (it nominally shows the default Space) or an
  // Incognito Space is never the Space to restore, and map order says
  // nothing about where the user is.
  const HWND foreground = ::GetForegroundWindow();
  std::string first;
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    const std::string& active = controller->active_space();
    if (active.empty() || model::IsIncognitoSpaceId(active) ||
        PhiIsAgentSpaceId(active)) {
      continue;
    }
    if (controller->shell_hwnd() == foreground) {
      return active;
    }
    if (first.empty()) {
      first = active;
    }
  }
  return first;
}

bool PhiCoordinator::HasSpace(const std::string& space_id) const {
  return space_manager_->Has(space_id);
}

void PhiCoordinator::ArmColdStartFallback(unsigned delay_ms) {
  if (msg_hwnd_) {
    ::SetTimer(msg_hwnd_, kColdStartFallbackTimer, delay_ms, nullptr);
  }
}

void PhiCoordinator::DisarmColdStartFallback() {
  if (msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kColdStartFallbackTimer);
  }
}

void PhiCoordinator::NoteRestorePlanned(const char* reason) {
  Transition(AppPhase::kRestorePlanned, reason);
}

void PhiCoordinator::NoteRestoring() {
  if (phase_ < AppPhase::kRestoring) {
    Transition(AppPhase::kRestoring, "parked");
  }
}

bool PhiCoordinator::RestoreSettled() const {
  return phase_ >= AppPhase::kSettled;
}

void PhiCoordinator::OnRestoreSettled(const char* reason) {
  if (crash_restore_in_flight_ && msg_hwnd_) {
    // The skipped crash session's replay settled: its windows are up (or
    // none came). The blank windows go a beat later, off this callback.
    ::SetTimer(msg_hwnd_, kCrashRestoreDoneTimer, kCrashRestoreDoneDelayMs,
               nullptr);
  }
  // A restore that produced no user window (the eager set matched nothing,
  // nothing restored, the cold start parked everything) leaves the process
  // alive with nothing on screen: open a default shell. A no-op when the
  // user has a window, so every path may ask.
  OpenDefaultShellIfNoUserWindow(reason);
  // A repair no window took (the restore brought the user's windows back
  // another way) must not steer a later window.
  session_restore_->TakeColdStartRepairSpace();
  if (phase_ < AppPhase::kSettled) {
    Transition(AppPhase::kSettled, reason);
    // Nothing sits between the two today; kept as distinct phases so a
    // post-settle step (a deferred migration, say) has a slot to land in.
    Transition(AppPhase::kRunning, "settled");
    // Auto Archive scans live windows only, once the session is back.
    tab_archive_->Start();
  }
  if (windowless_restore_in_flight_ && msg_hwnd_) {
    // A held open must find the restored or rescued window, so a rescue shell
    // on its way keeps it waiting (FinishRequestedSpaceBrowser). Else a turn
    // later: this is the framework's settlement callback.
    if (registry_.FindPendingSpace(SlotId(), DefaultSpaceId())) {
      awaiting_restore_fallback_ = true;
    } else {
      ::SetTimer(msg_hwnd_, kWindowlessRestoreTimer, 1, nullptr);
    }
  }
}

void PhiCoordinator::RunAfterWindowlessRestore(const char* entry,
                                               std::function<void()> open) {
  if (windowless_restore_in_flight_) {
    LOG(INFO) << "[PhiClient] " << entry << " waits for the session restore";
    opens_waiting_for_restore_.push_back(std::move(open));
    return;
  }
  if (registry_.FirstUserSlot().valid() || !framework_ || !msg_hwnd_ ||
      !CanUseBrowser() || !preferences_.RestoreLastSession()) {
    open();
    return;
  }
  LOG(INFO) << "[PhiClient] " << entry << " with no user window: restoring";
  opens_waiting_for_restore_.push_back(std::move(open));
  windowless_restore_in_flight_ = true;
  // The restore's settlement releases the opens; this is the backstop for one
  // that never reports.
  ::SetTimer(msg_hwnd_, kWindowlessRestoreTimer, kWindowlessRestoreWatchdogMs,
             nullptr);
  session_restore_->BeginWindowlessRestore();
}

void PhiCoordinator::ReleaseOpensWaitingForRestore(const char* exit) {
  if (msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kWindowlessRestoreTimer);
  }
  windowless_restore_in_flight_ = false;
  awaiting_restore_fallback_ = false;
  std::vector<std::function<void()>> opens;
  opens.swap(opens_waiting_for_restore_);
  LOG(INFO) << "[PhiClient] windowless restore over (" << exit << "): "
            << opens.size() << " open(s)";
  for (const std::function<void()>& open : opens) {
    open();
  }
}

void PhiCoordinator::OpenDefaultShellIfNoUserWindow(const char* reason) {
  if (registry_.FirstUserSlot().valid() || !framework_) {
    return;  // The user has a window; nothing to rescue.
  }
  if (!CanUseBrowser()) {
    // Behind the onboarding gate: GrantAccess asks again once the user is
    // through (a shell opened now would only sit hidden).
    LOG(INFO) << "[PhiClient] default-shell rescue deferred by the gate ("
              << reason << ")";
    return;
  }
  // A restore that produced no window would leave the process alive with
  // nothing on screen (lane 4 §6 item 6). Ask for a browser in the default
  // Space's profile with NO slot to attach to, which is how a request says
  // "host it as a new shell" (AttachRequestedSpaceBrowser). One at a time:
  // a second call before the first arrives would open two.
  std::string profile = "Default";
  // A cold start whose last-active Space lost its window (the replay report
  // said the session file no longer holds it) reopens THAT Space, as the
  // Mac's cold-start repair does; anything else gets the default Space.
  std::string default_space = session_restore_->TakeColdStartRepairSpace();
  if (default_space.empty() || !space_manager_->Has(default_space)) {
    default_space = DefaultSpaceId();
  } else {
    LOG(WARNING) << "[PhiClient] cold start repair: reopening Space "
                 << default_space;
  }
  if (const Space* space = space_manager_->Find(default_space)) {
    profile = space->profile_id;
  }
  if (registry_.FindPendingSpace(SlotId(), default_space)) {
    return;
  }
  LOG(WARNING) << "[PhiClient] no user window after restore (" << reason
               << "); opening a default shell in " << profile;
  PendingCreation pending;
  pending.space_id = default_space;
  RequestCreation(phi_framework::WindowKind::kSpace, profile,
                  /*incognito=*/false, BrowserId(), std::move(pending));
}

void PhiCoordinator::SettleRestore(const char* reason) {
  session_restore_->Settle(reason);
}

void PhiCoordinator::OnTabDistillable(int64_t window_id, int tab_id,
                                     bool distillable) {
  // Route to the shell hosting this browser (every browser a slot shows,
  // its original included, is bound in the registry).
  PhiShellWindow* controller =
      registry_.ControllerForBrowser(BrowserId{window_id});
  LOG(INFO) << "[PhiClient] Distillable win=" << window_id << " tab=" << tab_id
            << " d=" << distillable << " routed=" << (controller != nullptr);
  if (controller) {
    controller->NoteTabDistillable(TabId{tab_id}, distillable);
  }
}

void PhiCoordinator::OnUserOpenedLinkTab(
    int64_t window_id,
    int64_t tab_id,
    int64_t opener_tab_id,
    const std::string& opener_search_terms) {
  const BrowserId browser{window_id};
  if (const PhiSurfacePanel* panel = surfaces().Find(browser);
      framework_ && panel && panel->kind() == SidebarSurface::kPeek) {
    // Peek has its own hosted browser. A tab the user opened from a link
    // belongs in the opener's strip, with its WebContents and history intact.
    const BrowserId origin{panel->origin_window_id()};
    const auto* active = window_model_.ActiveTab(origin);
    const TabId previous = active ? active->id : TabId();
    const auto* peek_active = window_model_.ActiveTab(browser);
    const TabId opened{static_cast<int>(tab_id)};
    const bool background = peek_active && peek_active->id != opened;
    const HWND shell = ::GetAncestor(panel->hwnd(), GA_ROOT);
    const bool had_focus = FocusedPeekBrowser(shell) == browser;
    if (framework_->MoveTabToWindowById(browser, opened, origin) && background) {
      // The framework's move selects the arrival. Restore the previous
      // selection for background links and keep the preview interactive.
      if (previous.valid()) {
        framework_->ActivateTabById(origin.value, previous.value);
      }
      if (had_focus && ::GetForegroundWindow() == shell) {
        framework_->FocusBrowserWindow(browser.value);
      }
    }
    return;
  }
  PhiShellWindow* controller =
      registry_.ControllerForBrowser(BrowserId{window_id});
  if (controller) {
    controller->OnUserOpenedLinkTab(BrowserId{window_id},
                                    TabId(static_cast<int>(tab_id)),
                                    TabId(static_cast<int>(opener_tab_id)),
                                    opener_search_terms);
  }
}

void PhiCoordinator::NoteTabDistillable(int64_t window_id, int tab_id,
                                        bool distillable) {
  OnTabDistillable(window_id, tab_id, distillable);
}

void PhiCoordinator::OnExtensionMessage(const char* request_id,
                                        const char* sender_id,
                                        const char* type,
                                        const char* payload_json) {
  const std::string id = request_id ? request_id : "";
  const std::string sender = sender_id ? sender_id : "";
  const std::string message_type = type ? type : "";
  if (message_type == "bridge.chunk") {
    HandleBridgeChunk(id, sender,
                      payload_json && *payload_json ? payload_json : "{}");
    return;
  }
  if (HandleSitePreviewMessage(
          id, sender, message_type,
          payload_json && *payload_json ? payload_json : "{}")) {
    return;
  }
  if (folio_.HandleExtensionMessage(
          id, sender, message_type,
          payload_json && *payload_json ? payload_json : "{}")) {
    return;
  }
  if (surface_coordinator_.HandleExtensionMessage(
          id, sender, message_type,
          payload_json && *payload_json ? payload_json : "{}")) {
    return;
  }
  if (message_type == "getWindowTheme") {
    AnswerWindowTheme(id, payload_json && *payload_json ? payload_json : "{}");
    return;
  }
  // Nothing here speaks this type. Fail it rather than leave the extension
  // waiting out its own timeout for an answer that will never come.
  LOG(INFO) << "[PhiClient] unhandled extension message " << message_type
            << " from " << sender;
  if (framework_ && !id.empty()) {
    framework_->FailExtensionMessage(id.c_str(), "Unhandled message type");
  }
}

// getWindowTheme (the Sidecar's pages and Mirage; the Mac's
// CommonMessageRouter → WindowThemeMessageRouter.handleGetWindowTheme):
// `{windowId}` names a Space browser, or a surface's own browser (the
// Sidecar pane, a Peek), which takes its origin window's theme.
void PhiCoordinator::AnswerWindowTheme(const std::string& request_id,
                                       const std::string& payload_json) {
  if (!framework_ || request_id.empty()) {
    return;
  }
  const std::optional<base::DictValue> payload =
      base::JSONReader::ReadDict(payload_json, base::JSON_PARSE_RFC);
  const std::optional<double> window_id =
      payload ? payload->FindDouble("windowId") : std::nullopt;
  if (!window_id) {
    framework_->FailExtensionMessage(request_id.c_str(),
                                     "Invalid window theme request");
    return;
  }
  const BrowserId asked{static_cast<int64_t>(*window_id)};
  BrowserId palette_browser = asked;
  PhiShellWindow* window = registry_.ControllerForBrowser(asked);
  if (!window) {
    if (const PhiSurfacePanel* panel =
            surface_coordinator_.registry().Find(asked)) {
      palette_browser = BrowserId{panel->origin_window_id()};
      window = registry_.ControllerForBrowser(palette_browser);
    }
  }
  if (!window) {
    framework_->FailExtensionMessage(request_id.c_str(), "Window not found");
    return;
  }
  const std::string json = window->WindowThemeJson(palette_browser, asked.value);
  framework_->RespondToExtensionMessage(request_id.c_str(), json.c_str());
}

PhiShellWindow* PhiCoordinator::WindowShowingTab(TabId tab_id) {
  const std::optional<BrowserId> browser = window_model_.BrowserOfTab(tab_id);
  if (!browser) {
    return nullptr;
  }
  PhiShellWindow* window = registry_.ControllerForBrowser(*browser);
  // A slot hosts N Space browsers; only the one on screen "shows" the tab.
  return window && window->active_browser_id() == *browser ? window : nullptr;
}

SlotId PhiCoordinator::SlotForBrowser(BrowserId browser) const {
  const std::optional<SlotId> slot = registry_.SlotFor(browser);
  return slot ? *slot : SlotId();
}

void PhiCoordinator::PersistReaderStyle(const model::ReaderStyle& style) {
  preferences_.SetReaderStyle(style);
}

bool PhiCoordinator::PendingReplyShape(int request_id,
                                       bool* document,
                                       bool* include_html) {
  return dispatcher().PendingReplyShape(request_id, document, include_html);
}

void PhiCoordinator::CompleteReaderReply(int request_id, std::string json) {
  dispatcher().CompletePendingReply(request_id, std::move(json));
}

void PhiCoordinator::PostReaderExpand(BrowserId panel) {
  if (msg_hwnd_) {
    ::PostMessageW(msg_hwnd_, WM_PHI_READER_EXPAND,
                   static_cast<WPARAM>(panel.value), 0);
  }
}

void PhiCoordinator::PostReaderRetire(BrowserId panel) {
  if (msg_hwnd_) {
    ::PostMessageW(msg_hwnd_, WM_PHI_READER_RETIRE,
                   static_cast<WPARAM>(panel.value), 0);
  }
}

void PhiCoordinator::PostSurfaceTurn() {
  if (msg_hwnd_) {
    ::PostMessageW(msg_hwnd_, WM_PHI_SURFACE_TURN, 0, 0);
  }
}

bool PhiCoordinator::IsReaderOfferable(int tab_id,
                                       const std::string& url) const {
  return surface_coordinator_.IsReaderOfferable(tab_id, url);
}

bool PhiCoordinator::IsReaderActive(int tab_id, const std::string& url) const {
  return surface_coordinator_.IsReaderActive(tab_id, url);
}

void PhiCoordinator::RequestToggleSidecar(int tab_id) {
  if constexpr (!kPhiSupportsAI) {
    return;  // No Chat pane in the open-source build (supportsAI false).
  }
  surface_coordinator_.ToggleSidecar(TabId{tab_id});
}

void PhiCoordinator::RequestToggleReaderView(int tab_id,
                                             const std::string& url,
                                             const char* entry_point) {
  surface_coordinator_.RequestToggleReaderView(tab_id, url, entry_point);
}

bool PhiCoordinator::CanSaveToFolio(int tab_id) const {
  return folio_.CanSave(tab_id);
}

void PhiCoordinator::RequestSaveToFolio(int tab_id) {
  folio_.Save(tab_id);
}

void PhiCoordinator::RequestOpenFolio() {
  folio_.OpenLibrary();
}

// PhiFolio::Host --------------------------------------------------------------

void PhiCoordinator::RespondToExtension(const std::string& request_id,
                                        const std::string& json) {
  if (framework_ && !request_id.empty()) {
    framework_->RespondToExtensionMessage(request_id.c_str(), json.c_str());
  }
}

// Site Preview replies are correlated by requestId and acked at once (the
// Mac's ExtensionMessageRouter). Only Mirage speaks for site previews.
bool PhiCoordinator::HandleSitePreviewMessage(const std::string& request_id,
                                              const std::string& sender,
                                              const std::string& type,
                                              const std::string& payload) {
  const bool describe = type == PhiSitePreviewStore::kDescribeResultType;
  if (!describe && type != PhiSitePreviewStore::kQueryResultType) {
    return false;
  }
  if (sender == PhiReaderBridge::extension_id() && site_preview_store_) {
    if (describe) {
      site_preview_store_->HandleDescribeResult(payload);
    } else {
      site_preview_store_->HandleQueryResult(payload);
    }
  } else {
    LOG(WARNING) << "[SitePreview] " << type << " refused from " << sender;
  }
  if (framework_ && !request_id.empty()) {
    framework_->RespondToExtensionMessage(request_id.c_str(), "{}");
  }
  return true;
}

void PhiCoordinator::HandleBridgeChunk(const std::string& request_id,
                                       const std::string& sender,
                                       const std::string& payload) {
  // Half-delivered messages older than a minute are dropped.
  constexpr ULONGLONG kStaleMs = 60 * 1000;
  // The largest whole payload reassembled (the bridge caps one message at
  // 1 MiB; a reader article with its pictures runs to several).
  constexpr size_t kMaxBytes = 64u * 1024 * 1024;
  const ULONGLONG now = ::GetTickCount64();
  for (auto it = chunked_messages_.begin(); it != chunked_messages_.end();) {
    it = now - it->second.started > kStaleMs ? chunked_messages_.erase(it)
                                             : std::next(it);
  }
  const auto fail = [&](const char* error) {
    if (framework_ && !request_id.empty()) {
      framework_->RespondToExtensionMessage(
          request_id.c_str(),
          (std::string("{\"error\":\"") + error + "\"}").c_str());
    }
  };
  const std::optional<base::DictValue> chunk =
      base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
  const std::string* id = chunk ? chunk->FindString("id") : nullptr;
  const std::string* type = chunk ? chunk->FindString("type") : nullptr;
  const std::string* data = chunk ? chunk->FindString("data") : nullptr;
  const std::optional<int> seq = chunk ? chunk->FindInt("seq") : std::nullopt;
  const std::optional<int> total =
      chunk ? chunk->FindInt("total") : std::nullopt;
  if (!id || !type || !data || !seq || !total || *total < 1 ||
      *total > 1024 || *seq < 0 || *seq >= *total || *type == "bridge.chunk") {
    fail("invalid");
    return;
  }
  const std::string key = sender + "/" + *id;
  ChunkedMessage& message = chunked_messages_[key];
  if (message.total == 0) {
    message.type = *type;
    message.sender = sender;
    message.total = *total;
    message.parts.resize(static_cast<size_t>(*total));
    message.started = now;
  }
  if (message.total != *total || message.type != *type) {
    chunked_messages_.erase(key);
    fail("invalid");
    return;
  }
  std::string bytes;
  if (!base::Base64Decode(*data, &bytes)) {
    chunked_messages_.erase(key);
    fail("invalid");
    return;
  }
  std::string& part = message.parts[static_cast<size_t>(*seq)];
  if (part.empty() && !bytes.empty()) {
    ++message.received;
  }
  part = std::move(bytes);
  if (message.received < message.total) {
    if (*seq == message.total - 1) {
      // The last slice came before an earlier one: nothing to dispatch.
      chunked_messages_.erase(key);
      fail("incomplete");
      return;
    }
    if (framework_ && !request_id.empty()) {
      framework_->RespondToExtensionMessage(request_id.c_str(), "{}");
    }
    return;
  }
  std::string whole;
  for (const std::string& piece : message.parts) {
    if (whole.size() + piece.size() > kMaxBytes) {
      chunked_messages_.erase(key);
      fail("tooLarge");
      return;
    }
    whole += piece;
  }
  const std::string original = message.type;
  chunked_messages_.erase(key);
  // The original type's handler answers this last chunk's request.
  OnExtensionMessage(request_id.c_str(), sender.c_str(), original.c_str(),
                     whole.c_str());
}

bool PhiCoordinator::SitePreviewBroadcast(const std::string& type,
                                          const std::string& payload) {
  return BroadcastToExtensions(type, payload);
}

bool PhiCoordinator::SitePreviewAnyWindowOnScreen() const {
  for (PhiShellWindow* controller : registry_.Controllers()) {
    const HWND shell = controller->shell_hwnd();
    if (shell && ::IsWindowVisible(shell) && !::IsIconic(shell)) {
      return true;
    }
  }
  return false;
}

void PhiCoordinator::SitePreviewChanged() {
  for (PhiShellWindow* controller : registry_.Controllers()) {
    controller->OnSitePreviewChanged();
  }
}

bool PhiCoordinator::BroadcastToExtensions(const std::string& type,
                                           const std::string& payload_json) {
  return framework_ &&
         framework_->BroadcastToExtensions(type.c_str(), payload_json.c_str());
}

std::optional<PhiFolio::TabInfo> PhiCoordinator::FolioFindTab(
    int tab_id) const {
  const std::optional<BrowserId> browser =
      window_model_.BrowserOfTab(TabId{tab_id});
  if (!browser) {
    return std::nullopt;
  }
  const PhiWindowModel::Tab* tab = window_model_.FindTab(*browser, TabId{tab_id});
  if (!tab) {
    return std::nullopt;
  }
  PhiFolio::TabInfo info;
  info.window_id = browser->value;
  info.url = tab->url;
  info.title = tab->title;
  return info;
}

int64_t PhiCoordinator::FolioActiveWindow() const {
  // The window in front, else the first user window.
  const HWND foreground = ::GetForegroundWindow();
  PhiShellWindow* chosen = nullptr;
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (!controller->active_browser_id().valid()) {
      continue;
    }
    if (!chosen || controller->shell_hwnd() == foreground) {
      chosen = controller;
    }
  }
  return chosen ? chosen->active_browser_id().value : 0;
}

std::string PhiCoordinator::FolioProfileOfWindow(int64_t window_id) const {
  if (!framework_ || window_id == 0) {
    return std::string();
  }
  const char* json = framework_->WindowProfileJson(window_id);
  std::optional<base::DictValue> profile =
      base::JSONReader::ReadDict(json ? json : "", base::JSON_PARSE_RFC);
  const std::string* id = profile ? profile->FindString("id") : nullptr;
  return id ? *id : std::string();
}

std::vector<int64_t> PhiCoordinator::FolioWindowPerProfile() const {
  std::vector<int64_t> windows;
  std::set<std::string> profiles;
  for (PhiShellWindow* controller : registry_.Controllers()) {
    const BrowserId browser = controller->active_browser_id();
    if (!browser.valid()) {
      continue;
    }
    const std::string profile = FolioProfileOfWindow(browser.value);
    if (!profile.empty() && profiles.insert(profile).second) {
      windows.push_back(browser.value);
    }
  }
  return windows;
}

HWND PhiCoordinator::FolioShellForWindow(int64_t window_id) const {
  if (PhiShellWindow* window =
          registry_.ControllerForBrowser(BrowserId{window_id})) {
    return window->shell_hwnd();
  }
  return ShellForFocus();
}

namespace {
// Longer than Folio's 6 s; Ctrl+Z and the ⋯ row stay after it goes.
constexpr int kClearedTabsToastMs = 10000;
// How long the browser fullscreen exit hint stays up (the Mac's 5 s).
constexpr int kFullscreenHintToastMs = 5000;
// A restore whose snapshot never arrives must not lock the history.
constexpr uint64_t kClearTabsRestoreCapMs = 3000;
}  // namespace

bool PhiCoordinator::ClearTabsRestoring(BrowserId browser) const {
  const auto it = clear_tabs_.find(browser.value);
  return it != clear_tabs_.end() && it->second.restoring &&
         ::GetTickCount64() < it->second.restoring_deadline;
}

bool PhiCoordinator::ClearTabsAgentHeld(BrowserId browser) const {
  const PhiShellWindow* window = registry_.ControllerForBrowser(browser);
  return window && window->AgentHoldsInput();
}

bool PhiCoordinator::CanClearAllTabs(BrowserId browser) const {
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
  return snapshot && PhiCanClearAllTabs(snapshot->tabs) &&
         !ClearTabsRestoring(browser);
}

void PhiCoordinator::ClearAllTabs(BrowserId browser) {
  StartClearTabs(browser);
}

void PhiCoordinator::BeginCloseBatch(BrowserId browser,
                                      PhiClearedTabsBatch batch,
                                      PhiUndoEntry* replay) {
  batch.serial = ++cleared_tabs_serial_;
  batch.replay = replay != nullptr;
  if (replay) {
    replay->pending_close_serial = batch.serial;
  }
  clear_tabs_[browser.value].Begin(std::move(batch));
}

bool PhiCoordinator::StartClearTabs(BrowserId browser, PhiUndoEntry* replay) {
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
  if (!framework_ || !snapshot || !CanClearAllTabs(browser)) {
    return false;
  }
  const std::vector<TabId> candidates = PhiClearAllCandidates(snapshot->tabs);
  if (candidates.empty()) {
    return false;  // A foreground split with nothing behind it.
  }
  BeginCloseBatch(browser, PhiCaptureClearedTabs(*snapshot, candidates), replay);
  for (const TabId id : candidates) {
    framework_->CloseTabById(browser.value, id.value);
  }
  return true;
}

void PhiCoordinator::CloseTabsUndoable(BrowserId browser,
                                       const std::vector<TabId>& tabs) {
  StartCloseTabs(browser, tabs);
}

bool PhiCoordinator::StartCloseTabs(BrowserId browser,
                                    const std::vector<TabId>& tabs,
                                    PhiUndoEntry* replay) {
  if (!framework_ || tabs.empty()) {
    return false;
  }
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
  std::vector<TabId> live;
  if (snapshot) {
    for (const TabId tab : tabs) {
      if (window_model_.FindTab(browser, tab)) {
        live.push_back(tab);
      }
    }
  }
  const bool tracked = snapshot && !live.empty() && !ClearTabsRestoring(browser);
  if (tracked) {
    PhiClearedTabsBatch batch = PhiCaptureClearedTabs(*snapshot, live);
    batch.selection = true;
    BeginCloseBatch(browser, std::move(batch), replay);
  } else if (replay) {
    return false;
  }
  // One strip command (ABI 15); per tab when the framework refuses. The
  // batch takes a split's partners along, so a close that names only some
  // panes of a split (Ctrl+W on one pane) goes per tab.
  bool partial_split = false;
  if (snapshot) {
    std::set<int> named;
    for (const TabId tab : tabs) {
      named.insert(tab.value);
    }
    for (const phi_framework::SplitSnapshot& split : snapshot->splits) {
      const std::vector<TabId> panes = PhiSplitPanes(split);
      const auto in = std::count_if(panes.begin(), panes.end(),
                                    [&](TabId pane) {
                                      return named.count(pane.value) > 0;
                                    });
      if (in > 0 && in < static_cast<long>(panes.size())) {
        partial_split = true;
      }
    }
  }
  // The single-tab close records its exact recently-closed entry in the
  // framework. The batch command does not, so Undo cannot consume that
  // entry and a later Reopen Closed Tab opens the same tab again.
  if (tabs.size() == 1) {
    framework_->CloseTabById(browser.value, tabs.front().value);
    return tracked;
  }
  if (!partial_split &&
      framework_->CloseTabsByIds(browser, tabs.data(),
                                 static_cast<int>(tabs.size()))) {
    return tracked;
  }
  for (const TabId tab : tabs) {
    framework_->CloseTabById(browser.value, tab.value);
  }
  return tracked;
}

void PhiCoordinator::NoteClearedTabs(
    const phi_framework::WindowSnapshot& snapshot) {
  const auto it = clear_tabs_.find(snapshot.window.value);
  if (it == clear_tabs_.end()) {
    return;
  }
  PhiClearTabsHistory& history = it->second;
  // The restore's snapshot: the window shows the restored order now.
  history.restoring = false;
  std::set<int> live;
  for (const TabSnapshot& tab : snapshot.tabs) {
    live.insert(tab.id.value);
  }
  const uint64_t serial = history.NoteRemovals(live);
  // A batch's pages can go over several snapshots: each confirmed one is
  // archived as it goes, whether or not it is the batch's first.
  for (const PhiClearedTabsBatch& batch : history.batches) {
    ArchiveClosedPages(snapshot.window, batch);
  }
  // A batch out of every window's history (evicted, its window gone) can
  // no longer be undone: its entries stay archived, the bookkeeping goes.
  std::set<uint64_t> held;
  for (const auto& [window_id, window_history] : clear_tabs_) {
    for (const PhiClearedTabsBatch& batch : window_history.batches) {
      held.insert(batch.serial);
    }
  }
  std::erase_if(closed_archives_, [&](const auto& entry) {
    return held.count(entry.first) == 0;
  });
  if (serial == 0) {
    return;
  }
  const auto batch = std::ranges::find(history.batches, serial,
                                       &PhiClearedTabsBatch::serial);
  if (batch == history.batches.end()) {
    return;
  }
  RecordCloseEntry(snapshot.window, *batch);
  if (batch->selection || batch->replay) {
    return;  // No toast for a selection close or a replay.
  }
  // The Mac's toast names the shortcut; this one also carries the Undo as a
  // button, for the newest cleanup only. A newer cleanup replaces it.
  const BrowserId browser = snapshot.window;
  PhiShellWindow* window = registry_.ControllerForBrowser(browser);
  if (window && window->shell_hwnd()) {
    PhiShowToastWithAction(
        window->shell_hwnd(), window->CurrentPalette(),
        PhiStrF("tabs.clearAll.confirmation", {L"Ctrl+Z"}), std::wstring(),
        kClearedTabsToastMs, PhiStr("tabs.clearAll.undoFallback"),
        [this, browser, serial] {
          // Only while the cleanup is still the window's newest step.
          const SlotId slot = SlotOfBrowser(browser);
          const auto entry = window_undo_.find(slot.value);
          if (entry != window_undo_.end() && !entry->second.undo.empty() &&
              entry->second.undo.back().close_serial == serial) {
            RunUndo(slot, /*redo=*/false);
          }
        });
  }
}

void PhiCoordinator::ArchiveClosedPages(BrowserId browser,
                                        const PhiClearedTabsBatch& batch) {
  if (batch.closed.empty() || !tab_archive_) {
    return;
  }
  ClosedArchive& state = closed_archives_[batch.serial];
  // A page two closes of this window waited on (the first held by its
  // beforeunload, a later one confirmed) is gone for both, in the same
  // snapshot: the later close archives it in this same pass, with the page
  // it showed then, and its Undo (the first one Ctrl+Z reaches) takes the
  // entry back out. This one leaves it.
  if (const auto history = clear_tabs_.find(browser.value);
      history != clear_tabs_.end()) {
    for (const int id : batch.closed) {
      for (const PhiClearedTabsBatch& later : history->second.batches) {
        if (later.serial > batch.serial && later.closed.count(id)) {
          state.done.insert(id);
        }
      }
    }
  }
  // The Space this window shows, through its own controller (a Space can
  // be open in several windows): none for a Kiosk window. Incognito and
  // agent Spaces keep no archive, as Auto Archive. Nor does an incognito
  // window, which nominally shows an ordinary Space: the framework's word
  // (as Auto Archive's) or the shell's.
  const PhiShellWindow* window = registry_.ControllerForBrowser(browser);
  const PhiWindowModel::Snapshot* snapshot = window_model_.Get(browser);
  if ((snapshot && snapshot->incognito) || (window && window->is_incognito())) {
    state.done.insert(batch.closed.begin(), batch.closed.end());
    return;
  }
  const std::string space_id =
      window ? window->SpaceForBrowser(browser) : std::string();
  const model::Space* space = nullptr;
  for (const model::Space& candidate : space_manager().spaces()) {
    if (!space_id.empty() && candidate.id == space_id) {
      space = &candidate;
      break;
    }
  }
  if (!space || model::IsIncognitoSpaceId(space->id) ||
      PhiIsAgentSpaceId(space->id)) {
    state.done.insert(batch.closed.begin(), batch.closed.end());
    return;
  }
  std::map<int, const PhiClearedTabsBatch::Page*> pages;
  for (const PhiClearedTabsBatch::Page& page : batch.pages) {
    pages[page.id] = &page;
  }
  const auto draft = [&] {
    PhiTabArchiveRecord record;
    record.source_profile_id = space->profile_id;
    record.source_space_id = space->id;
    record.source_space_name = space->name;
    return record;
  };
  std::vector<PhiTabArchiveRecord> drafts;
  // A split whose panes are all gone is one entry. A pane closed while its
  // partners stay (closed on its own, or a partner refused its unload) is a
  // page of its own below.
  std::set<int> in_split;
  for (const SplitSnapshot& split : batch.splits) {
    const std::vector<TabId> panes = PhiSplitPanes(split);
    bool all_closed = true;
    bool waiting = false;
    bool bound = false;
    std::set<int> earlier;  // Panes already handled on their own.
    for (const TabId pane : panes) {
      all_closed = all_closed && batch.closed.count(pane.value) > 0;
      waiting = waiting || state.done.count(pane.value) == 0;
      if (state.done.count(pane.value)) {
        earlier.insert(pane.value);
      }
      const auto page = pages.find(pane.value);
      bound = bound || page == pages.end() || !page->second->tag.empty();
    }
    if (!all_closed || !waiting) {
      continue;
    }
    for (const TabId pane : panes) {
      in_split.insert(pane.value);
      state.done.insert(pane.value);
    }
    if (bound || !earlier.empty()) {
      // A pinned or bookmark-bound pane keeps its sidebar row, and a pane
      // that went first was archived on its own already: each remaining
      // pane is archived as a page of its own.
      for (const TabId pane : panes) {
        const auto page = pages.find(pane.value);
        if (earlier.count(pane.value) || page == pages.end() ||
            !page->second->tag.empty()) {
          continue;
        }
        PhiTabArchiveRecord record = draft();
        record.members.push_back({page->second->url, page->second->title});
        drafts.push_back(std::move(record));
      }
      continue;
    }
    PhiTabArchiveRecord record = draft();
    for (const TabId pane : panes) {
      const PhiClearedTabsBatch::Page& page = *pages[pane.value];
      record.members.push_back({page.url, page.title});
    }
    record.split_layout =
        split.layout == phi_framework::SplitLayout::kHorizontal ? "horizontal"
                                                                : "vertical";
    record.split_ratio = split.ratio;
    if (panes.size() > 2) {
      record.split_fractions = PhiSplitFractions(split);
    }
    drafts.push_back(std::move(record));
  }
  for (const PhiClearedTabsBatch::Page& page : batch.pages) {
    if (!batch.closed.count(page.id) || state.done.count(page.id) ||
        in_split.count(page.id)) {
      continue;
    }
    state.done.insert(page.id);
    if (!page.tag.empty()) {
      continue;
    }
    PhiTabArchiveRecord record = draft();
    record.members.push_back({page.url, page.title});
    drafts.push_back(std::move(record));
  }
  const std::vector<std::string> ids =
      tab_archive_->SaveClosed(std::move(drafts));
  state.ids.insert(state.ids.end(), ids.begin(), ids.end());
}

void PhiCoordinator::NoteReopenClosedTab(bool starting) {
  if (!starting) {
    // The command did not run: it brings nothing back.
    if (reopen_watch_ && --reopen_watch_->pending <= 0) {
      reopen_watch_.reset();
    }
    return;
  }
  // Long enough for the restored tab to commit its page.
  constexpr uint64_t kReopenWatchMs = 10000;
  // An expired watch that no snapshot ended is not carried over.
  if (reopen_watch_ && ::GetTickCount64() > reopen_watch_->deadline) {
    reopen_watch_.reset();
  }
  // The most recent close went around the close batches (a pinned tab's
  // Ctrl+W, a split chip's close): what comes back is not known.
  if (!unbatched_gone_.empty()) {
    reopen_watch_.reset();
    return;
  }
  // A close between two reopens: which tab comes back for which close can
  // no longer be told apart, so nothing is taken out.
  if (reopen_watch_ && reopen_watch_->serial != latest_confirmed_close_serial_) {
    reopen_watch_.reset();
    return;
  }
  if (!reopen_watch_) {
    ReopenWatch watch;
    // The close this reopen brings back is the most recent one now: a close
    // made while the tab comes back must not take its place.
    watch.serial = latest_confirmed_close_serial_;
    for (const BrowserId browser : window_model_.Browsers()) {
      std::set<int>& tabs = watch.before[browser.value];
      if (const phi_framework::WindowSnapshot* snapshot =
              window_model_.Get(browser)) {
        for (const TabSnapshot& tab : snapshot->tabs) {
          tabs.insert(tab.id.value);
        }
      }
    }
    reopen_watch_ = std::move(watch);
  }
  // A second reopen before the first one's tab showed up: both are awaited.
  ++reopen_watch_->pending;
  reopen_watch_->deadline = ::GetTickCount64() + kReopenWatchMs;
}

void PhiCoordinator::ForgetReopenedArchives(
    const phi_framework::WindowSnapshot& snapshot) {
  if (!reopen_watch_) {
    return;
  }
  if (::GetTickCount64() > reopen_watch_->deadline) {
    reopen_watch_.reset();
    return;
  }
  // A window that was not open: the reopen brought back a whole window,
  // whose tabs a window close left unarchived. Nothing more is awaited.
  const auto known = reopen_watch_->before.find(snapshot.window.value);
  if (known == reopen_watch_->before.end()) {
    reopen_watch_.reset();
    return;
  }
  // The new tabs once they show a page (the restored one commits its page
  // shortly after it appears): what one reopen brought back, each page as
  // many times as it came back.
  // A split comes back whole: while one of its new panes has no page yet,
  // none of them is taken, so the next snapshot reads them together.
  std::set<std::string> incomplete;
  for (const TabSnapshot& tab : snapshot.tabs) {
    if (known->second.count(tab.id.value) == 0 && tab.url.empty() &&
        !tab.split_id.empty()) {
      incomplete.insert(tab.split_id);
    }
  }
  std::map<std::string, int> urls;
  // What came back, a split counting once: one reopen each.
  std::set<std::string> units;
  for (const TabSnapshot& tab : snapshot.tabs) {
    if (known->second.count(tab.id.value) == 0 && !tab.url.empty() &&
        incomplete.count(tab.split_id) == 0) {
      known->second.insert(tab.id.value);
      ++urls[tab.url];
      units.insert(tab.split_id.empty()
                       ? "tab:" + std::to_string(tab.id.value)
                       : "split:" + tab.split_id);
    }
  }
  const int came = static_cast<int>(units.size());
  if (urls.empty()) {
    return;
  }
  // Each tab that came back answers a reopen: none is left waiting for a
  // tab that already arrived.
  const uint64_t serial = reopen_watch_->serial;
  reopen_watch_->pending -= came;
  if (reopen_watch_->pending <= 0) {
    reopen_watch_.reset();
  }
  // An incognito window brings back its own closes, never archived: the
  // same test as ArchiveClosedPages.
  const PhiShellWindow* window =
      registry_.ControllerForBrowser(snapshot.window);
  const PhiWindowModel::Snapshot* model = window_model_.Get(snapshot.window);
  if (!tab_archive_ || (model && model->incognito) ||
      (window && window->is_incognito())) {
    return;
  }
  const std::string space_id =
      window ? window->SpaceForBrowser(snapshot.window) : std::string();
  std::string profile_id;
  for (const model::Space& space : space_manager().spaces()) {
    if (!space_id.empty() && space.id == space_id) {
      profile_id = space.profile_id;
      break;
    }
  }
  if (profile_id.empty()) {
    return;
  }
  std::map<std::string, std::vector<std::string>> pages;
  for (const PhiTabArchiveRecord& record : tab_archive_->List(profile_id)) {
    for (const PhiTabArchiveRecord::Member& member : record.members) {
      pages[record.id].push_back(member.url);
    }
  }
  // Only the close that was the most recent when the reopen ran, in any
  // window (Reopen Closed Tab brings back the profile's latest close,
  // wherever it lands): an older archived copy of the same page is never
  // taken out. Nothing when that close is gone (undone, or out of every
  // window's history). An entry leaves only when all its pages came back,
  // a page as many times as the entry holds it: one pane of a split
  // reopened alone keeps the split's entry.
  const auto archived = closed_archives_.find(serial);
  if (archived == closed_archives_.end()) {
    return;
  }
  const auto came_back = [&](const std::vector<std::string>& members) {
    std::map<std::string, int> needed;
    for (const std::string& url : members) {
      ++needed[url];
    }
    for (const auto& [url, count] : needed) {
      const auto found = urls.find(url);
      if (found == urls.end() || found->second < count) {
        return false;
      }
    }
    return true;
  };
  // The last one saved first: Chromium reopens a batch's last closed tab
  // first, so of two entries for the same page the later one goes. One
  // reopen can bring back several entries (a split saved pane by pane when
  // one pane could not be archived): each tab that came back takes out at
  // most one entry.
  // A split's entry goes before single pages: a split that came back must
  // not leave its own entry for a single copy of one of its pages.
  std::vector<std::string>& ids = archived->second.ids;
  std::vector<std::string> gone;
  for (const bool splits : {true, false}) {
    for (auto id = ids.rbegin(); id != ids.rend(); ++id) {
      const auto entry = pages.find(*id);
      if (entry == pages.end() || (entry->second.size() > 1) != splits ||
          !came_back(entry->second)) {
        continue;
      }
      for (const std::string& url : entry->second) {
        if (--urls[url] <= 0) {
          urls.erase(url);
        }
      }
      gone.push_back(*id);
    }
  }
  if (gone.empty() || !tab_archive_->Delete(gone)) {
    return;
  }
  std::erase_if(ids, [&](const std::string& id) {
    return std::find(gone.begin(), gone.end(), id) != gone.end();
  });
}

bool PhiCoordinator::NoteCloseRemovals(
    const phi_framework::WindowSnapshot& snapshot) {
  // A tab that shows up in any window was moved, not closed.
  for (const TabSnapshot& tab : snapshot.tabs) {
    unbatched_gone_.erase(tab.id.value);
  }
  if (registry_.Kiosk(snapshot.window) || surfaces().Find(snapshot.window)) {
    return false;
  }
  const auto* before = window_model_.Get(snapshot.window);
  if (!before) {
    return false;
  }
  std::set<int> live;
  for (const TabSnapshot& tab : snapshot.tabs) {
    live.insert(tab.id.value);
  }
  const auto history = clear_tabs_.find(snapshot.window.value);
  uint64_t confirmed = 0;
  std::set<int> unbatched;
  for (const TabSnapshot& tab : before->tabs) {
    if (live.count(tab.id.value)) {
      continue;
    }
    const auto browsers = window_model_.Browsers();
    if (std::ranges::any_of(browsers, [&](BrowserId other) {
          return other != snapshot.window && window_model_.FindTab(other, tab.id);
        })) {
      continue;
    }
    uint64_t serial = 0;
    if (history != clear_tabs_.end()) {
      for (const PhiClearedTabsBatch& batch : history->second.batches) {
        if (batch.pending.count(tab.id.value)) {
          serial = std::max(serial, batch.serial);
        }
      }
    }
    if (serial) {
      confirmed = std::max(confirmed, serial);
    } else {
      unbatched.insert(tab.id.value);
    }
  }
  // A cancelled request never gets here. A delayed batch can become the
  // latest close even if its request predated a more recent confirmation.
  if (confirmed) {
    latest_confirmed_close_serial_ = confirmed;
    unbatched_gone_.clear();
  }
  const bool removed = confirmed != 0 || !unbatched.empty();
  unbatched_gone_.merge(unbatched);
  return removed;
}

std::vector<int> PhiCoordinator::RestoreClearedTabs(
    BrowserId browser,
    const PhiClearedTabsBatch& batch,
    PhiUndoIds& aliases) {
  // The tabs an Undo brings back must not pass for a reopen's.
  reopen_watch_.reset();
  // An Undo: the close never happened, so neither did its archiving.
  if (const auto archived = closed_archives_.find(batch.serial);
      archived != closed_archives_.end()) {
    if (!archived->second.ids.empty() && tab_archive_) {
      tab_archive_->Delete(archived->second.ids);
    }
    closed_archives_.erase(archived);
  }
  std::vector<int> restored;
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
  if (!framework_ || !snapshot) {
    return restored;
  }
  // The record in one call, so the strip goes straight from the cleared order
  // to the restored one and no focus moves.
  std::set<int> live;
  for (const TabSnapshot& tab : snapshot->tabs) {
    live.insert(tab.id.value);
  }
  std::map<int, const PhiClearedTabsBatch::Page*> pages;
  for (const PhiClearedTabsBatch::Page& page : batch.pages) {
    if (batch.closed.count(page.id)) {
      pages[page.id] = &page;
    }
  }
  base::ListValue order;
  for (const int id : batch.order) {
    base::DictValue entry;
    if (const auto page = pages.find(id); page != pages.end()) {
      entry.Set("key", base::NumberToString(id));
      entry.Set("url", page->second->url.empty() ? "about:blank"
                                                 : page->second->url);
      entry.Set("title", page->second->title);
    } else if (const int resolved = aliases.Tab(id); live.count(resolved)) {
      entry.Set("tabId", resolved);
    } else {
      continue;
    }
    order.Append(std::move(entry));
  }
  base::ListValue groups;
  for (const phi_framework::GroupSnapshot& group : batch.groups) {
    base::ListValue keys;
    for (const auto& [id, page] : pages) {
      if (page->group_id == group.id) {
        keys.Append(base::NumberToString(id));
      }
    }
    if (keys.empty()) {
      continue;
    }
    base::DictValue entry;
    entry.Set("keys", std::move(keys));
    const std::string current = aliases.Group(group.id);
    if (window_model_.FindGroup(browser, current)) {
      entry.Set("id", current);
    } else {
      entry.Set("title", group.title);
      entry.Set("color", PhiGroupColorFor(group.color).name);
      entry.Set("collapsed", group.collapsed);
    }
    groups.Append(std::move(entry));
  }
  base::ListValue splits;
  for (const phi_framework::SplitSnapshot& split : batch.splits) {
    const std::vector<TabId> panes = PhiSplitPanes(split);
    if (!std::all_of(panes.begin(), panes.end(), [&](const TabId pane) {
          return pages.count(pane.value) != 0;
        })) {
      continue;
    }
    base::ListValue keys;
    for (const TabId pane : panes) {
      keys.Append(base::NumberToString(pane.value));
    }
    base::ListValue fractions;
    for (const double share : PhiSplitFractions(split)) {
      fractions.Append(share);
    }
    base::DictValue entry;
    entry.Set("keys", std::move(keys));
    entry.Set("fractions", std::move(fractions));
    // Frameworks before the four-pane split read these instead.
    entry.Set("primaryKey", base::NumberToString(split.primary.value));
    entry.Set("secondaryKey", base::NumberToString(split.secondary.value));
    entry.Set("layout", split.layout == phi_framework::SplitLayout::kHorizontal
                            ? "horizontal"
                            : "vertical");
    entry.Set("ratio", split.ratio);
    splits.Append(std::move(entry));
  }
  const auto json = [](const base::ListValue& list) {
    std::string out;
    base::JSONWriter::Write(list, &out);
    return out;
  };
  const char* result =
      framework_->RestoreTabs(browser.value, json(order).c_str(),
                              json(groups).c_str(), json(splits).c_str());
  // {"key": newTabId, ...}, in the record's strip order.
  std::optional<base::DictValue> ids =
      base::JSONReader::ReadDict(result ? result : "", base::JSON_PARSE_RFC);
  if (!ids) {
    return restored;
  }
  // The framework returns tab IDs. Read their committed group IDs so earlier
  // close steps can find a recreated group by identity rather than by name.
  PhiWindowModel::Snapshot after;
  const bool read_groups =
      !batch.groups.empty() && PhiWindowModel::Pull(framework_, browser, &after);
  for (const int id : batch.order) {
    const std::optional<int> now = ids->FindInt(base::NumberToString(id));
    if (!now) {
      continue;
    }
    restored.push_back(*now);
    aliases.AliasTab(id, *now);
    const auto page = pages.find(id);
    if (page != pages.end() && page->second->muted) {
      // The page was muted when it closed and comes back muted.
      framework_->SetTabAudioMutedById(browser.value, *now, true);
    }
    if (read_groups && page != pages.end() && !page->second->group_id.empty()) {
      const auto tab = std::ranges::find(after.tabs, TabId{*now}, &TabSnapshot::id);
      if (tab != after.tabs.end() && !tab->group_id.empty()) {
        aliases.AliasGroup(page->second->group_id, tab->group_id);
      }
    }
  }
  return restored;
}

void PhiCoordinator::FolioShowToast(int64_t window_id,
                                    const std::wstring& title,
                                    const std::wstring& message,
                                    int duration_ms,
                                    const std::wstring& action_label,
                                    std::function<void()> action) {
  PhiShellWindow* window =
      registry_.ControllerForBrowser(BrowserId{window_id});
  if (!window) {
    window = registry_.ControllerForBrowser(BrowserId{FolioActiveWindow()});
  }
  if (!window || !window->shell_hwnd()) {
    return;
  }
  PhiShowToastWithAction(window->shell_hwnd(), window->CurrentPalette(), title,
                         message, duration_ms, action_label,
                         std::move(action));
}

PhiPreferences& PhiCoordinator::FolioPreferences() {
  return preferences_;
}

bool PhiCoordinator::FolioWindowIsOffTheRecord(int64_t window_id) const {
  const BrowserId browser{window_id};
  // The framework's word (the browser's profile is off the record) covers
  // incognito windows, Incognito Space browsers and peeks over them.
  if (const PhiWindowModel::Snapshot* snapshot = window_model_.Get(browser);
      snapshot && snapshot->incognito) {
    return true;
  }
  // And the shell's, should a snapshot lag its browser.
  const PhiShellWindow* window = registry_.ControllerForBrowser(browser);
  return window && (window->is_incognito() ||
                    model::IsIncognitoSpaceId(window->SpaceForBrowser(browser)));
}

void PhiCoordinator::FolioOpenTab(const std::string& url) {
  const int64_t window = FolioActiveWindow();
  if (framework_ && window != 0) {
    framework_->OpenTab(BrowserId{window}, url.c_str());
  }
}

void PhiCoordinator::SetFolioGlobalFolder(const std::string& path) {
  preferences_.SetFolioGlobalFolder(path);
}

void PhiCoordinator::SetFolioFolderOverride(const std::string& profile_id,
                                            const std::string& path) {
  preferences_.SetFolioFolderOverride(profile_id, path);
}

void PhiCoordinator::SetFolioAutoSaveOnSiteActions(bool enabled) {
  preferences_.SetFolioAutoSaveOnSiteActions(enabled);
}

void PhiCoordinator::OpenFolioAutoSaveSites() {
  folio_.OpenAutoSaveSites();
}

void PhiCoordinator::RequestCloseSurfaces(int tab_id) {
  surface_coordinator_.CloseSurfacesForOrigin(TabId{tab_id});
}

bool PhiCoordinator::RequestClosePartnerPeek(int64_t browser, int tab_id) {
  return surface_coordinator_.ClosePartnerPeek(BrowserId{browser},
                                               TabId{tab_id});
}

void PhiCoordinator::RequestDismissPeek(BrowserId peek) {
  PhiSurfacePanel* panel = surfaces().Find(peek);
  if (!framework_ || !panel || panel->kind() != SidebarSurface::kPeek) {
    return;
  }
  const BrowserId opener{panel->origin_window_id()};
  panel->NoteEndReason("closed");
  framework_->CloseBrowserWindow(peek.value);
  if (window_model_.Has(opener)) {
    framework_->FocusBrowserWindow(opener.value);
  }
}

bool PhiCoordinator::SurfaceFaviconForOrigin(int tab_id,
                                             std::vector<unsigned char>* bgra,
                                             int* width,
                                             int* height) {
  bgra->clear();
  *width = *height = 0;
  const PhiSurfacePanel* panel =
      surface_coordinator_.registry().ForOrigin(TabId{tab_id});
  if (!panel || !framework_) {
    return false;
  }
  // A reader shows the ORIGIN page (reader.html has no favicon of its
  // own); a peek shows the page it previews.
  int64_t window_id = panel->window_id();
  int64_t tab = panel->surface_tab_id();
  if (panel->kind() == SidebarSurface::kReader) {
    window_id = panel->origin_window_id();
    tab = panel->origin_tab_id();
  }
  if (tab <= 0) {
    return false;
  }
  const unsigned char* pixels = framework_->TabFaviconBgraById(
      window_id, static_cast<int>(tab), width, height);
  if (!pixels || *width <= 0 || *height <= 0) {
    return false;
  }
  const size_t bytes =
      static_cast<size_t>(*width) * static_cast<size_t>(*height) * 4;
  // SAFETY: the framework reports the dimensions of the buffer it returned.
  const auto view = UNSAFE_BUFFERS(base::span<const unsigned char>(pixels, bytes));
  bgra->assign(view.begin(), view.end());
  return true;
}

void PhiCoordinator::RaiseReaderPanels(int64_t slot) {
  surface_coordinator_.RaiseReaderPanels(SlotId{slot});
}

void PhiCoordinator::NoteContentLayoutChanged(int64_t slot) {
  surface_coordinator_.NoteContentLayoutChanged(SlotId{slot});
}

void PhiCoordinator::CanonicalizePinTags(BrowserId window_id) {
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(window_id);
  if (!framework_ || !snapshot) {
    return;
  }
  bool changed = false;
  for (const phi_framework::TabSnapshot& tab : snapshot->tabs) {
    SidebarTag parsed;
    if (tab.tag.empty() || !ParseTag(tab.tag, &parsed)) {
      continue;
    }
    const store::Tab* row = local_store_.FindTab(parsed.guid);
    if (!row || row->type != store::RowType::kPinnedTab) {
      continue;  // Bookmarks are one row: their tags never drift.
    }
    if (parsed.pane >= 2) {
      continue;  // A later pane rides the cell's own row: nothing drifts.
    }
    // The row this tab SHOWS: the tagged one, or for "#b" its partner.
    std::string shows = row->guid;
    if (parsed.pane_b) {
      if (!row->split_partner_guid) {
        continue;
      }
      shows = *row->split_partner_guid;
    }
    const std::optional<PhiRow> cell = tab_store_.Find(shows);
    if (!cell) {
      continue;
    }
    const std::string canonical = TagFor(cell->guid, cell->guid != shows);
    if (canonical != tab.tag) {
      TagTab(window_id, tab.id.value, canonical.c_str());
      changed = true;
    }
  }
  if (changed) {
    registry_.InvalidateAll();
  }
}

TabId PhiCoordinator::ActiveTabId(BrowserId browser) const {
  const phi_framework::TabSnapshot* active = window_model_.ActiveTab(browser);
  return active ? active->id : TabId();
}

void PhiCoordinator::NoteSlotActiveSpace(const std::string& space_id) {
  NoteActiveSpace(space_id);
  // Also the last word before a window closes whole (RequestClose): the
  // record holds the window as it stood, so the last window's close (which
  // freezes the record) keeps all of it.
  RefreshRestoreRecord();
}

void PhiCoordinator::NoteSpaceWindow(const std::string& space_id,
                                     int64_t browser_window_id) {
  // PHI-2444: no per-Space row to keep or overwrite (release review B6's
  // primary/secondary rows): the record is rebuilt from what each window
  // holds, so a second window of a Space is simply one more window of its
  // own group.
  if (model::IsIncognitoSpaceId(space_id) || browser_window_id <= 0) {
    return;  // Off the record: never a window a later run rebuilds.
  }
  RefreshRestoreRecord();
}

void PhiCoordinator::RefreshRestoreRecord() {
  if (session_restore_) {
    session_restore_->Refresh();
  }
}

bool PhiCoordinator::CollectRestoreGroups(
    std::vector<PhiSessionRestore::LiveGroup>* out) {
  if (closing_all_windows_ || phase_ >= AppPhase::kClosing) {
    return false;  // Exit or the last window: the record stays as it was.
  }
  // The key window first: its group is the one a cold start lands first.
  std::vector<PhiShellWindow*> controllers = registry_.UserControllers();
  if (PhiShellWindow* focused = FocusedUserController()) {
    auto it = std::find(controllers.begin(), controllers.end(), focused);
    if (it != controllers.end()) {
      std::rotate(controllers.begin(), it, it + 1);
    }
  }
  for (PhiShellWindow* controller : controllers) {
    if (controller->is_incognito() || controller->is_agent() ||
        controller->closing()) {
      continue;  // A window closing whole is closed: not written.
    }
    PhiSessionRestore::LiveGroup group;
    group.slot = controller->slot();
    for (const std::string& space_id : controller->space_order()) {
      if (PhiIsAgentSpaceId(space_id) || model::IsIncognitoSpaceId(space_id)) {
        continue;  // Agent and Incognito Spaces are not in the saved session.
      }
      const BrowserId browser = controller->BrowserIdForSpace(space_id);
      const Space* space = space_manager_->Find(space_id);
      if (!browser.valid() || !space) {
        continue;
      }
      group.windows.push_back({space_id, space->profile_id, browser.value});
    }
    if (group.windows.empty()) {
      continue;
    }
    // The Space on screen; an ephemeral one retreats to the window's last
    // regular Space (the Mac's persistableLandingSpaceId).
    const auto held = [&](const std::string& space_id) {
      return std::any_of(group.windows.begin(), group.windows.end(),
                         [&](const model::RememberedWindow& w) {
                           return w.space_id == space_id;
                         });
    };
    if (held(controller->active_space())) {
      group.active_space_id = controller->active_space();
    } else if (held(controller->last_regular_space())) {
      group.active_space_id = controller->last_regular_space();
    } else {
      group.active_space_id = group.windows.front().space_id;
    }
    out->push_back(std::move(group));
  }
  return !out->empty();
}

void PhiCoordinator::RecordAnalyticsEvent(const char* module,
                                          const char* event_name,
                                          const char* properties_json) {
  if (!module || !event_name) {
    return;
  }
  // Out to the collector (a no-op until one is configured), and into the ring
  // below so the harness can see what crossed regardless.
  PhiTelemetry::Get().RecordEvent(module, event_name,
                                  properties_json ? properties_json : "{}");
  AnalyticsEvent event;
  event.module = module;
  event.name = event_name;
  event.properties_json = properties_json ? properties_json : "{}";
  // The name and module go to the log; the PROPERTIES do not. The component's
  // privacy contract keeps event data out of logs, and this is a log the user
  // can read off disk.
  VLOG(1) << "[analytics] " << event.module << "/" << event.name;
  analytics_events_.push_back(std::move(event));
  while (analytics_events_.size() > kAnalyticsRingSize) {
    analytics_events_.pop_front();
  }
}

void PhiCoordinator::CaptureAnalytics(const char* module,
                                      const char* event_name,
                                      base::DictValue properties) {
  std::string json;
  base::JSONWriter::Write(properties, &json);
  RecordAnalyticsEvent(module, event_name, json.c_str());
}

void PhiCoordinator::NoteFirstTimeAction(const char* action) {
  base::DictValue props;
  if (first_time_actions_.Record(action, PhiNowUnixMs(), &props)) {
    CaptureAnalytics(kAnalyticsModuleApp, kEventFirstTimeAction,
                     std::move(props));
  }
}

void PhiCoordinator::RequestBrowserImport() {
  PhiShellWindow* focused = FocusedUserController();
  HWND owner = focused ? focused->shell_hwnd() : nullptr;
  std::string profile_id, space_id;
  if (!focused || !framework_ ||
      !OwnerForSlot(focused->slot(), &profile_id, &space_id)) {
    return;
  }
  if (ArcMigrationRunning()) {
    // The menu greys Import meanwhile; this is the other doors' answer.
    PhiNotice(owner, PhiStr("app.import"),
              PhiStr("app.browserMigration.preview.refusedRunning"));
    return;
  }
  if (focused->ShowsIncognito() || model::IsIncognitoSpaceId(space_id)) {
    // The Mac's unavailableInIncognito alert: an off-the-record profile
    // keeps nothing an import would bring.
    PhiAlert(owner,
             PhiStr("app.importBrowserData.unavailableInIncognito.title"),
             PhiStr("app.importBrowserData.unavailableInIncognito.message"),
             {{PhiStr("app.importBrowserData.unavailableInIncognito."
                      "dismissButton"),
               PhiAlertRole::kPrimary}},
             0, 0);
    return;
  }
  PhiImportTarget target;
  target.profile_id = profile_id;
  target.space_id = space_id;
  target.window_id = ResolveBrowser(focused->slot()).value;
  // "Space (Profile)" — the Mac's formatImportTargetLabel.
  const model::Space* space = FindSpaceIn(space_manager_->spaces(), space_id);
  std::wstring label =
      space ? base::UTF8ToWide(space->name)
            : std::wstring(PhiStr(
                  "oobe.importBrowserData.target.currentSpaceFallback"));
  const std::string profile_name = ProfileDisplayName(profile_id);
  if (!profile_name.empty()) {
    label += L" (" + base::UTF8ToWide(profile_name) + L")";
  }
  target.label = std::move(label);
  if (!PhiImportWindow::Current()) {
    CaptureAnalytics(kAnalyticsModuleImport, kEventImportViewed,
                     PhiImportViewedProperties());
  }
  PhiImportWindow::Open(this, target, owner);
}

bool PhiCoordinator::StartBrowserImport(const PhiImportRequest& request) {
  // Reentrancy gate: a second start while a run is unresolved would
  // overwrite the source the framework's completion is matched against.
  if (import_run_ || request.sources.empty() || !framework_) {
    return false;
  }
  if (ArcMigrationRunning() && !request.from_arc_migration) {
    // The Mac blocks an import while a migration runs; say why rather than
    // ignore the press.
    PhiImportWindow* window = PhiImportWindow::Current();
    PhiNotice(window ? window->hwnd() : nullptr, PhiStr("app.import"),
              PhiStr("app.browserMigration.preview.refusedRunning"));
    return false;
  }
  ImportRun run;
  run.request = request;
  run.started_tick = ::GetTickCount64();
  std::vector<std::string> sources;
  // The Mac sends the selections in source-name order.
  std::vector<PhiImportSource> by_name = request.sources;
  std::sort(by_name.begin(), by_name.end(),
            [](PhiImportSource a, PhiImportSource b) {
              return std::string_view(PhiImportSourceKey(a)) <
                     PhiImportSourceKey(b);
            });
  for (PhiImportSource source : by_name) {
    sources.push_back(PhiImportSourceKey(source));
    std::vector<std::string> types;
    auto it = request.types.find(source);
    if (it != request.types.end()) {
      for (PhiImportDataType type : it->second) {
        types.push_back(PhiImportDataTypeAnalytics(type));
        // Arc's bookmarks come from its sidebar, not from Chromium.
        if (type == PhiImportDataType::kBookmarks &&
            source != PhiImportSource::kArc) {
          run.chromium_bookmarks = true;
        }
      }
    }
    if (source == PhiImportSource::kFile) {
      run.chromium_bookmarks = true;  // The file's bookmarks are staged too.
    }
    CaptureAnalytics(kAnalyticsModuleImport, kEventImportTypesSelected,
                     PhiImportTypesSelectedProperties(
                         PhiImportSourceKey(source), std::move(types)));
  }
  CaptureAnalytics(kAnalyticsModuleImport, kEventImportStarted,
                   PhiImportStartedProperties(sources));
  // Validate the file before anything destructive: a path gone since it
  // was picked drops the file source as failed, not silently.
  if (std::find(run.request.sources.begin(), run.request.sources.end(),
                PhiImportSource::kFile) != run.request.sources.end()) {
    const DWORD attributes =
        ::GetFileAttributesW(run.request.file_path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
      std::erase(run.request.sources, PhiImportSource::kFile);
      run.failed.push_back(PhiImportSource::kFile);
      run.error_code = "file_unreadable";
    }
  }
  LOG(INFO) << "[Import] start: " << run.request.sources.size()
            << " source(s) into space " << request.target.space_id
            << " window " << request.target.window_id;
  // The Chromium bookmark model is the staging area: empty it so only this
  // run's bookmarks are copied out afterwards.
  if (run.chromium_bookmarks) {
    framework_->RemoveAllBookmarks(request.target.window_id);
  }
  import_run_ = std::move(run);
  RunNextImport();
  return true;
}

bool PhiCoordinator::BrowserImportRunning() const {
  // A migration imports each profile's data through this same run, so an
  // import started meanwhile would make the migration's own fail.
  return import_run_.has_value() || ArcMigrationRunning();
}

void PhiCoordinator::RunNextImport() {
  while (import_run_ && import_run_->next < import_run_->request.sources.size()) {
    ImportRun& run = *import_run_;
    const PhiImportSource source = run.request.sources[run.next++];
    const int64_t window = run.request.target.window_id;
    std::wstring status;
    if (source == PhiImportSource::kFile) {
      status = PhiStr("oobe.importBrowserData.progress.importingFile");
    } else {
      status = PhiStrF("oobe.importBrowserData.progress.importingBrowser",
                       {PhiImportSourceName(source)});
    }
    if (PhiImportWindow* window_ui = PhiImportWindow::Current();
        window_ui && !run.request.from_arc_migration) {
      window_ui->SetStatus(status);
    }
    bool started = false;
    std::string types;
    std::string profile;
    if (source != PhiImportSource::kFile) {
      // For Arc the bookmarks are its sidebar's: only the rest goes to
      // Chromium.
      auto it = run.request.types.find(source);
      if (it != run.request.types.end()) {
        for (PhiImportDataType type : it->second) {
          if (source == PhiImportSource::kArc &&
              type == PhiImportDataType::kBookmarks) {
            continue;
          }
          types += (types.empty() ? "" : ",") +
                   std::string(PhiImportDataTypeWire(type));
        }
        // How much history (PHI-2374): the framework imports it all
        // without the entry. An older framework skips the entry and
        // imports it all.
        const std::string limit =
            PhiHistoryImportLimitWire(run.request.history_limit);
        if (!limit.empty() &&
            std::find(it->second.begin(), it->second.end(),
                      PhiImportDataType::kHistory) != it->second.end()) {
          types += "," + limit;
        }
      }
      if (source == PhiImportSource::kArc) {
        if (types.empty()) {
          continue;  // Bookmarks only: nothing for Chromium to do.
        }
        if (!run.request.arc_space ||
            !run.request.arc_space->profile_directory) {
          // An unreadable Space profile imports its bookmarks only and never
          // falls back to Default's data; say so rather than skip silently.
          LOG(WARNING) << "[Import] Arc data skipped: the Space's profile is "
                          "unresolved";
          run.failed.push_back(source);
          if (run.error_code.empty()) {
            run.error_code = "source_import_failed";
          }
          continue;
        }
        profile = *run.request.arc_space->profile_directory;
      } else {
        auto p = run.request.profiles.find(source);
        if (p != run.request.profiles.end()) {
          profile = p->second;
        }
      }
    }
    // A running browser keeps its cookie store locked, and the framework
    // then leaves cookies out of the run and still reports success: take
    // them out here, where it can be logged and said (PHI-2466).
    if (source != PhiImportSource::kFile) {
      const std::string cookies(
          PhiImportDataTypeWire(PhiImportDataType::kCookies));
      std::string kept;
      bool had_cookies = false;
      bool kept_data = false;  // Anything but the history_limit= entry.
      size_t start = 0;
      while (start <= types.size()) {
        size_t end = types.find(',', start);
        if (end == std::string::npos) {
          end = types.size();
        }
        const std::string token = types.substr(start, end - start);
        start = end + 1;
        if (token.empty()) {
          continue;
        }
        if (token == cookies) {
          had_cookies = true;
          continue;
        }
        kept += (kept.empty() ? "" : ",") + token;
        kept_data = kept_data || token.rfind("history_limit=", 0) != 0;
      }
      if (had_cookies && PhiImportCookiesLocked(source, profile)) {
        LOG(WARNING) << "[Import] " << PhiImportSourceKey(source)
                     << " cookies skipped: the cookie store of profile '"
                     << (profile.empty() ? "Default" : profile)
                     << "' is locked (the browser is running)";
        run.cookies_skipped.push_back(source);
        types = kept;
        if (!kept_data) {
          continue;  // Cookies were all there was for Chromium to do.
        }
      }
    }
    // The framework may refuse at once and say so from inside the call: the
    // source is awaited before it is dispatched.
    run.awaiting = source;
    run.early_result.reset();
    run.dispatching = true;
    started = source == PhiImportSource::kFile
                  ? framework_->StartFileImport(
                        window, base::WideToUTF8(run.request.file_path).c_str())
                  : framework_->StartBrowserImport(
                        window, PhiImportSourceKey(source), profile.c_str(),
                        types.c_str());
    run.dispatching = false;
    run.accepted = run.accepted || started;
    if (started && run.early_result) {
      run.awaiting.reset();
      // A failure is WARNING: the default log level keeps it (PHI-2466).
      LOG_IF(INFO, *run.early_result)
          << "[Import] " << PhiImportSourceKey(source) << " finished at once";
      LOG_IF(WARNING, !*run.early_result)
          << "[Import] " << PhiImportSourceKey(source) << " failed at once";
      if (!*run.early_result) {
        run.failed.push_back(source);
        if (run.error_code.empty()) {
          run.error_code = "source_import_failed";
        }
      }
      continue;
    }
    if (!started) {
      run.awaiting.reset();
      LOG(WARNING) << "[Import] " << PhiImportSourceKey(source)
                   << " was not accepted";
      run.failed.push_back(source);
      if (run.error_code.empty()) {
        run.error_code = "source_import_failed";
      }
      continue;
    }
    return;  // OnImportCompleted continues.
  }
  if (import_run_) {
    FinishImportRun();
  }
}

void PhiCoordinator::NoteImportSourceDone(PhiImportSource source,
                                          bool success) {
  ImportRun& run = *import_run_;
  run.awaiting.reset();
  LOG_IF(INFO, success) << "[Import] " << PhiImportSourceKey(source)
                        << " finished";
  LOG_IF(WARNING, !success) << "[Import] " << PhiImportSourceKey(source)
                            << " failed";
  if (!success) {
    run.failed.push_back(source);
    if (run.error_code.empty()) {
      run.error_code = "source_import_failed";
    }
  }
  RunNextImport();
}

void PhiCoordinator::FinishImportRun() {
  ImportRun run = std::move(*import_run_);
  const PhiImportTarget& target = run.request.target;
  // The Space may have gone while the sources ran (the Mac's
  // importTargetSpaceIsWritable backstop): nothing lands then.
  const bool space_alive =
      FindSpaceIn(space_manager_->spaces(), target.space_id) != nullptr;
  int landed = 0;
  bool persisted = true;
  if (run.chromium_bookmarks) {
    std::optional<base::Value> tree = base::JSONReader::Read(
        framework_->AllBookmarksJson(target.window_id), base::JSON_PARSE_RFC);
    const int written =
        space_alive && tree && tree->is_list()
            ? PhiLandChromiumBookmarks(tab_store_, target.profile_id,
                                       target.space_id, tree->GetList())
            : -1;
    if (written < 0) {
      persisted = false;
      for (PhiImportSource source : run.request.sources) {
        if (source != PhiImportSource::kArc) {
          run.failed.push_back(source);
        }
      }
    } else {
      landed += written;
    }
  }
  const std::string arc_title =
      base::WideToUTF8(PhiStr("localData.bookmarks.importedFromArcFolderTitle"));
  const auto arc_types = run.request.types.find(PhiImportSource::kArc);
  if (run.request.arc_space && arc_types != run.request.types.end() &&
      std::find(arc_types->second.begin(), arc_types->second.end(),
                PhiImportDataType::kBookmarks) != arc_types->second.end()) {
    if (space_alive) {
      landed += PhiLandArcSpace(tab_store_, target.profile_id, target.space_id,
                                *run.request.arc_space, arc_title);
    } else {
      persisted = false;
      run.failed.push_back(PhiImportSource::kArc);
    }
  }
  if (space_alive) {
    PhiReorderImportedFolders(tab_store_, target.profile_id, target.space_id,
                              arc_title);
  }
  std::sort(run.failed.begin(), run.failed.end());
  run.failed.erase(std::unique(run.failed.begin(), run.failed.end()),
                   run.failed.end());
  if (!persisted && run.error_code.empty()) {
    run.error_code = "bookmark_persistence_failed";
  }
  // A run that left something out is said at WARNING, so the log a
  // feedback report carries holds it at the default level (PHI-2466).
  const bool degraded = !run.failed.empty() || !run.cookies_skipped.empty();
  std::ostringstream summary;
  summary << "[Import] done: " << landed << " bookmark(s) landed, "
          << run.failed.size() << " source(s) failed, cookies skipped for "
          << run.cookies_skipped.size() << " source(s)";
  LOG_IF(INFO, !degraded) << summary.str();
  LOG_IF(WARNING, degraded) << summary.str();

  std::vector<std::string> sources, failed;
  for (PhiImportSource source : run.request.sources) {
    sources.push_back(PhiImportSourceKey(source));
  }
  for (PhiImportSource source : run.failed) {
    sources.push_back(PhiImportSourceKey(source));  // file_unreadable's file
    failed.push_back(PhiImportSourceKey(source));
  }
  CaptureAnalytics(
      kAnalyticsModuleImport, kEventImportFinished,
      PhiImportFinishedProperties(
          std::move(sources), std::move(failed),
          static_cast<int>((::GetTickCount64() - run.started_tick) / 1000),
          run.failed.empty() ? std::string() : run.error_code));
  if (run.failed.empty()) {
    NoteFirstTimeAction(kFirstTimeActionImportFinished);
  }
  import_run_.reset();
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kProfiles);
  if (run.request.from_arc_migration) {
    NoteArcMigrationImportDone(run.failed.empty(), run.accepted,
                               !run.cookies_skipped.empty());
    return;  // The migration reports it; the import window ran nothing.
  }
  if (PhiImportWindow* window = PhiImportWindow::Current()) {
    window->Finish(run.failed, run.cookies_skipped);
  } else if (run.failed.empty() && !run.cookies_skipped.empty()) {
    // The window was closed mid-run; the skipped cookies still get said.
    PhiShellWindow* focused = FocusedUserController();
    PhiNotice(focused ? focused->shell_hwnd() : nullptr, PhiStr("app.import"),
              PhiImportCookiesSkippedText(run.cookies_skipped).c_str());
  } else if (!run.failed.empty()) {
    // The window was closed mid-run; the failure still gets said.
    std::wstring names;
    for (PhiImportSource source : run.failed) {
      names += (names.empty() ? L"" : L", ") +
               std::wstring(PhiImportSourceName(source));
    }
    PhiShellWindow* focused = FocusedUserController();
    PhiNotice(focused ? focused->shell_hwnd() : nullptr, PhiStr("app.import"),
              PhiStrF("oobe.importBrowserData.progress.completedWithErrors",
                      {names})
                  .c_str());
  }
}

void PhiCoordinator::NoteAppActivation(bool active) {
  // WM_ACTIVATEAPP reaches every top-level window of the process on each
  // transition. No analytics ride it any more: the Opened / Backgrounded
  // pair this used to capture was the Mac SDK's Cmd-Tab noise, and the Mac
  // (e748d9f4) now sends Application Opened once per launch (LoadStores).
  if (accelerators_) {
    accelerators_->OnAppActivationChanged();  // Alt+Tab is no solo Alt.
  }
}

void PhiCoordinator::NoteUserSpaceSwitched() {
  CaptureAnalytics(kAnalyticsModuleSpaces, kEventSpaceSwitched,
                   PhiSpaceSwitchedProperties(
                       static_cast<int>(space_manager_->spaces().size())));
}

bool PhiCoordinator::SetStoredRowLayout(const std::string& guid,
                                       const std::string& layout) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    data_core::UiSession::TabEdit edit;edit.layout=layout;return EditCoreStoredRow(guid,std::move(edit));
  }
  if (!tab_store_.SetRowLayout(guid, layout)) {
    return false;
  }
  registry_.InvalidateAll();
  return true;
}

bool PhiCoordinator::EditCoreStoredRow(const std::string& guid,data_core::UiSession::TabEdit edit){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  return core_ui_.EditTab(std::move(operation),guid,std::move(edit),[](auto){});
}
void PhiCoordinator::CorePinCreateWithReply(const std::string& profile,const std::string& space,
    const std::string& title,const std::string& url,std::optional<int64_t> index,int reply_id){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto done=[this,reply_id,profile](data_core::CommandWork::Result result){
    const auto* ids=result.status==data_core::CommandWork::Status::kCompleted && result.outcome ?
        std::get_if<data_core::host::Outcome::kCreated>(&result.outcome->kind) : nullptr;
    auto view=core_ui_.store().snapshot();
    const auto* row=ids && ids->ids.size()==1 && view && view->pins ? view->pins->Find(ids->ids.front()) : nullptr;
    base::DictValue response;response.Set("ok",row!=nullptr);
    if(row){response.Set("guid",row->id);response.Set("profileId",row->owner.profile.empty()?profile:row->owner.profile);response.Set("title",row->title);response.Set("url",row->url);}
    else response.Set("error",data_core::CommandWork::Failure(result));
    std::string json;base::JSONWriter::Write(response,&json);CompleteProfileReply(reply_id,json);
  };
  if(!core_ui_.CreatePin(std::move(operation),profile,space,title,url,index,std::move(done)))
    CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
}
void PhiCoordinator::CoreStoredRowWithReply(const std::string& guid,data_core::UiSession::TabEdit edit,bool remove,int reply_id){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto done=[this,reply_id](data_core::CommandWork::Result result){
    const bool ok=result.status==data_core::CommandWork::Status::kCompleted && result.outcome &&
        (result.outcome->kind.index()==data_core::host::Outcome::kChanged || result.outcome->kind.index()==data_core::host::Outcome::kUnchanged);
    CompleteProfileReply(reply_id,ok?std::string("{\"ok\":true}"):std::string("{\"ok\":false,\"error\":\"")+data_core::CommandWork::Failure(result)+"\"}");
  };
  const bool admitted=remove ? core_ui_.DeleteTab(std::move(operation),guid,done) : core_ui_.EditTab(std::move(operation),guid,std::move(edit),done);
  if(!admitted)CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
}

namespace {
data_core::model::OwnerKey CoreBookmarkOwner(const std::string& profile,const std::string& space){
  return space==store::kDefaultSpaceId ? data_core::model::OwnerKey::DefaultSpace(profile) : data_core::model::OwnerKey::Space(profile,space);
}
}
void PhiCoordinator::CoreBookmarkCreateWithReply(const std::string& profile,const std::string& space,
    const std::string& parent,const std::string& title,const std::string& url,bool folder,
    std::optional<int64_t> index,int reply_id){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto done=[this,reply_id,space](data_core::CommandWork::Result result){
    const auto* ids=result.status==data_core::CommandWork::Status::kCompleted && result.outcome ?
        std::get_if<data_core::host::Outcome::kCreated>(&result.outcome->kind) : nullptr;
    base::DictValue response;const bool ok=ids && ids->ids.size()==1 && core_ui_.store().snapshot() &&
        core_ui_.store().snapshot()->bookmarks && core_ui_.store().snapshot()->bookmarks->Find(ids->ids.front(),nullptr);
    response.Set("ok",ok);
    if(ok){response.Set("guid",ids->ids.front());response.Set("spaceId",space);}
    else response.Set("error",data_core::CommandWork::Failure(result));
    std::string json;base::JSONWriter::Write(response,&json);CompleteProfileReply(reply_id,json);
  };
  if(!core_ui_.CreateBookmark(std::move(operation),CoreBookmarkOwner(profile,space),parent,title,url,folder,index,std::move(done)))
    CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
}
bool PhiCoordinator::MoveCoreBookmark(const std::string& guid,const std::string& profile,
    const std::string& space,const std::string& parent,int index,int reply_id){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto done=[this,reply_id](data_core::CommandWork::Result result){
    if(reply_id<0)return;
    const bool ok=result.status==data_core::CommandWork::Status::kCompleted && result.outcome &&
        (result.outcome->kind.index()==data_core::host::Outcome::kChanged || result.outcome->kind.index()==data_core::host::Outcome::kUnchanged);
    CompleteProfileReply(reply_id,ok?std::string("{\"ok\":true}"):std::string("{\"ok\":false,\"error\":\"")+data_core::CommandWork::Failure(result)+"\"}");
  };
  const bool admitted=index>=-1 && core_ui_.MoveBookmark(std::move(operation),guid,CoreBookmarkOwner(profile,space),parent,
      index<0?std::nullopt:std::optional<int64_t>(index),std::move(done));
  if(!admitted && reply_id>=0)CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
  return admitted;
}

bool PhiCoordinator::RenameStoredRow(const std::string& guid,
                                     const std::string& name) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    data_core::UiSession::TabEdit edit;edit.title=name;return EditCoreStoredRow(guid,std::move(edit));
  }
  if (!tab_store_.RenameRow(guid, name)) {
    return false;
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

bool PhiCoordinator::RequestDuplicateBookmark(int64_t slot_number,const std::string& guid){
  const auto row=tab_store_.Find(guid);if(!row)return false;
  const char* action=row->type==PhiRowType::kBookmarkFolder ?
      "spaceUndo.action.addFolder":"spaceUndo.action.addBookmark";
  if(core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy){
    PhiUndoScope undo(this,slot_number,action);
    return !DuplicateBookmarkRow(guid).empty();
  }
  const SlotId slot{slot_number};
  if(!UndoRecordsIn(slot) || window_undo_[slot.value].replaying)return false;
  auto record=std::make_shared<data_core::UiSession::CloneHistory>();
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  std::weak_ptr<int> alive=core_owner_alive_;
  return core_ui_.DuplicateBookmark(std::move(operation),guid,record,
      [this,alive,slot,action,record](data_core::CommandWork::Result result){
    if(alive.expired())return;
    auto* shell=registry_.Get(slot);if(!shell)return;
    if(result.status!=data_core::CommandWork::Status::kCompleted){
      PhiShowToast(shell->shell_hwnd(),shell->CurrentPalette(),PhiStr("library.saveFailed"));return;
    }
    DropRedo(slot);
    if(!record->ready || !record->applied)return;
    PhiUndoEntry entry;entry.action=action;entry.space_id=shell->active_space();entry.browser=ResolveBrowser(slot).value;
    entry.core_replay=[this,alive,record](bool redo,std::function<void(bool)> done){
      if(alive.expired())return false;
      std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
      return core_ui_.ReplayBookmarkClone(std::move(operation),record,redo,
          [done=std::move(done)](data_core::CommandWork::Result result){
        done(result.status==data_core::CommandWork::Status::kCompleted);
      });
    };
    window_undo_[slot.value].Push(std::move(entry));
  });
}

std::string PhiCoordinator::DuplicateBookmarkRow(const std::string& guid) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return {};
  const std::optional<PhiRow> found = tab_store_.Find(guid);
  if (!found || (found->type != PhiRowType::kBookmark &&
                 found->type != PhiRowType::kBookmarkFolder)) {
    return std::string();
  }
  PhiRow copy = *found;  // AddBookmark may reallocate the store's rows.
  const bool folder = copy.type == PhiRowType::kBookmarkFolder;
  if (!folder) {
    if (copy.url.empty()) {
      return std::string();
    }
    // An open bookmark is copied as its panes show now. The live panes line
    // up with the saved ones only while the split still has the saved pane
    // count; otherwise the saved fields stand (the Mac copies a split that
    // gained or lost panes as it is now; the Windows row keeps its shape).
    const size_t saved_panes =
        copy.url_b.empty() ? 1 : 2 + copy.more.size();
    std::vector<const phi_framework::TabSnapshot*> live(saved_panes, nullptr);
    size_t bound_count = 0;
    for (const BoundTab& b : TabsBoundTo(guid)) {
      if (b.pane >= 0 && static_cast<size_t>(b.pane) < saved_panes) {
        live[static_cast<size_t>(b.pane)] =
            window_model_.FindTab(b.browser, b.tab);
      }
      ++bound_count;
    }
    if (bound_count == saved_panes) {
      const auto take = [](const phi_framework::TabSnapshot* tab,
                           std::string* url, std::string* title) {
        if (tab && !tab->url.empty()) {
          *url = tab->url;
          if (!tab->title.empty()) {
            *title = tab->title;
          }
        }
      };
      take(live[0], &copy.url, &copy.title);
      if (saved_panes > 1) {
        take(live[1], &copy.url_b, &copy.title_b);
        for (size_t i = 0; i < copy.more.size(); ++i) {
          take(live[2 + i], &copy.more[i].url, &copy.more[i].title);
        }
      }
    }
  }
  // A folder is copied with everything in it; a bookmark carries its
  // favicon, its other panes, their arrangement and its icon.
  const std::string added = CloneBookmarkSubtree(copy, copy.profile_id,
                                                 copy.space_id,
                                                 copy.parent_guid);
  if (added.empty()) {
    return added;
  }
  // AddBookmark appends: move the copy right below the original.
  const std::vector<PhiRow> siblings = tab_store_.BookmarksFor(
      copy.profile_id, copy.space_id, copy.parent_guid, PhiFaviconForm::kNone);
  for (size_t i = 0; i < siblings.size(); ++i) {
    if (siblings[i].guid == guid) {
      tab_store_.Move(added, copy.parent_guid, static_cast<int>(i) + 1);
      break;
    }
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return added;
}

std::string PhiCoordinator::AddBookmarkFolder(int64_t slot,
                                              const std::string& parent_guid,
                                              const std::string& title) {
  std::string profile_id, space_id;
  if (title.empty() || !OwnerForSlot(SlotId{slot}, &profile_id, &space_id)) {
    return std::string();
  }
  const std::string guid = tab_store_.AddBookmark(
      profile_id, space_id, parent_guid, title, std::string(),
      /*folder=*/true, std::string(), 0, 0);
  if (!guid.empty()) {
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  }
  return guid;
}

std::string PhiCoordinator::AddBookmarkRow(int64_t slot,
                                           const std::string& parent_guid,
                                           const std::string& title,
                                           const std::string& url) {
  std::string profile_id, space_id;
  if (url.empty() || !OwnerForSlot(SlotId{slot}, &profile_id, &space_id)) {
    return std::string();
  }
  const std::string guid = tab_store_.AddBookmark(
      profile_id, space_id, parent_guid, !title.empty() ? title : url, url,
      /*folder=*/false, std::string(), 0, 0);
  if (!guid.empty()) {
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  }
  return guid;
}

bool PhiCoordinator::MoveStoredRowToSpace(const std::string& guid,
                                          const std::string& space_id,
                                          bool clone) {
  const std::optional<PhiRow> found = tab_store_.Find(guid);
  const bool folder =
      found && found->type == PhiRowType::kBookmarkFolder;
  if (!found || (found->type != PhiRowType::kBookmark && !folder) ||
      (!folder && found->url.empty()) || found->space_id == space_id) {
    return false;  // Pins do not travel between Spaces this way.
  }
  const PhiRow row = *found;  // AddBookmark may reallocate the store's rows.
  const Space* target = space_manager_->Find(space_id);
  if (!target) {
    return false;
  }
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    if(!clone)return MoveCoreBookmark(guid,target->profile_id,target->id,"",-1);
    std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
    return core_ui_.CloneBookmark(std::move(operation),guid,
        CoreBookmarkOwner(target->profile_id,target->id),"",std::nullopt,[](auto){});
  }
  if (!clone) {
    // A MOVE is the Mac's moveBookmarks(toSpace:): the same row — its
    // identity, and with it its sync id — re-homed under the target's
    // root, with the move recorded as a location edit. Tabs bound to it in
    // the source Space go back to being plain tabs there, as before.
    // A folder's subtree goes with it (the store retags it); every tab
    // bound to a bookmark in it is let go in the source Space (the Mac's
    // detachedBookmarkGuids).
    std::vector<BoundTab> bound = TabsBoundTo(guid);
    if (folder) {
      for (const PhiRow& inner :
           tab_store_.BookmarkTree(row.profile_id, row.space_id,
                                   PhiFaviconForm::kNone)) {
        if (inner.guid != guid && FolderHolds(guid, inner.guid)) {
          const std::vector<BoundTab> more = TabsBoundTo(inner.guid);
          bound.insert(bound.end(), more.begin(), more.end());
        }
      }
    }
    if (!local_store_.MoveBookmarksToSpace({guid}, row.profile_id,
                                           target->profile_id, space_id,
                                           std::nullopt, std::nullopt)) {
      return false;
    }
    if (framework_) {
      for (const BoundTab& b : bound) {
        TagTab(b.browser, b.tab.value, "");
      }
    }
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
    return true;
  }
  if (folder) {
    // A folder's CLONE copies the whole subtree under the target's root
    // (the Mac's cloneBookmarks with a folder).
    const bool ok = !CloneBookmarkSubtree(row, target->profile_id, space_id,
                                          std::string())
                         .empty();
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
    return ok;
  }
  // A CLONE is a new bookmark (the Mac's cloneBookmarks): at the target's
  // root, carrying the favicon and — for a split bookmark — the second pane
  // and its arrangement.
  const std::string added = tab_store_.AddBookmark(
      target->profile_id, space_id, std::string(), row.title, row.url,
      /*folder=*/false, row.favicon_base64, row.favicon_width,
      row.favicon_height);
  if (added.empty()) {
    return false;
  }
  if (!row.url_b.empty()) {
    tab_store_.SetRowSecondary(added, row.url_b, row.title_b,
                               row.favicon_b_base64, row.favicon_b_width,
                               row.favicon_b_height);
    tab_store_.SetRowExtraPanes(added, row.more);
  }
  if (!row.layout.empty()) {
    tab_store_.SetRowLayout(added, row.layout);
  }
  if (!row.icon.empty()) {
    tab_store_.SetRowIcon(added, row.icon);
  }
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

int PhiCoordinator::SidebarWidth() const {
  return preferences_.SidebarWidth();
}

void PhiCoordinator::SetSettingsWindowSize(int width, int height) {
  preferences_.RequestSettingsWindowSize(width, height);
}

void PhiCoordinator::RequestSidebarWidth(int dip) {
  preferences_.RequestSidebarWidth(dip);
}

int PhiCoordinator::SidecarPaneWidth() const {
  return preferences_.SidecarPaneWidth();
}

void PhiCoordinator::RequestSidecarPaneWidth(int dip) {
  preferences_.RequestSidecarPaneWidth(dip);
}

bool PhiCoordinator::ShellFrameForContent(const RECT& content,
                                          RECT* shell) const {
  return preferences_.ShellFrameForContent(content, shell);
}

void PhiCoordinator::RememberShellFrame(const RECT& previous,
                                        const RECT& content,
                                        const RECT& shell) {
  preferences_.RememberShellFrame(previous, content, shell);
}

void PhiCoordinator::ReorderSpace(const std::string& space_id, int new_index) {
  space_manager_->ReorderSpace(space_id, new_index);
}

namespace {
// The Mac OverlayToastCenter's default duration.
constexpr int kBookmarkSavedToastMs = 3000;
}  // namespace

void PhiCoordinator::RequestBookmarkActiveTab(int64_t slot_number,
                                              int64_t browser_number) {
  const SlotId slot{slot_number};
  std::string profile_id, space_id;
  if (!framework_ || !OwnerForSlot(slot, &profile_id, &space_id)) {
    return;
  }
  // The page in front of the user: the slot's shown browser, or the Peek
  // presented over it, whose own browser the caller names (the Mac's
  // pageCommandTarget — a peek's page is never the strip-active tab).
  const BrowserId browser =
      browser_number ? BrowserId{browser_number} : ResolveBrowser(slot);
  std::string title, url;
  if (const phi_framework::WindowSnapshot* window =
          window_model_.Get(browser)) {
    url = window->nav.url;
    title = window->nav.title;
  }
  if (url.empty()) {
    return;  // Nothing to bookmark (the Mac disables the item then).
  }
  // The Mac's toggleBookmark (PHI-2202): a page the Space already keeps as
  // a single-page bookmark is not saved twice; either way a toast says what
  // happened ("Added to Bookmarks" / "Already Bookmarked"), and its Edit
  // button opens the bookmark's editor on demand. Saving never blocks.
  std::string guid;
  for (const PhiRow& row : tab_store_.BookmarkTree(
           profile_id, space_id, PhiFaviconForm::kNone)) {
    if (row.type == PhiRowType::kBookmark && row.url_b.empty() &&
        row.url == url) {
      guid = row.guid;
      break;
    }
  }
  const bool already_bookmarked = !guid.empty();
  if (!already_bookmarked) {
    int fw = 0, fh = 0;
    const std::string favicon = CaptureFavicon(browser, &fw, &fh);
    guid = tab_store_.AddBookmark(profile_id, space_id, std::string(), title,
                                  url, /*folder=*/false, favicon, fw, fh);
    if (guid.empty()) {
      return;
    }
    registry_.InvalidateAll();
  }
  PhiShellWindow* window = registry_.ControllerForBrowser(browser);
  if (!window) {
    window = ControllerForSlot(slot);
  }
  if (!window || !window->shell_hwnd()) {
    return;
  }
  const HWND owner = window->shell_hwnd();
  PhiShowToastWithAction(
      owner, window->CurrentPalette(),
      PhiStr(already_bookmarked ? "browser.bookmarkShortcut.alreadySavedToast"
                                : "browser.bookmarkShortcut.savedToast"),
      std::wstring(), kBookmarkSavedToastMs,
      PhiStr("browser.bookmarkShortcut.editAction"), [this, owner, guid] {
        // Resolved at the click: the bookmark may be gone by then.
        const std::optional<PhiRow> row = tab_store_.Find(guid);
        if (!row || row->type != PhiRowType::kBookmark ||
            !::IsWindow(owner)) {
          return;
        }
        // The sidebar's own bookmark editor (its Edit Bookmark prompt).
        std::wstring edited = base::UTF8ToWide(row->url);
        if (PhiPromptText(owner, PhiStr("common.bookmarkEditor.editTitle"),
                          PhiStr("sidebar.address"), &edited) &&
            !edited.empty()) {
          SetStoredRowUrl(guid, base::WideToUTF8(edited));
        }
      });
}

void PhiCoordinator::LoadStores(const std::wstring& user_data_dir) {
  consent_store_.Init(user_data_dir);
  // Each Load leaves its model usable: decoded, imported from the
  // pre-phase-3 files on a first run over an old profile, or defaults over
  // a quarantined file (the truth-owner rules are in phi_app_model.h). The
  // preferences apply the display language and resolve the palette as they
  // load; the Space palettes follow once both are in.
  preferences_.Load(user_data_dir);
  // Library Media keeps page screenshots under the profile's data folder.
  PhiScreenshotMedia::Get().SetRoot(user_data_dir + L"\\Media");
  site_preview_store_->SetSettings(preferences_.SitePreviewSettings());
  // The account's own data (docs/user-data-parity.md): its LocalStore
  // (Spaces, rules, pins, bookmarks) and defaults, and its restore file —
  // the account the session and the Guest choice resolve to.
  {
    const PhiAuth& auth = account_.auth();
    const std::string& sub = auth.user().sub;
    const std::string account = PhiDataAccountFor(
        auth.signed_in(), sub,
        auth.signed_in() ? preferences_.OnboardingPhase(sub) : 0,
        preferences_.GuestModeEnabled());
    // A Guest migration a crash interrupted resumes (or is retired) before
    // any account's data opens.
    if(core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy)PhiRecoverGuestMigration(
        user_data_dir, account,
        base::WideToUTF8(
            PhiStr("localData.bookmarks.importedFromGuestFolderTitle")));
    OpenDataAccount(account, /*reconcile_windows=*/false);
  }
  if (consent_store_.Load(&consent_) == PhiJsonFileStatus::kCorrupt) {
    // Fail closed (lane 5 §4.6): a file whose seal did not check out is
    // quarantined beside its replacement and the model holds NO grants, so
    // every agent connection and credential request prompts as on a first
    // run until the user grants again.
    LOG(ERROR) << "[PhiClient] consent store unreadable; standing grants "
                  "dropped until re-granted";
  }
  const model::PhiSettings& settings = preferences_.settings();
  LOG(INFO) << "[PhiClient] stores loaded: " << space_manager_->spaces().size()
            << " spaces, " << url_router_->rules().size() << " rules, layout "
            << PhiLayoutModeName(settings.layout_mode) << ", theme "
            << settings.theme_id << " / " << PhiAppearanceName(Appearance());
  // What the loaded settings drive outside the services.
  surface_coordinator_.SetReaderStyleFromModel(settings.reader);
  space_manager_->RebuildSpacePalettes();
  // The consent reaches the pipeline the moment it is known: Start() ran
  // before this file was read, and every event until now was dropped. The
  // same switch is Chromium's metrics + crash-upload consent (release
  // review R1), and Chromium's stored consent is the one source of truth
  // (PHI-2394, phi_metrics_consent.h): phi://settings/people changes it
  // without the client, and pushing this file's copy over it at launch
  // turned the user's "off" back on. So the client takes the stored value
  // here and follows it live; it pushes only its own changes (Settings,
  // onboarding). The watch is armed before the read: Chromium rewrites the
  // value from Local State on a posted task at every launch
  // (ApplyMetricsReportingPolicy), and a write after the read must reach
  // the client too.
  if (msg_hwnd_ && !metrics_consent_watch_) {
    metrics_consent_watch_ = std::make_unique<PhiMetricsConsentWatch>(
        msg_hwnd_, WM_PHI_METRICS_CONSENT);
    if (!metrics_consent_watch_->Arm()) {
      LOG(WARNING) << "[PhiClient] usage statistics consent not watched; "
                      "the client follows it at the next launch";
    }
  }
  const std::optional<bool> stored_consent = PhiReadStoredMetricsConsent();
  LOG(INFO) << "[PhiClient] usage statistics consent: stored "
            << (!stored_consent ? "unset" : *stored_consent ? "on" : "off")
            << ", client " << (settings.analytics_enabled ? "on" : "off");
  if (stored_consent) {
    AdoptStoredMetricsConsent(*stored_consent);
  } else {
    // Never stored (Chromium had not written it yet): the client's value,
    // pushed as before.
    framework_->SetMetricsReportingEnabled(settings.analytics_enabled);
  }
  PhiTelemetry::Get().SetEnabled(settings.analytics_enabled);
  // The launch's events, now that both the settings they describe and the
  // consent that gates them are in: the Mac SDK's install / update /
  // opened lifecycle, then the settings snapshot AppController takes.
  if (PhiVersionTransition transition = PhiNoteAppVersion(user_data_dir);
      transition.event) {
    CaptureAnalytics(kAnalyticsModuleApp, transition.event,
                     std::move(transition.properties));
  }
  CaptureAnalytics(kAnalyticsModuleApp, kEventAppOpened,
                   PhiAppOpenedProperties(settings));
  base::DictValue defaults_snapshot =
      PhiUserDefaultsSnapshotProperties(settings, PhiThisExeIsDefaultBrowser());
  sync_launch_metrics_.Load(user_data_dir);
  sync_launch_metrics_.AddSnapshotProperties(&defaults_snapshot);
  // block_ads_enabled and its two siblings, from the mirror the content
  // blocking facade keeps (the switches are Chromium prefs, unread yet).
  content_blocking_.AddSnapshotProperties(&defaults_snapshot);
  CaptureAnalytics(kAnalyticsModuleSettings, kEventUserDefaultsSnapshot,
                   std::move(defaults_snapshot));
  // The first-time-action record, beside the version file it pairs with.
  first_time_actions_.Load(user_data_dir, PhiNowUnixMs());
}

bool PhiCoordinator::RequestCoreSync(){
  auto view=core_ui_.store().snapshot();
  if(!core_binding_ || !view || !view->available || core_sync_status_!=data_core::host::SyncStatus::kReady)return false;
  data_core::host::Submission request;request.work=data_core::host::RequestSync{view->store,data_core::host::SyncDemand::kUser};
  // Admission queues a request; SyncReport alone describes its eventual result.
  return core_binding_->Post(std::move(request),[](bool,uint64_t){});
}

bool PhiCoordinator::StartPreparedCoreAccount(data_core::BrowserHost::Upgrade upgrade){
  const auto& auth=account_.auth();const auto account=upgrade.request.account_storage_id;
  // Joining the core worker is not sufficient for a new account: archive,
  // defaults and restore sidecars remain attached until a verified handoff.
  // The handoff must flush the old sidecars before admitting a new binding.
  if(!msg_hwnd_ || !framework_ || core_binding_ || core_local_loaded_ || !core_retirement_barrier_->idle() || local_store_.is_open() || sync_keys_ ||
      !auth.signed_in() || auth.user().sub!=account || upgrade.request.backend_identity!=PhiAuth::SyncBaseUrl())return false;
  auto fence=data_core::BrowserHost::RetainPreparedFence(upgrade.prepared);if(!fence)return false;
  if (upgrade.generation <= core_generation_) return false;
  core_generation_ = upgrade.generation;
  core_validation_ = upgrade.validation;
  core_unlock_started_ = false;
  data_account_=account;const auto generation=upgrade.generation;
  core_mailbox_=std::make_shared<data_core::UiMailbox>([hwnd=msg_hwnd_]{::PostMessageW(hwnd,WM_PHI_CORE_DISPATCH,0,0);});
  auto mailbox=core_mailbox_;std::weak_ptr<int> alive=core_owner_alive_;
  core_ui_.SetRetryScheduler([this,alive](unsigned delay,std::function<void()> task){
    if(alive.expired() || !msg_hwnd_)return false;
    if(!::SetTimer(msg_hwnd_,kCoreCommandRetryTimer,50,nullptr))return false;
    core_retry_tasks_.emplace_back(::GetTickCount64()+delay,std::move(task));return true;
  });
  auto dispatch=[mailbox](std::function<void()> task){mailbox->Post(std::move(task));};
  core_binding_=std::make_unique<data_core::SessionBinding>(core_ui_,dispatch,[this](std::function<void()> close){core_retirements_.emplace_back(std::move(close));},core_retirement_barrier_);
  auto binding_lifetime=core_binding_->lifetime();
  auto native=[this,alive,mailbox,account,fence,binding_lifetime](const data_core::host::Effect& effect){
    using E=data_core::host::Effect;
    if(effect.kind.index()!=E::kObserveProfiles && effect.kind.index()!=E::kCheckProfileNames &&
        effect.kind.index()!=E::kCompareProfileNames && effect.kind.index()!=E::kObserveProfile &&
        effect.kind.index()!=E::kCreateProfile && effect.kind.index()!=E::kRenameProfile)return false;
    return mailbox->Post([this,alive,account,fence,effect,binding_lifetime]{
      if(alive.expired() || binding_lifetime.expired() || !core_binding_)return;
      auto done=[this,alive,binding_lifetime](data_core::host::EffectCompletion answer){if(!alive.expired() && !binding_lifetime.expired() && core_binding_)core_binding_->Complete(std::move(answer));};
      using E=data_core::host::Effect;
      if(effect.kind.index()==E::kObserveProfiles || effect.kind.index()==E::kCheckProfileNames || effect.kind.index()==E::kCompareProfileNames){
        done(ReadCoreNativeEffect(account,effect));return;
      }
      auto view=core_ui_.store().snapshot();
      if(!view || !RunCoreNativeEffect(account,view->store,effect,fence,done))done(data_core::DeclinedEffect(effect));
    });
  };
  auto effects=std::make_shared<data_core::SignedInEffects>(PhiAccountDirPath(user_data_dir_,account)+L"\\sync\\device_key.dat",
      data_core::MakeAuthenticatedCoreHttp(*account_.auth_for_sync_keys(),account),data_core::SignedInEffects::Profiles{},std::move(native));
  auto factory=data_core::LinkedBrowserRuntimeFactory([effects](auto& runtime,const auto& effect){return effects->Handle(runtime,effect);},std::move(upgrade));
  if(!factory){core_binding_.reset();return false;}
  auto observed=[this,alive,dispatch,binding_lifetime,factory=std::move(*factory)](const std::string& account,uint64_t generation,data_core::UiSession::HostCallbacks callbacks)mutable{
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
    data_core::Trace("mount generation "+std::to_string(generation));
#endif
    auto events=std::move(callbacks.event);
    callbacks.event=[this,alive,dispatch,account,generation,binding_lifetime,events=std::move(events)](const data_core::host::Event& event){
      events(event);
      const auto* sync=std::get_if<data_core::host::Event::kSync>(&event.kind);
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
      if(const auto* done=std::get_if<data_core::host::Event::kSyncReport>(&event.kind)){
        if(!done->round_running && done->last_success_ms && !done->failed_rounds &&
           !done->setup_required && done->problem==data_core::host::SyncProblem::kNone)
          data_core::Trace(std::string("synced ")+(account=="synthetic|user"?"A":"B")+" generation "+std::to_string(generation));
        else if(done->failed_rounds)
          data_core::Trace("sync failure "+std::to_string(static_cast<unsigned>(done->problem)));
      }
#endif
      if(const auto* report=std::get_if<data_core::host::Event::kSyncReport>(&event.kind))dispatch([this,alive,account,binding_lifetime,report=*report]{if(!alive.expired() && !binding_lifetime.expired() && core_binding_ && data_account_==account)core_sync_report_=report;});
      if(sync)dispatch([this,alive,account,generation,binding_lifetime,status=sync->status]{
        if(alive.expired() || binding_lifetime.expired() || !core_binding_ || data_account_!=account)return;
        const bool newly_ready=status==data_core::host::SyncStatus::kReady && core_sync_status_!=status;
        core_sync_status_=status;if(!newly_ready)return;
        auto view=core_ui_.store().snapshot();
        if(!view || view->generation!=generation || !view->available)return;
        data_core::host::Submission request;request.work=data_core::host::RequestSync{view->store,data_core::host::SyncDemand::kUser};
        core_binding_->Post(std::move(request),[](bool,uint64_t){});
      });
    };
    return factory(account,generation,std::move(callbacks));
  };
  return core_binding_->Start(account,generation,std::move(observed));
}
void PhiCoordinator::RetireCoreAccount(){
  data_core::Trace("coordinator retires account");
  // Do not start new archival scans against the departing account. Stop does
  // not cancel the poll that settles already-issued closes/restores; those
  // retain their old store until the handoff guard can be acquired.
  if(tab_archive_)tab_archive_->RetireAccount();
  ::KillTimer(msg_hwnd_,kCoreCommandRetryTimer);core_retry_tasks_.clear();
  guest_committed_account_.clear();
  guest_rebind_.clear();
  core_sync_report_.reset();
  core_reconcile_generation_ = 0;
  core_sync_status_ = data_core::host::SyncStatus::kUnspecified;
  if (core_mailbox_) core_mailbox_->Close();
  auto old = std::move(core_binding_);
  if (old) old->Retire();
  else core_ui_.Retire();
}

void PhiCoordinator::TryCoreRemount() {
  if (core_remount_busy_) return;
  if (phase_ >= AppPhase::kClosing || core_remount_target_.empty() ||
      core_binding_ || !core_validation_.complete() || core_generation_ == UINT64_MAX) {
    ::KillTimer(msg_hwnd_, kCoreRemountTimer);
    return;
  }
  if (!core_retirement_barrier_->idle() || !core_native_pending_.empty() ||
      local_store_.is_open() || sync_keys_ || BrowserImportRunning() ||
      ArcMigrationRunning()) return;
  auto guard = tab_archive_->BeginAccountHandoff(true);
  if (!guard) return;
  core_remount_busy_ = true;
  FlushDirtyStores();
  if (dirty_stores_ || !account_defaults_.Flush()) {
    core_remount_busy_ = false;
    return;
  }
  ::KillTimer(msg_hwnd_, kCoreRemountTimer);
  auto target = core_remount_target_;
  auto upgrade = data_core::DiscoverSignedInUpgrade(user_data_dir_);
  if (!upgrade || upgrade->request.account_storage_id != target ||
      !account_.auth().signed_in() || account_.auth().user().sub != target) {
    core_remount_busy_ = false;
    return;
  }
  upgrade->active_only = true;
  upgrade->validation = core_validation_;
  upgrade->generation = core_generation_ + 1;
  upgrade->quiesce = [barrier = core_retirement_barrier_] { return barrier->idle(); };
  // Hash the sealed backup and check kernel authority off the UI thread.
  // Only an untouched sibling from the original device backup can be
  // activated here. Fresh accounts and changed legacy trees stay held.
  if (target!=data_account_ && target!=kGuestAccountId)
    upgrade->first_mount_directory=base::UTF8ToWide(PhiAccountDirName(target));
  core_mailbox_ = std::make_shared<data_core::UiMailbox>(
      [hwnd=msg_hwnd_] { ::PostMessageW(hwnd, WM_PHI_CORE_DISPATCH, 0, 0); });
  std::weak_ptr<int> alive = core_owner_alive_;
  core_retirements_.emplace_back([this, alive, target, mailbox=core_mailbox_,
      guard=std::move(guard), upgrade=std::move(*upgrade)]() mutable {
    upgrade.prepared = data_core::PrepareLinkedBrowserUpgrade(upgrade);
    mailbox->Post([this, alive, target, guard=std::move(guard),
                   upgrade=std::move(upgrade)]() mutable {
      if (alive.expired()) return;
      core_remount_busy_ = false;
      if (phase_ >= AppPhase::kClosing || target != core_remount_target_ ||
          !upgrade.prepared || !core_retirement_barrier_->idle() ||
          !account_.auth().signed_in() || account_.auth().user().sub != target ||
          !data_core::RollbackHoldAbsent(user_data_dir_)) return;
      FlushDirtyStores();
      if (dirty_stores_ || !account_defaults_.Flush() ||
          target != core_remount_target_) return;
      core_local_loaded_ = false;
      PhiMigrationWindow::CloseForAccountChange();
      if (target != core_remount_target_ || phase_ >= AppPhase::kClosing) return;
      if (!StartPreparedCoreAccount(std::move(upgrade))) {
        RetireCoreAccount();
        return;
      }
      core_reconcile_generation_ = core_generation_;
      core_remount_target_.clear();
      OpenDataAccount(target, false);
      if (!core_binding_ || !tab_archive_->ResumeAccount(guard)) {
        RetireCoreAccount();
        return;
      }
      registry_.InvalidateAll();
    });
  });
}

void PhiCoordinator::OpenDataAccount(const std::string& account_id,
                                     bool reconcile_windows) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    if (core_ui_.store().account() != account_id) {
      core_remount_target_ = account_id;
      if (core_binding_) RetireCoreAccount();
      if (core_owner_alive_ && phase_ < AppPhase::kClosing)
        ::SetTimer(msg_hwnd_, kCoreRemountTimer, 250, nullptr);
      return;
    }
    if(!core_local_loaded_){
      core_local_loaded_=true;
      const auto dir=PhiAccountDirPath(user_data_dir_,account_id);
      tab_archive_->OpenAccount(dir+L"\\localDB");account_defaults_.Load(dir);
      preferences_.BindAccount(&account_defaults_);space_manager_->Load();session_restore_->Load(dir);
    }
    // Core account changes require the mounted runtime's retirement/join and
    // a new validated binding. Never reopen LocalStore as a fallback here.
    return;
  }
  if (account_id == data_account_ && local_store_.is_open()) {
    return;
  }
  // Reserve before flushing or closing UI. Either may pump callbacks.
  auto archive_guard = tab_archive_->BeginAccountHandoff();
  if (!archive_guard) {
    LOG(ERROR) << "[PhiClient] account switch held: archive work is unresolved";
    return;
  }
  // A pending Spaces/restore write belongs to the account being left.
  FlushDirtyStores();
  if ((dirty_stores_ & StoreBit(StoreDomain::kRestore)) ||
      !account_defaults_.Flush()) {
    LOG(ERROR) << "[PhiClient] account switch held: account data was not saved";
    return;
  }
  // So does an open Arc migration preview.
  PhiMigrationWindow::CloseForAccountChange();
  data_account_ = account_id;
  const std::wstring dir = PhiEnsureAccountDir(user_data_dir_, account_id);
  local_store_.Close();
  if (!dir.empty()) {
    const store::LocalStore::OpenResult opened =
        local_store_.Open(base::WideToUTF8(dir + L"\\localDB"));
    if (opened == store::LocalStore::OpenResult::kRequiresNewerApp) {
      // The Mac's requiresNewerApp: a newer Phi wrote this store. Nothing
      // is read or written; the built-in default Space stands in.
      LOG(ERROR) << "[PhiClient] the local store needs a newer Phi";
    } else if (opened != store::LocalStore::OpenResult::kOk) {
      LOG(ERROR) << "[PhiClient] the local store could not be opened ("
                 << local_store_.last_error() << ")";
    }
  }
  // Archived Tabs are the account's, beside its LocalStore (never synced).
  tab_archive_->OpenAccount(dir.empty() ? std::wstring() : dir + L"\\localDB");
  account_defaults_.Load(dir);
  // The account-scoped preferences (sidebar width, shortcuts) follow.
  preferences_.BindAccount(&account_defaults_);
  space_manager_->Load();
  session_restore_->Load(dir.empty() ? user_data_dir_ : dir);
  RememberStartupProfile();  // After the load: it reads the last Space.
  LOG(INFO) << "[PhiClient] data account "
            << (account_id == kGuestAccountId ? "guest" : "signed-in")
            << ": " << space_manager_->spaces().size() << " spaces, "
            << local_store_.tabs().size() << " rows";
  if (!reconcile_windows) {
    return;
  }
  MirrorProfileNames();
  MirrorPinScope();
  space_manager_->RetreatFromMissingSpaces();
  PushSpaceMenu();
  SchedulePushRoutingTable();
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
}

void PhiCoordinator::SyncDataAccountToAccess() {
  const PhiAuth& auth = account_.auth();
  const std::string& sub = auth.user().sub;
  const bool session = auth.signed_in();
  OpenDataAccount(
      PhiDataAccountFor(session, sub,
                        session ? preferences_.OnboardingPhase(sub) : 0,
                        access_ == Access::kGuest),
      /*reconcile_windows=*/true);
}

void PhiCoordinator::MirrorPinScope() {
  preferences_.SetPinScopeMirror(tab_store_.pin_scope());
}

std::string PhiCoordinator::LanguagePreference() const {
  return preferences_.LanguagePreference();
}

void PhiCoordinator::PushDisplayLanguageToChromium() {
  if (!framework_) {
    return;
  }
  // The preference, not the active locale: an empty tag is the instruction to
  // follow the operating system, and Chromium resolves that for itself — it
  // ships far more languages than the client's catalog does.
  const char* applied =
      framework_->SetDisplayLanguage(PhiLanguagePreference().c_str());
  LOG(INFO) << "[PhiClient] chromium display language -> "
            << (applied && *applied ? applied : "(unresolved)");
}

void PhiCoordinator::SetLanguagePreference(const std::string& tag) {
  preferences_.SetLanguage(tag);
}

int PhiCoordinator::Saturation() const {
  return preferences_.Saturation();
}

void PhiCoordinator::SetSaturation(int value) {
  preferences_.SetSaturation(value);
}

PhiNewTabBehavior PhiCoordinator::NewTabBehavior() const {
  // PhiNewTabBehavior IS model::NewTabBehavior now (phi_settings_window.h):
  // the UI side stopped keeping a twin to cast between.
  return preferences_.new_tab_behavior();
}

bool PhiCoordinator::NewTabOpensOmnibox() const {
  return preferences_.NewTabOpensOmnibox();
}

void PhiCoordinator::SetNewTabBehavior(PhiNewTabBehavior behavior) {
  preferences_.SetNewTabBehavior(behavior);
}

void PhiCoordinator::RebindShortcut(const std::string& name,
                                    UINT vk,
                                    bool ctrl,
                                    bool shift,
                                    bool alt) {
  preferences_.RebindShortcut(name, vk, ctrl, shift, alt);
}

void PhiCoordinator::RestoreAllShortcuts() {
  preferences_.RestoreAllShortcuts();
}

void PhiCoordinator::RestoreShortcut(const std::string& name) {
  preferences_.RestoreShortcut(name);
}

std::optional<std::wstring> PhiCoordinator::RebindableChordLabel(
    UINT command) const {
  return preferences_.RebindableChordLabel(command);
}

UINT PhiCoordinator::MatchRebindableChord(UINT vk,
                                          bool ctrl,
                                          bool shift,
                                          bool alt) const {
  return preferences_.MatchRebindableChord(vk, ctrl, shift, alt);
}

void PhiCoordinator::FocusWindowForBrowser(int64_t browser_window_id) {
  const BrowserId browser{browser_window_id};
  PhiShellWindow* controller = registry_.ControllerForBrowser(browser);
  if (!controller) {
    return;
  }
  if (controller->active_browser_id() != browser) {
    // The browser backs a HIDDEN Space of that slot — surface it first.
    for (const std::string& space : controller->space_order()) {
      if (controller->BrowserIdForSpace(space) == browser) {
        controller->ShowSpace(space);
        break;
      }
    }
  }
  if (controller->shell_hwnd()) {
    ::SetForegroundWindow(controller->shell_hwnd());
  }
  controller->ScheduleRefresh();
}

void PhiCoordinator::RequestTabToSpace(SlotId slot,
                                       TabId tab,
                                       const std::string& space_id,
                                       bool move) {
  PhiShellWindow* source = registry_.Get(slot);
  if (!source || !framework_) {
    return;
  }
  if (source->active_space() == space_id) {
    return;
  }
  // An off-the-record tab never lands in a regular Space: the cold path
  // below re-opens its URL in the regular profile (history, cookies, sync)
  // and closes the original. Incognito → Incognito Space stays allowed.
  if (source->ShowsIncognito() && !model::IsIncognitoSpaceId(space_id)) {
    return;
  }
  TransferTabToSpace(source, ResolveBrowser(slot), tab, space_id, move);
}

void PhiCoordinator::RequestTabsToSpace(SlotId slot,
                                        const std::vector<TabId>& tabs,
                                        const std::string& space_id,
                                        bool move) {
  PhiShellWindow* source = registry_.Get(slot);
  if (!source || !framework_ || tabs.empty() ||
      source->active_space() == space_id) {
    return;
  }
  if (source->ShowsIncognito() && !model::IsIncognitoSpaceId(space_id)) {
    return;
  }
  const BrowserId source_browser = ResolveBrowser(slot);
  // Each tab lands where a new tab would (MoveToNewTabPosition). At the
  // top, every arrival goes above the last one, so the batch is sent last
  // first to keep the list's order (the Mac's base index + offset).
  const bool at_top = preferences_.NewTabsAtTop() &&
                      preferences_.LayoutMode() != PhiLayoutMode::kComfortable;
  std::vector<TabId> order = tabs;
  if (at_top) {
    std::reverse(order.begin(), order.end());
  }
  for (const TabId tab : order) {
    TransferTabToSpace(source, source_browser, tab, space_id, move);
  }
}

void PhiCoordinator::TransferTabToSpace(PhiShellWindow* source,
                                        BrowserId source_browser,
                                        TabId tab,
                                        const std::string& space_id,
                                        bool move) {
  // The page address a re-open uses; its first page may not have committed.
  const auto address_of = [](const phi_framework::TabSnapshot& live) {
    return live.url.empty() ? live.visible_url : live.url;
  };
  std::string url;
  if (const phi_framework::TabSnapshot* live =
          window_model_.FindTab(source_browser, tab)) {
    url = address_of(*live);
  }
  // A clone follows the same window-local routing as an opened URL. A move
  // can transfer the existing tab to an open browser in another slot.
  BrowserId target_browser;
  if (move) {
    for (PhiShellWindow* controller : registry_.UserControllers()) {
      target_browser = controller->BrowserIdForSpace(space_id);
      if (target_browser.valid()) {
        break;
      }
    }
  } else {
    target_browser = source->BrowserIdForSpace(space_id);
  }
  if (move && target_browser.valid()) {
    if (framework_->MoveTabToWindowById(source_browser, tab, target_browser)) {
      // The moved tab lands where "Open new tabs" puts a new tab in the
      // target Space (PHI-2305, the Mac's newTabPositionSlot).
      if (PhiShellWindow* target =
              registry_.ControllerForBrowser(target_browser)) {
        target->MoveToNewTabPosition(target_browser, tab);
      }
      FocusWindowForBrowser(target_browser.value);
      source->ScheduleRefresh();
      return;
    }
    // Refused: a page cannot leave its profile, nor can a window lose its
    // last tab this way. Re-opened there by URL and closed here instead.
  }
  // The pages a re-open carries: the tab, or every pane of its split (a
  // split moves whole, as on the Mac; one pane left behind would be orphaned).
  struct Page {
    TabId tab;
    std::string url;
    std::string title;
  };
  std::vector<Page> pages;
  std::optional<phi_framework::SplitSnapshot> split;  // A copy: refreshes follow.
  if (move) {
    // A move closes the original, so read the strip as it is now: a tab that
    // went with its split, or is closing already, must not be re-opened.
    window_model_.Refresh(framework_, source_browser);
    const phi_framework::TabSnapshot* live =
        window_model_.FindTab(source_browser, tab);
    if (!live) {
      return;
    }
    // A pin- or bookmark-bound tab keeps its sidebar row: it never leaves
    // by URL (the Mac does not move a pinned tab at all).
    if (const auto* live_split = window_model_.SplitOfTab(source_browser, tab)) {
      split = *live_split;
    }
    std::vector<TabId> panes = {tab};
    if (split) {
      panes = PhiSplitPanes(*split);
    }
    for (const TabId pane : panes) {
      const phi_framework::TabSnapshot* snapshot =
          window_model_.FindTab(source_browser, pane);
      if (!snapshot || !snapshot->tag.empty() ||
          address_of(*snapshot).empty()) {
        return;  // Nothing opened, nothing closed: no state lost.
      }
      pages.push_back({pane, address_of(*snapshot), snapshot->title});
    }
  } else {
    if (url.empty()) {
      return;
    }
    pages.push_back({tab, url, std::string()});
  }
  if (target_browser.valid()) {
    // A target the framework no longer knows (it closed meanwhile) cannot
    // take a page: keep the source tab rather than close it for nothing.
    if (move && !window_model_.Refresh(framework_, target_browser)) {
      return;
    }
    bool as_split = false;
    if (split && pages.size() >= 2) {
      base::ListValue order;
      base::ListValue keys;
      for (const Page& page : pages) {
        const std::string key = base::NumberToString(page.tab.value);
        base::DictValue entry;
        entry.Set("key", key);
        entry.Set("url", page.url);
        entry.Set("title", page.title);
        order.Append(std::move(entry));
        keys.Append(key);
      }
      base::ListValue fractions;
      for (const double share : PhiSplitFractions(*split)) {
        fractions.Append(share);
      }
      base::DictValue split_entry;
      split_entry.Set("keys", std::move(keys));
      split_entry.Set("fractions", std::move(fractions));
      split_entry.Set("layout",
                      split->layout == phi_framework::SplitLayout::kHorizontal
                          ? "horizontal"
                          : "vertical");
      base::ListValue splits;
      splits.Append(std::move(split_entry));
      const auto json = [](const base::ListValue& list) {
        std::string out;
        base::JSONWriter::Write(list, &out);
        return out;
      };
      const char* result = framework_->RestoreTabs(
          target_browser.value, json(order).c_str(), "[]", json(splits).c_str());
      std::optional<base::DictValue> made = base::JSONReader::ReadDict(
          result ? result : "", base::JSON_PARSE_RFC);
      as_split = made && !made->empty();
    }
    if (!as_split) {
      for (const Page& page : pages) {
        framework_->OpenTabBypassingSpaceRouting(target_browser.value,
                                                 page.url.c_str());
      }
    }
    // Re-opened by URL, it is the target's active tab (PHI-2305).
    if (PhiShellWindow* target =
            registry_.ControllerForBrowser(target_browser)) {
      target->PlaceKioskArrival(target_browser);
    }
    FocusWindowForBrowser(target_browser.value);
  } else {
    // The routed-URL path opens a cold Space in the source slot for a user
    // window, even when the Space is already open in another slot.
    for (const Page& page : pages) {
      url_router_->RouteUrlToSpace(space_id, page.url, source_browser);
    }
  }
  if (move) {
    const auto undo = window_undo_.find(source->slot().value);
    for (const Page& page : pages) {
      if (target_browser.valid() && undo != window_undo_.end() &&
          undo->second.depth > 0) {
        undo->second.closing.insert(page.tab.value);
      }
      framework_->CloseTabById(source_browser.value, page.tab.value);
    }
  }
  source->ScheduleRefresh();
}

bool PhiCoordinator::RestoreLastSession() const {
  return preferences_.RestoreLastSession();
}

void PhiCoordinator::SetRestoreLastSession(bool enabled) {
  preferences_.SetRestoreLastSession(enabled);
  RememberStartupProfile();  // Which Space's profile leads follows it.
}

void PhiCoordinator::PushRestorePreference() {
  // The ON-CHANGE push: every LOADED profile takes the new app-wide choice.
  // A profile loading later gets it from OnProfileLoaded, never from the
  // path that happened to load it.
  if (!framework_) {
    return;
  }
  std::optional<base::Value> list = base::JSONReader::Read(
      framework_->ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!list || !list->is_list()) {
    return;
  }
  for (const base::Value& v : list->GetList()) {
    if (!v.is_dict()) {
      continue;
    }
    const std::string* id = v.GetDict().FindString("id");
    if (id && v.GetDict().FindBool("loaded").value_or(false)) {
      framework_->SetRestoreOnStartup(id->c_str(),
                                      preferences_.RestoreLastSession());
    }
  }
}

void PhiCoordinator::AdoptStoredMetricsConsent(bool enabled) {
  if (enabled != preferences_.AnalyticsEnabled()) {
    LOG(INFO) << "[PhiClient] usage statistics consent follows the stored "
                 "value: "
              << (enabled ? "on" : "off");
  }
  adopting_stored_metrics_consent_ = true;
  preferences_.SetAnalyticsEnabled(enabled);  // No-op when it already agrees.
  adopting_stored_metrics_consent_ = false;
}

bool PhiCoordinator::AnalyticsEnabled() const {
  return preferences_.AnalyticsEnabled();
}

void PhiCoordinator::SetAnalyticsEnabled(bool enabled) {
  preferences_.SetAnalyticsEnabled(enabled);
}

bool PhiCoordinator::AlwaysShowFullUrl() const {
  return preferences_.AlwaysShowFullUrl();
}

void PhiCoordinator::SetAlwaysShowFullUrl(bool enabled) {
  preferences_.SetAlwaysShowFullUrl(enabled);
}

bool PhiCoordinator::SuppressCloseIncognitoSpaceWarning() const {
  return preferences_.SuppressCloseIncognitoSpaceWarning();
}

void PhiCoordinator::SetSuppressCloseIncognitoSpaceWarning(bool suppress) {
  preferences_.SetSuppressCloseIncognitoSpaceWarning(suppress);
}

bool PhiCoordinator::ShowTabPreviews() const {
  return preferences_.ShowTabPreviews();
}

void PhiCoordinator::SetShowTabPreviews(bool enabled) {
  preferences_.SetShowTabPreviews(enabled);
}

bool PhiCoordinator::ShowOpenTabIndicators() const {
  return preferences_.ShowOpenTabIndicators();
}

void PhiCoordinator::SetShowOpenTabIndicators(bool enabled) {
  preferences_.SetShowOpenTabIndicators(enabled);
}

bool PhiCoordinator::DoubleClickToCloseTabs() const {
  return preferences_.DoubleClickToCloseTabs();
}

bool PhiCoordinator::TabSwitcherIncludesAllSpaces() const {
  return preferences_.TabSwitcherIncludesAllSpaces();
}

void PhiCoordinator::SetTabSwitcherIncludesAllSpaces(bool enabled) {
  preferences_.SetTabSwitcherIncludesAllSpaces(enabled);
}

void PhiCoordinator::SetDoubleClickToCloseTabs(bool enabled) {
  preferences_.SetDoubleClickToCloseTabs(enabled);
}

bool PhiCoordinator::KeepPinnedTabsLoaded() const {
  return preferences_.KeepPinnedTabsLoaded();
}

void PhiCoordinator::SetSitePreviewSettings(
    const PhiSitePreviewSettings& settings) {
  preferences_.SetSitePreviewSettings(settings);
}

void PhiCoordinator::SetKeepPinnedTabsLoaded(bool enabled) {
  preferences_.SetKeepPinnedTabsLoaded(enabled);
}

bool PhiCoordinator::BottomBarShows(PhiBottomButton button) const {
  return preferences_.BottomBarShows(button);
}

void PhiCoordinator::SetBottomBarShows(PhiBottomButton button, bool shown) {
  preferences_.SetBottomBarShows(button, shown);
}

std::string PhiCoordinator::BottomBarOrder() const {
  return preferences_.BottomBarOrder();
}

void PhiCoordinator::SetBottomBarOrder(const std::string& order) {
  preferences_.SetBottomBarOrder(order);
}

bool PhiCoordinator::DirectionalTabClosing() const {
  return preferences_.DirectionalTabClosing();
}

bool PhiCoordinator::BookmarkRootCollapsed(const std::string& space_id) const {
  return preferences_.BookmarkRootCollapsed(space_id);
}

void PhiCoordinator::SetBookmarkRootCollapsed(const std::string& space_id,
                                              bool collapsed) {
  preferences_.SetBookmarkRootCollapsed(space_id, collapsed);
}

void PhiCoordinator::SetDirectionalTabClosing(bool enabled) {
  preferences_.SetDirectionalTabClosing(enabled);
}

bool PhiCoordinator::GroupTabsOpenedFromLinks() const {
  return preferences_.GroupTabsOpenedFromLinks();
}

void PhiCoordinator::SetGroupTabsOpenedFromLinks(bool enabled) {
  preferences_.SetGroupTabsOpenedFromLinks(enabled);
}

bool PhiCoordinator::NewTabsAtTop() const {
  return preferences_.NewTabsAtTop();
}

void PhiCoordinator::SetNewTabsAtTop(bool enabled) {
  preferences_.SetNewTabsAtTop(enabled);
}

bool PhiCoordinator::DimUnloadedTabIcons() const {
  return preferences_.DimUnloadedTabIcons();
}

void PhiCoordinator::SetDimUnloadedTabIcons(bool enabled) {
  preferences_.SetDimUnloadedTabIcons(enabled);
}

int PhiCoordinator::SidebarTransparency() const {
  return preferences_.SidebarTransparency();
}

void PhiCoordinator::SetInterfaceTextSize(int size) {
  preferences_.SetInterfaceTextSize(size);
}

void PhiCoordinator::SetSidebarTransparency(int percent) {
  preferences_.SetSidebarTransparency(percent);
}

bool PhiCoordinator::TranslucentFrame() const {
  return preferences_.TranslucentFrame();
}

void PhiCoordinator::SetTranslucentFrame(bool enabled) {
  preferences_.SetTranslucentFrame(enabled);
}

bool PhiCoordinator::PageMargin() const {
  return preferences_.PageMargin();
}

void PhiCoordinator::SetPageMargin(bool enabled) {
  preferences_.SetPageMargin(enabled);
}

bool PhiCoordinator::AdaptiveTint() const {
  return framework_ && framework_->AdaptiveDarkModeEnabled();
}

void PhiCoordinator::SetAdaptiveTint(bool enabled) {
  if (framework_) {
    framework_->SetAdaptiveDarkModeEnabled(enabled);
  }
}

bool PhiCoordinator::SpaceSwitcherAtBottom() const {
  return preferences_.SpaceSwitcherAtBottom();
}

void PhiCoordinator::SetSpaceSwitcherAtBottom(bool bottom) {
  preferences_.SetSpaceSwitcherAtBottom(bottom);
}

bool PhiCoordinator::MicaMaterial() const {
  return preferences_.MicaMaterial();
}

void PhiCoordinator::SetAnimationEffects(PhiAnimationMode mode) {
  preferences_.SetAnimationEffects(mode);
}

void PhiCoordinator::SetMicaMaterial(bool mica) {
  preferences_.SetMicaMaterial(mica);
}

bool PhiCoordinator::PeekViewEnabled() const {
  return preferences_.PeekViewEnabled();
}

void PhiCoordinator::SetPeekViewEnabled(bool enabled) {
  preferences_.SetPeekViewEnabled(enabled);
}

bool PhiCoordinator::AutoPeekViewEnabled() const {
  return preferences_.AutoPeekViewEnabled();
}

void PhiCoordinator::SetAutoPeekViewEnabled(bool enabled) {
  preferences_.SetAutoPeekViewEnabled(enabled);
}

void PhiCoordinator::SetAutoPeekSameSiteLinks(bool enabled) {
  preferences_.SetAutoPeekSameSiteLinks(enabled);
}

void PhiCoordinator::SetPeekPanelSize(const std::string& size) {
  preferences_.SetPeekPanelSize(size);
}

void PhiCoordinator::PushPeekPreferences() {
  if (framework_) {
    framework_->SetPeekPreferences(preferences_.PeekViewEnabled(),
                                   preferences_.AutoPeekViewEnabled());
    framework_->SetAutoPeekSameSiteLinks(preferences_.AutoPeekSameSiteLinks());
  }
}

bool PhiCoordinator::OpenKioskOnCtrlAltClick() const {
  return preferences_.OpenKioskOnCtrlAltClick();
}

void PhiCoordinator::SetOpenKioskOnCtrlAltClick(bool enabled) {
  preferences_.SetOpenKioskOnCtrlAltClick(enabled);
}

void PhiCoordinator::SetOpenExternalLinksInKiosk(bool enabled) {
  preferences_.SetOpenExternalLinksInKiosk(enabled);
}

void PhiCoordinator::PushKioskPreferences() {
  if (framework_) {
    framework_->SetKioskPreferences(preferences_.OpenKioskOnCtrlAltClick());
  }
}

void PhiCoordinator::PushAppearance() {
  if (framework_) {
    // PhiAppearance's order is the framework's: 0 system, 1 light, 2 dark.
    framework_->SetAppearance(static_cast<int>(preferences_.Appearance()));
  }
}

void PhiCoordinator::PushMiniPlayerPreference() {
  if (framework_) {
    framework_->SetMediaControlsEnabled(preferences_.MiniPlayerEnabled());
  }
  for (PhiShellWindow* controller : registry_.Controllers()) {
    controller->ApplyMiniPlayerPreference(preferences_.MiniPlayerEnabled(),
                                          preferences_.MiniPlayerMode());
  }
}

void PhiCoordinator::OnMediaSessionsChanged() {
  for (PhiShellWindow* controller : registry_.Controllers()) {
    controller->OnMediaSessionsChanged();
  }
}

void PhiCoordinator::PushNewTabPreferences() {
  if (framework_) {
    framework_->SetNewTabOpensOmnibox(preferences_.NewTabOpensOmnibox());
  }
}

PhiPinScope PhiCoordinator::PinScope() const {
  return tab_store_.pin_scope();
}

void PhiCoordinator::SetPinScope(PhiPinScope scope) {
  if (PinScopeLocked()) {
    // Settings shows the row locked; this is the backstop.
    LOG(WARNING) << "[ArcMigration] pin scope change refused while migrating";
    return;
  }
  // The Mac passes the window the change came from: its collection's order
  // wins where collections merge.
  std::string profile_id, space_id;
  if (PhiShellWindow* window = registry_.FirstUserController()) {
    OwnerForSlot(window->slot(), &profile_id, &space_id);
  }
  if (!tab_store_.SetPinScope(scope, profile_id, space_id)) {
    return;
  }
  MirrorPinScope();  // Its kPinScope notification refreshes Settings.
  registry_.InvalidateAll();
}

void PhiCoordinator::SetSpaceIcon(const std::string& space_id,
                                  const std::string& icon) {
  space_manager_->SetSpaceIcon(space_id, icon);
}

int PhiCoordinator::SpaceSaturation(const std::string& space_id) const {
  return space_manager_->SpaceSaturation(space_id);
}

void PhiCoordinator::SetSpaceSaturation(const std::string& space_id,
                                        int value) {
  space_manager_->SetSpaceSaturation(space_id, value);
}

std::optional<PhiThemePalette> PhiCoordinator::SpacePalette(
    const std::string& space_id) const {
  return space_manager_->SpacePalette(space_id);
}

std::vector<PhiThemePalette> PhiCoordinator::SavedThemePalettes() const {
  return space_manager_->SavedThemePalettes();
}

void PhiCoordinator::SetSavedThemePalettes(
    const std::vector<PhiThemePalette>& palettes) {
  space_manager_->SetSavedThemePalettes(palettes);
}

void PhiCoordinator::SetSpacePalette(const std::string& space_id,
                                     const PhiThemePalette& palette) {
  space_manager_->SetSpacePalette(space_id, palette);
}

void PhiCoordinator::PreviewSpacePalette(const std::string& space_id,
                                         const PhiThemePalette& palette) {
  space_manager_->PreviewSpacePalette(space_id, palette);
}

bool PhiCoordinator::RenameSpace(const std::string& space_id,
                                 const std::string& name) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
    return core_ui_.RenameSpace(std::move(operation),space_id,name,[](auto){});
  }
  return space_manager_->RenameSpace(space_id, name);
}

void PhiCoordinator::RenameSpaceWithReply(const std::string& space_id,
                                         const std::string& name,int reply_id){
  if(core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy){
    CompleteProfileReply(reply_id,RenameSpace(space_id,name)?"{\"ok\":true}":"{\"ok\":false}");
    return;
  }
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  if(!core_ui_.RenameSpace(std::move(operation),space_id,name,[this,reply_id](auto result){
      const bool ok=result.status==data_core::CommandWork::Status::kCompleted && result.outcome &&
          (result.outcome->kind.index()==data_core::host::Outcome::kChanged ||
           result.outcome->kind.index()==data_core::host::Outcome::kUnchanged);
      CompleteProfileReply(reply_id,ok?std::string("{\"ok\":true}"):std::string("{\"ok\":false,\"error\":\"")+data_core::CommandWork::Failure(result)+"\"}");
    }))CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
}

bool PhiCoordinator::ApplyCoreSpacePlan(data_core::UiSession::SpacePlan plan,int reply_id,int64_t slot,bool activate){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto done=[this,reply_id,slot,activate](data_core::UiSession::SpaceResult result){
    if(result.ok && activate)RequestSwitchSpace(slot,result.space);
    if(result.error!="core_account_retired"){RebuildSpacePalettes();NoteSpaceListChanged();}
    if(!result.ok && !reply_id)if(auto* shell=ControllerForSlot(SlotId{slot}))shell->EndCreateSpacePreview();
    if(reply_id){
      base::DictValue response;response.Set("ok",result.ok);response.Set("id",result.space);response.Set("spaceId",result.space);
      // Preserve the management verb's response shape, using the persisted
      // publication rather than echoing an optimistic request value.
      if(auto view=core_ui_.Spaces())for(const auto& row:view->spaces)if(row.id==result.space){
        response.Set("name",row.name);response.Set("profileId",row.profile);
        response.Set("themeId",row.theme.empty()?ThemeId():row.theme);
        response.Set("iconName",row.icon_name);break;
      }
      response.Set("completedSteps",static_cast<int>(result.completed));response.Set("totalSteps",static_cast<int>(result.total));
      response.Set("partial",!result.ok && result.completed>0);
      if(!result.ok)response.Set("error",result.error);
      std::string json;base::JSONWriter::Write(response,&json);CompleteProfileReply(reply_id,std::move(json));
    }else if(!result.ok){
      if(auto* shell=ControllerForSlot(SlotId{slot}))PhiShowToast(shell->shell_hwnd(),shell->CurrentPalette(),
          result.space.empty()?L"Could not create Space. Try again.":L"Space saved, but some changes could not be completed.");
    }
  };
  if(core_ui_.ApplySpacePlan(std::move(operation),std::move(plan),done))return true;
  data_core::UiSession::SpaceResult result;result.error="core_unavailable";done(std::move(result));return false;
}

void PhiCoordinator::EditCoreSpaceWithReply(data_core::host::Command command,int reply_id){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  auto done=[this,reply_id](data_core::CommandWork::Result result){
    const bool ok=result.status==data_core::CommandWork::Status::kCompleted && result.outcome &&
        (result.outcome->kind.index()==data_core::host::Outcome::kChanged ||
         result.outcome->kind.index()==data_core::host::Outcome::kUnchanged);
    CompleteProfileReply(reply_id,ok?std::string("{\"ok\":true}"):std::string("{\"ok\":false,\"error\":\"")+data_core::CommandWork::Failure(result)+"\"}");
  };
  bool admitted=false;
  if(auto* edit=std::get_if<data_core::host::EditSpace>(&command.kind))
    admitted=core_ui_.EditSpace(operation,std::move(*edit),done);
  else if(auto* theme=std::get_if<data_core::host::SetSpaceTheme>(&command.kind))
    admitted=core_ui_.SetSpaceTheme(operation,std::move(*theme),done);
  else if(auto* order=std::get_if<data_core::host::ReorderSpaces>(&command.kind)){
    // A complete permutation, constructed from the current immutable view.
    auto view=core_ui_.Spaces();std::set<std::string> ids(order->spaces.begin(),order->spaces.end());
    bool valid=view && ids.size()==order->spaces.size() && ids.size()==view->spaces.size();
    if(view)for(const auto& row:view->spaces)valid=valid && ids.contains(row.id);
    if(valid && core_ui_.commands())admitted=core_ui_.commands()->Submit(operation,std::move(command),done);
  }
  if(!admitted)CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
}

bool PhiCoordinator::DeleteSpace(const std::string& space_id) {
  // The hosts' spelling — the menu bar's and Settings' confirmed deletes.
  // The agent's spaces.delete reaches the manager directly and is not the
  // Mac's space_deleted (which its two confirm dialogs capture).
  if (model::IsIncognitoSpaceId(space_id)) {
    // Deleting an Incognito Space is closing it (the Mac's deleteSpace
    // redirect); nothing persisted goes, so no space_deleted.
    const bool live = space_manager_->Find(space_id) != nullptr;
    RequestCloseIncognitoSpace(space_id);
    return live;
  }
  // Undo brings it back as a new Space (PHI-2360): read it while it exists.
  std::optional<PhiUndoEntry> undo = CaptureSpaceDeletion(space_id);
  if (!space_manager_->DeleteSpace(space_id)) {
    return false;
  }
  if (undo) {
    RecordSpaceDeletion(std::move(*undo));
  }
  CaptureAnalytics(kAnalyticsModuleSpaces, kEventSpaceDeleted,
                   base::DictValue());
  return true;
}

std::string PhiCoordinator::DefaultSpaceId() const {
  return space_manager_->DefaultSpaceId();
}

bool PhiCoordinator::CanDeleteSpace(const std::string& space_id) const {
  return space_manager_->CanDeleteSpace(space_id);
}

bool PhiCoordinator::SetSpaceProfile(const std::string& space_id,
                                     const std::string& profile_id) {
  if (!space_manager_->SetSpaceProfile(space_id, profile_id)) {
    return false;
  }
  // The Mac's space_profile_changed: a validated change began. The
  // profile COUNT, never which.
  CaptureAnalytics(
      kAnalyticsModuleSpaces, kEventSpaceProfileChanged,
      PhiProfileCountProperties(
          static_cast<int>(profile_service_->Profiles().size())));
  return true;
}

// PhiSpaceManager::Host -------------------------------------------------------

void PhiCoordinator::SurfaceSpaceInSlot(
    SlotId slot,
    const std::string& space_id,
    const std::vector<std::string>* reopen_urls) {
  bool pending = false, cold = false;
  SwitchSlotToSpace(slot, space_id, &pending, &cold, reopen_urls);
}

void PhiCoordinator::ForgetSpaceData(const std::string& space_id) {
  // The Space's bookmarks and space-scoped pins (the Mac's delete-
  // confirmation promise), its URL rules (which would otherwise route into
  // a Space that no longer exists), and its ghost record — when the Space
  // existed only as a PARKED window from the last session, that window is
  // dropped on the session side too, or the next unfiltered restore would
  // replay it as a loose window of a Space that no longer exists.
  tab_store_.RemoveForSpace(space_id);
  url_router_->DropRulesForSpace(space_id);
  session_restore_->ForgetSpace(space_id);
  // Every window's Undo steps in that Space go with it (the Mac's rule).
  for (auto& [slot, history] : window_undo_) {
    const auto in_space = [&](const PhiUndoEntry& entry) {
      return entry.space_id == space_id;
    };
    std::erase_if(history.undo, in_space);
    std::erase_if(history.redo, in_space);
  }
  // A user delete (not sync's own purge) tombstones the account's Space.
  if (sync_keys_ && !space_manager_->sync_applying()) {
    sync_keys_->NoteLocalSpaceDeleted(space_id);
  }
}

void PhiCoordinator::RehomeSpaceData(const std::string& space_id,
                                     const std::string& profile_id) {
  // The rows the Space owns move with it — the Mac's "bookmarks stay with
  // the Space". Pins held at profile or app scope carry no Space and stay
  // with their profile, so a re-profiled Space picks the new one's up.
  tab_store_.RehomeSpace(space_id, profile_id);
  // Any parked window from the previous session belongs to the OLD profile;
  // materializing it now would reopen the Space where it no longer lives.
  session_restore_->ClearParkedSpace(space_id);
}

bool PhiCoordinator::DeleteProfileById(const std::string& profile_id) {
  if (!profile_service_->DeleteProfileById(profile_id)) {
    return false;
  }
  // An agent-only profile's mark goes with it (the dedicated one is made
  // afresh on the next agentProfile request).
  preferences_.ForgetAgentOnlyProfile(profile_id);
  // Its Archived Tabs go with it (the Mac deletes them with the profile).
  tab_archive_->RemoveProfile(profile_id);
  return true;
}

void PhiCoordinator::CleanUpOrphanedProfileData() {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return;
  if (orphan_profile_cleanup_ran_) {
    return;
  }
  orphan_profile_cleanup_ran_ = true;
  // The profile list must have loaded: an empty or unreadable list would
  // make every profile look orphaned.
  std::set<std::string> known;
  for (const PhiProfileSummary& profile : profile_service_->AllProfiles()) {
    known.insert(profile.id);
  }
  if (known.empty()) {
    LOG(WARNING) << "[PhiProfiles] orphan cleanup skipped: no profile list";
    return;
  }
  // Default is permanent and never ours to clean; the framework keeps the
  // Phi Chat profile out of the list on purpose.
  const auto ours = [](const std::string& id) {
    return !id.empty() && id != store::kDefaultProfileId && id != "PhiChat";
  };
  // Native sync's state lives in the account's sync folder. Where it exists,
  // a Space or pin may be on the account: deleting it here would publish the
  // deletion to every device, so those stay (logged).
  const std::wstring account_dir =
      data_account_.empty() ? std::wstring()
                            : PhiAccountDirPath(user_data_dir_, data_account_);
  const std::wstring sync_dir =
      account_dir.empty() ? std::wstring() : account_dir + L"\\sync";
  const bool sync_state =
      !sync_dir.empty() &&
      (::GetFileAttributesW((sync_dir + L"\\marker.json").c_str()) !=
           INVALID_FILE_ATTRIBUTES ||
       ::GetFileAttributesW((sync_dir + L"\\key_state.json").c_str()) !=
           INVALID_FILE_ATTRIBUTES);

  // Every profile id client data is bound to.
  std::set<std::string> with_data;
  for (const model::Space& space : space_manager_->spaces()) {
    if (ours(space.profile_id)) {
      with_data.insert(space.profile_id);
    }
  }
  for (const model::Space& space : space_manager_->hidden_spaces()) {
    if (ours(space.profile_id)) {
      with_data.insert(space.profile_id);
    }
  }
  for (const auto& [guid, row] : local_store_.tabs()) {
    if (row.profile_id && ours(*row.profile_id)) {
      with_data.insert(*row.profile_id);
    }
  }
  const model::PhiSettings& settings = preferences_.settings();
  for (const std::string& id : settings.agent_only_profile_ids) {
    if (ours(id)) {
      with_data.insert(id);
    }
  }
  if (ours(settings.agent_profile_id)) {
    with_data.insert(settings.agent_profile_id);
  }
  for (const std::string& id : settings.disallowed_agent_profile_ids) {
    if (ours(id)) {
      with_data.insert(id);
    }
  }
  for (const auto& [id, folder] : settings.folio_profile_folders) {
    if (ours(id)) {
      with_data.insert(id);
    }
  }
  std::unique_ptr<PhiKeyStateFile> key_state;
  if (!sync_dir.empty() &&
      ::GetFileAttributesW((sync_dir + L"\\key_state.json").c_str()) !=
          INVALID_FILE_ATTRIBUTES) {
    // sync_keys_ is built only after sign-in, later than this; nothing else
    // holds the file yet.
    key_state = std::make_unique<PhiKeyStateFile>(sync_dir +
                                                  L"\\key_state.json");
    for (const auto& [id, uuid] : key_state->ProfileMappings()) {
      if (ours(id)) {
        with_data.insert(id);
      }
    }
  }
  std::set<std::string> ids;  // The orphans: bound to, but not listed.
  bool known_profile_has_data = false;
  for (const std::string& id : with_data) {
    if (known.count(id)) {
      known_profile_has_data = true;
    } else {
      ids.insert(id);
    }
  }

  // Reset guard. A GitHub #36 orphan was never in Local State: Phi exited
  // before Chromium first wrote it. So the client keeps every profile id it
  // has seen in Chromium's list at a launch (PhiKnownProfiles.json, beside
  // Local State, only ever added to). An orphan in that record is a profile
  // Local State HAD and lost: the file was reset, rebuilt or replaced, and
  // deleting would destroy data a restored Local State could still bind.
  // Before the record exists (the first launch of a build with it), several
  // orphans at once with no listed non-Default profile holding data looks
  // the same way: everything but Default forgotten.
  const std::wstring record_path =
      user_data_dir_.empty() ? std::wstring()
                             : user_data_dir_ + L"\\PhiKnownProfiles.json";
  std::set<std::string> seen_before;
  PhiJsonFileStatus record_status = PhiJsonFileStatus::kUnreadable;
  if (!record_path.empty()) {
    base::DictValue record;
    record_status = PhiReadJsonFile(record_path, &record);
    if (record_status == PhiJsonFileStatus::kOk) {
      if (const base::ListValue* list = record.FindList("ids")) {
        for (const base::Value& v : *list) {
          if (v.is_string()) {
            seen_before.insert(v.GetString());
          }
        }
      }
    }
  }
  std::vector<std::string> seen_and_lost;
  for (const std::string& id : ids) {
    if (seen_before.count(id)) {
      seen_and_lost.push_back(id);
    }
  }
  const bool no_record = record_status != PhiJsonFileStatus::kOk;
  const bool everything_lost =
      no_record && ids.size() >= 2 && !known_profile_has_data;
  // The record grows by what Chromium lists now, whatever happens below; a
  // lost id stays in it, so a skipped cleanup stays skipped.
  if (!record_path.empty() &&
      record_status != PhiJsonFileStatus::kUnreadable) {
    std::set<std::string> next = seen_before;
    next.insert(known.begin(), known.end());
    if (next != seen_before || no_record) {
      base::ListValue list;
      for (const std::string& id : next) {
        list.Append(id);
      }
      base::DictValue record;
      record.Set("ids", std::move(list));
      PhiWriteJsonFile(record_path, std::move(record), /*schema=*/1);
    }
  }
  if (ids.empty()) {
    return;
  }
  if (!seen_and_lost.empty() || everything_lost) {
    std::string lost;
    for (const std::string& id : ids) {
      lost += (lost.empty() ? "" : ", ") + id;
    }
    std::string why;
    for (const std::string& id : seen_and_lost) {
      why += (why.empty() ? "" : ", ") + id;
    }
    LOG(ERROR) << "[PhiProfiles] orphan cleanup SKIPPED: Local State looks "
                  "reset, nothing deleted. Not listed: "
               << lost << "; "
               << (seen_and_lost.empty()
                       ? std::string("no earlier record, and no listed "
                                     "profile besides Default holds data")
                       : "listed at an earlier launch: " + why)
               << ". Their data stays bound to those ids.";
    return;
  }

  std::string known_list;
  for (const std::string& id : known) {
    known_list += (known_list.empty() ? "" : ", ") + id;
  }
  LOG(WARNING) << "[PhiProfiles] orphan cleanup: profiles in Local State: "
               << known_list << "; sync state "
               << (sync_state ? "present" : "absent");
  for (const std::string& id : ids) {
    LOG(WARNING) << "[PhiProfiles] orphaned profile id " << id
                 << ": not in Chromium's profile list";
    // Spaces (with their bookmarks, Space-scoped pins, URL rules and
    // restore records, through the ordinary delete).
    std::vector<model::Space> spaces;
    for (const model::Space& space : space_manager_->spaces()) {
      if (space.profile_id == id) {
        spaces.push_back(space);
      }
    }
    for (const model::Space& space : spaces) {
      if (sync_state) {
        LOG(WARNING) << "[PhiProfiles]   kept Space " << space.id << " \""
                     << space.name << "\" of " << id
                     << ": the account has sync state";
        continue;
      }
      const bool deleted = space_manager_->DeleteSpace(space.id);
      LOG(WARNING) << "[PhiProfiles]   "
                   << (deleted ? "deleted" : "could not delete") << " Space "
                   << space.id << " \"" << space.name << "\" of " << id;
    }
    for (const model::Space& space : space_manager_->hidden_spaces()) {
      if (space.profile_id == id) {
        LOG(WARNING) << "[PhiProfiles]   kept sync-hidden Space " << space.id
                     << " of " << id;
      }
    }
    // Profile-scoped pins (Space-scoped ones went with their Space).
    std::vector<std::string> pins;
    size_t other_rows = 0;
    for (const auto& [guid, row] : local_store_.tabs()) {
      if (row.profile_id != id) {
        continue;
      }
      if (row.type == store::RowType::kPinnedTab && !row.space_id) {
        pins.push_back(guid);
      } else {
        ++other_rows;
      }
    }
    for (const std::string& guid : pins) {
      if (!local_store_.FindTab(guid)) {
        continue;  // The other row of a pair already removed.
      }
      if (sync_state) {
        LOG(WARNING) << "[PhiProfiles]   kept pin " << guid << " of " << id
                     << ": the account has sync state";
        continue;
      }
      const bool removed = tab_store_.Remove(guid);
      LOG(WARNING) << "[PhiProfiles]   "
                   << (removed ? "removed" : "could not remove") << " pin "
                   << guid << " of " << id;
    }
    if (other_rows) {
      LOG(WARNING) << "[PhiProfiles]   " << other_rows
                   << " other stored row(s) still name " << id;
    }
    // Local-only marks: never synced, safe in every account.
    if (preferences_.IsAgentProfile(id, std::string())) {
      preferences_.ForgetAgentOnlyProfile(id);
      LOG(WARNING) << "[PhiProfiles]   dropped the agent-only mark of " << id;
    }
    if (!preferences_.AgentProfileAllowed(id)) {
      preferences_.SetAgentProfileAllowed(id, true);
      LOG(WARNING) << "[PhiProfiles]   dropped the agent refusal of " << id;
    }
    if (!preferences_.FolioFolderOverride(id).empty()) {
      preferences_.SetFolioFolderOverride(id, std::string());
      LOG(WARNING) << "[PhiProfiles]   dropped the Folio folder of " << id;
    }
    tab_archive_->RemoveProfile(id);
    // The account-profile link: the sync engine drops a mapping whose local
    // profile is gone in the same way (DropProfileMapping), so the next
    // profile to take this id is not taken for the account's profile.
    if (key_state) {
      std::map<std::string, std::string> mappings =
          key_state->ProfileMappings();
      if (mappings.erase(id)) {
        const bool saved = key_state->SetProfileMappings(mappings);
        LOG(WARNING) << "[PhiProfiles]   "
                     << (saved ? "dropped" : "could not drop")
                     << " the sync profile mapping of " << id;
      }
    }
  }
  // The startup profile may have named a deleted Space's profile.
  RememberStartupProfile();
}

bool PhiCoordinator::RenameProfileById(const std::string& profile_id,
                                       const std::string& name) {
  const bool renamed = profile_service_->RenameProfileById(profile_id, name);
  if (renamed && core_ui_.store().route() == data_core::BrowserStore::Route::kLegacy) {
    MirrorProfileNames();
  }
  return renamed;
}

void PhiCoordinator::RenameProfileWithReply(const std::string& profile_id,
    const std::string& name, int reply_id) {
  if (core_ui_.store().route() == data_core::BrowserStore::Route::kLegacy) {
    CompleteProfileReply(reply_id,RenameProfileById(profile_id,name)?"{\"ok\":true}":"{\"ok\":false}");
  } else {
    profile_service_->RenameProfileWithReply(profile_id,name,reply_id);
  }
}

bool PhiCoordinator::DeveloperMode() const {
  return preferences_.DeveloperMode();
}

void PhiCoordinator::SetDeveloperMode(bool enabled) {
  preferences_.SetDeveloperMode(enabled);
  if (enabled) {
    return;
  }
  // The Mac's setDeveloperModeEnabled(false), a kill switch for everything
  // the mode governs: agent control goes off — its own change handler
  // severs every live connection and revokes the session capabilities —
  // and so does every credential approval. Idempotent when the switch was
  // already off: the revoke still runs, in case anything is connected. (The
  // Mac also forgets its per-agent grants and locks the password manager;
  // Windows keeps no grants, and its vault helper has no lock verb.)
  SetAllowAgentControl(false);
  if (dispatcher_) {
    dispatcher_->RevokeAgentAccess();
  }
  credentials_.RevokeAllGrants();
}

bool PhiCoordinator::AllowAgentUserSpaces() const {
  return preferences_.AllowAgentUserSpaces();
}

bool PhiCoordinator::AgentAutoView() const {
  return preferences_.AgentAutoView();
}

void PhiCoordinator::RequestAgentAutoView(bool enabled) {
  preferences_.SetAgentAutoView(enabled);
}

bool PhiCoordinator::AllowAgentControl() const {
  return preferences_.AllowAgentControl();
}

void PhiCoordinator::SetAllowAgentControl(bool enabled) {
  preferences_.SetAllowAgentControl(enabled);
}

bool PhiCoordinator::MV2SupportEnabled() const {
  // Without a framework (or before it is up) show the Windows default: on.
  return framework_ ? framework_->IsMV2SupportEnabled() : true;
}

bool PhiCoordinator::MV2SupportInEffect() const {
  return framework_ ? framework_->IsMV2SupportInEffect() : true;
}

void PhiCoordinator::SetMV2SupportEnabled(bool enabled) {
  if (framework_) {
    framework_->SetMV2SupportEnabled(enabled);
  }
}

int PhiCoordinator::HistoryRetentionDays() const {
  // Without a framework (or before it is up) show the Windows default:
  // Forever.
  return framework_ ? framework_->GetHistoryRetentionDays() : 0;
}

void PhiCoordinator::SetHistoryRetentionDays(int days) {
  if (framework_) {
    framework_->SetHistoryRetentionDays(days);
  }
}

void PhiCoordinator::SetAllowAgentUserSpaces(bool enabled) {
  preferences_.SetAllowAgentUserSpaces(enabled);
}

void PhiCoordinator::SetAgentProfileAllowed(const std::string& profile_id,
                                            bool allowed) {
  preferences_.SetAgentProfileAllowed(profile_id, allowed);
}

void PhiCoordinator::OpenBrowserSettings() {
  OpenBrowserPage("chrome://settings");
}

void PhiCoordinator::OpenBrowserPage(const std::string& url) {
  if (const SlotId slot = registry_.FirstUserSlot(); slot.valid()) {
    RequestOpen(slot.value, url);
  }
}

void PhiCoordinator::OpenBrowserPageInProfile(const std::string& profile_id,
                                              const std::string& url) {
  // Settings ▸ Profiles' data pages (Clear browsing data and friends) act
  // on the profile whose tab shows them: opened in the first window, they
  // cleared ANOTHER profile's data. So a window of this profile only —
  // nothing at all rather than a fallback into another one.
  if (!framework_ || profile_id.empty() || url.empty()) {
    return;
  }
  const auto of_profile = [&](const std::string& space_id) {
    const Space* space = space_manager_->Find(space_id);
    return space && space->profile_id == profile_id &&
           !model::IsIncognitoSpaceId(space_id) &&
           !PhiIsAgentSpaceId(space_id);
  };
  // A user window showing one of its Spaces: the focused one first.
  PhiShellWindow* showing = nullptr;
  const HWND foreground = ::GetForegroundWindow();
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    if (!of_profile(controller->active_space())) {
      continue;
    }
    if (!showing || controller->shell_hwnd() == foreground) {
      showing = controller;
    }
  }
  if (showing) {
    RequestOpen(showing->slot().value, url);
    return;
  }
  // Else a window of its own for one of its Spaces — the last-active one
  // when it is this profile's, else the first in strip order — with the
  // page opened in it once its browser exists.
  std::string space_id;
  if (const std::string last = LastActiveSpaceId(); of_profile(last)) {
    space_id = last;
  }
  for (const Space& space : space_manager_->spaces()) {
    if (!space_id.empty()) {
      break;
    }
    if (of_profile(space.id)) {
      space_id = space.id;
    }
  }
  if (space_id.empty() || !CanUseBrowser()) {
    LOG(WARNING) << "[PhiClient] no window or Space of profile " << profile_id
                 << " to open " << url << " in";
    return;
  }
  PendingCreation creation;
  creation.space_id = space_id;
  creation.open_urls.push_back(url);
  RequestSpaceBrowser(std::move(creation), /*pending=*/nullptr);
}

std::vector<std::string> PhiCoordinator::ProfileSummaries() const {
  return profile_service_->ProfileSummaries();
}

void PhiCoordinator::CreateProfileNamed(const std::string& name) {
  profile_service_->CreateProfileNamed(name);
}

std::vector<std::string> PhiCoordinator::SearchEngines(
    const std::string& profile_id) const {
  std::vector<std::string> rows;
  for (const PhiSearchEngineRow& engine :
       profile_service_->SearchEngines(profile_id)) {
    rows.push_back(PhiSearchEngineWireRow(engine));
  }
  return rows;
}

bool PhiCoordinator::SetSearchEngine(const std::string& profile_id,
                                     const std::string& keyword) {
  return profile_service_->SetSearchEngine(profile_id, keyword);
}

std::string PhiCoordinator::DownloadDirectory(
    const std::string& profile_id) const {
  return profile_service_->DownloadDirectory(profile_id);
}

bool PhiCoordinator::SetDownloadDirectory(const std::string& profile_id,
                                          const std::string& dir) {
  return profile_service_->SetDownloadDirectory(profile_id, dir);
}

void PhiCoordinator::CreateSpaceNamed(const std::string& name) {
  if (name.empty()) {
    return;
  }
  base::DictValue payload;
  payload.Set("name", name);
  std::string json;
  base::JSONWriter::Write(payload, &json);
  // The same path the control verb takes — one creation flow.
  dispatcher().ExecuteControlOnUi(
      "agentSpace.spaces.create", json,
      PhiControlDispatcher::ControlCaller::kInternal);
}

bool PhiCoordinator::OpenCreateSpaceWindow(
    const std::string& initial_profile_id,
    HWND anchor) {
  // The focused browser window's slot presents the new Space, as it does
  // for its own "New Space…"; seeded like the strip's form — the active
  // Space's theme is what the random pick must differ from.
  PhiShellWindow* controller = FocusedUserController();
  if (!controller) {
    return false;
  }
  std::string theme_id = SpaceThemeId(controller->active_space());
  if (theme_id.empty()) {
    theme_id = preferences_.ThemeId();
  }
  PhiCreateSpaceWindow::Open(controller, initial_profile_id, theme_id,
                             preferences_.Saturation(), anchor);
  return true;
}

bool PhiCoordinator::OpenSpaceThemeEditor(const std::string& space_id,
                                         HWND owner,
                                         const RECT& anchor_screen) {
  // Any browser window drives the editor: the record goes through the one
  // SpacesHost, and the Space's windows preview it wherever they are.
  PhiShellWindow* controller = FocusedUserController();
  return controller && PhiOpenSpaceThemePanelBeside(controller, owner,
                                                    anchor_screen, space_id);
}

bool PhiCoordinator::OpenLibrarySpaces() {
  // Settings ▸ Spaces ▸ "Manage Spaces in Library": the Library over the
  // focused browser window, on Spaces; Settings hides behind it (the Mac's
  // openLibrary then closeSettings). False with no window to open it over.
  PhiShellWindow* controller = FocusedUserController();
  if (!controller) {
    return false;
  }
  PhiLibrary::Open(controller, PhiLibrarySection::kSpaces);
  ::SetForegroundWindow(controller->shell_hwnd());
  return true;
}

std::vector<std::string> PhiCoordinator::URLRuleRows() const {
  // Legacy text rows are not a substitute for core's stable-id view.
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return {};
  return url_router_->RuleRows();
}

void PhiCoordinator::EditCoreRulesWithReply(data_core::host::EditRules edits,int reply_id){
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  if(!core_ui_.EditRules(std::move(operation),std::move(edits),[this,reply_id](auto result){
    bool ok=result.status==data_core::CommandWork::Status::kCompleted && result.outcome &&
        (result.outcome->kind.index()==data_core::host::Outcome::kChanged ||
         result.outcome->kind.index()==data_core::host::Outcome::kUnchanged ||
         result.outcome->kind.index()==data_core::host::Outcome::kRulesCreated);
    CompleteProfileReply(reply_id,ok?std::string("{\"ok\":true}"):std::string("{\"ok\":false,\"error\":\"")+data_core::CommandWork::Failure(result)+"\"}");
  }))CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"core_unavailable\"}");
}

const PhiPreferences& PhiCoordinator::Preferences() const {
  return preferences_;
}

const PhiSpaceManager& PhiCoordinator::SpaceList() const {
  return *space_manager_;
}

const PhiProfileService& PhiCoordinator::ProfileList() const {
  return *profile_service_;
}

PhiAccountAndFeedback& PhiCoordinator::Account() {
  return account_;
}

PhiUrlRouter& PhiCoordinator::UrlRules() {
  return *url_router_;
}

PhiContentBlocking& PhiCoordinator::ContentBlocking() {
  return content_blocking_;
}

void PhiCoordinator::AddURLRule(const std::string& space_id,
                                const std::string& host,
                                const std::string& path_prefix,
                                bool ask) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return;
  url_router_->AddRule(space_id, host, path_prefix, ask);
}

void PhiCoordinator::SetURLRulePattern(int index,
                                       const std::string& host,
                                       const std::string& path_prefix) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return;
  url_router_->SetRulePattern(index, host, path_prefix);
}

void PhiCoordinator::SetURLRuleTarget(int index,
                                      const std::string& space_id,
                                      bool ask) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return;
  url_router_->SetRuleTarget(index, space_id, ask);
}

void PhiCoordinator::RemoveURLRule(int index) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return;
  url_router_->RemoveRule(index);
}

void PhiCoordinator::AddSettingsObserver(PhiSettingsObserver* observer) {
  settings_observers_.push_back(observer);
}

void PhiCoordinator::RemoveSettingsObserver(PhiSettingsObserver* observer) {
  std::erase(settings_observers_, observer);
}

void PhiCoordinator::NotifySettingsObservers(PhiSettingsChange what) {
  // Over a copy: a window may close (and unsubscribe) from inside.
  const std::vector<PhiSettingsObserver*> observers = settings_observers_;
  for (PhiSettingsObserver* observer : observers) {
    observer->OnSettingsChanged(what);
  }
}

// PhiPreferences::Observer ----------------------------------------------------

void PhiCoordinator::OnPreferencesChanged(
    PhiPreferences::PreferenceChange what) {
  using PreferenceChange = PhiPreferences::PreferenceChange;
  // A synced preference changed here: Phi native sync publishes it after a
  // short debounce (the service ignores its own writes of pulled values).
  if (sync_keys_ && core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy) {
    switch (what) {
      case PreferenceChange::kLayoutMode:
      case PreferenceChange::kBookmarkBar:
      case PreferenceChange::kTheme:
      case PreferenceChange::kNewTab:
      case PreferenceChange::kFullUrl:
      case PreferenceChange::kSyncedMisc:
      case PreferenceChange::kPinScope:
        sync_keys_->NoteLocalSettingsChanged();
        break;
      default:
        break;
    }
  }
  switch (what) {
    case PreferenceChange::kAccess:
      return;  // Read at the next resolve; nothing live to redo.
    case PreferenceChange::kLayoutMode:
      // Every slot re-lays out: the layout is a client-wide setting, so two
      // windows side by side must never disagree.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->ApplyLayoutMode(preferences_.LayoutMode());
      }
      // Falls through to the Settings notification below: an open
      // Appearance picker follows a switch made from either Layout menu,
      // a shortcut, sync or the pipe (PHI-2105).
      break;
    case PreferenceChange::kSidebarWidth:
    case PreferenceChange::kBottomBar:
    case PreferenceChange::kBookmarkBar:
    case PreferenceChange::kNewTabsAtTop:  // The New Tab row changes edge.
      // The sidebar, or the bar's band, takes/releases part of the content
      // rect in every window.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->LayoutContents();
      }
      registry_.InvalidateAll();
      return;
    case PreferenceChange::kTextSize:
      // Fonts and row heights change in every window: the shells rebuild
      // their faces, then lay the sidebar out again.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->ApplyTextSize();
      }
      registry_.InvalidateAll();
      break;
    case PreferenceChange::kSpaceSwitcher:
      // The header's Space row and the bottom switcher trade places in
      // every window; the open Settings picker follows below.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->LayoutContents();
        controller->ScheduleRefresh();
      }
      registry_.InvalidateAll();
      break;
    case PreferenceChange::kTheme:
    case PreferenceChange::kSaturation:
      // The same fan-out as a Windows light/dark switch (the bus observer
      // above): the per-Space overrides follow the app palette and every
      // slot repaints, and then every open Phi window — Settings, Feedback
      // and the other secondary windows, popovers, panels — re-reads its
      // colours. Without the second half an open Settings window kept its
      // caption band in the appearance it opened with.
      PhiThemeBus::Get().Broadcast();
      if (what == PreferenceChange::kTheme) {
        PushAppearance();  // Chromium's menus and pages follow (PHI-2200).
      }
      break;
    case PreferenceChange::kFullUrl:
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->RefreshAddressField();
      }
      registry_.InvalidateAll();  // The address fields repaint.
      break;
    case PreferenceChange::kOpenIndicators:
    case PreferenceChange::kDimUnloaded:
      registry_.InvalidateAll();  // The sidebars repaint their icons and dots.
      break;
    case PreferenceChange::kTabClosing:
      break;  // Read at the double-click and when a menu opens.
    case PreferenceChange::kLinkGroups:
      break;  // Read as each link tab arrives.
    case PreferenceChange::kSitePreviews:
      // The store drops what turned-off sites fetched and tells every
      // window (dots, subtitles, an open card).
      if (site_preview_store_) {
        site_preview_store_->SetSettings(preferences_.SitePreviewSettings());
      }
      break;
    case PreferenceChange::kKeepPinnedLoaded:
      // Each sidebar pushes its pinned tabs' state on its next rebuild.
    case PreferenceChange::kBookmarkRoot:
      // Another window may be showing the same Space.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->ScheduleRefresh();
      }
      break;
    case PreferenceChange::kSidebarTransparency:
      // The DWM backdrop is set (or dropped) per window and the tint's alpha
      // re-read; the corners, split ground and regrade follow it, as on a
      // palette change.
      // The page margin moves every band: lay the window out again too.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->ApplyPalette();
        controller->LayoutContents();
        if (HWND shell = controller->shell_hwnd()) {
          ::InvalidateRect(shell, nullptr, FALSE);
        }
      }
      registry_.InvalidateAll();
      break;
    case PreferenceChange::kPeek:
      PushPeekPreferences();  // The framework owns both decisions it gates.
      break;
    case PreferenceChange::kPeekPanelSize:
      PhiPeekPanel::SetPanelSize(preferences_.PeekPanelSize());
      surface_coordinator_.RepositionPeeks();
      break;
    case PreferenceChange::kKiosk:
      PushKioskPreferences();  // Likewise: the click is remapped there.
      break;
    case PreferenceChange::kMiniPlayer:
      PushMiniPlayerPreference();
      break;
    case PreferenceChange::kRestore:
      PushRestorePreference();  // Every LOADED profile takes the choice.
      break;
    case PreferenceChange::kLanguage:
      PushDisplayLanguageToChromium();
      break;
    case PreferenceChange::kLocaleStrings:
      // Every piece of chrome caches the strings it was built with, so the
      // whole UI is rebuilt: the app menus are recreated from their (new)
      // labels.
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->RebuildAppMenu();
        if (HWND shell = controller->shell_hwnd()) {
          ::InvalidateRect(shell, nullptr, TRUE);
        }
      }
      registry_.InvalidateAll();
      return;
    case PreferenceChange::kAnalytics:
      PhiTelemetry::Get().SetEnabled(preferences_.AnalyticsEnabled());
      // A value adopted from Chromium's stored consent is already
      // Chromium's; pushing it back would only rewrite it.
      if (framework_ && !adopting_stored_metrics_consent_) {
        framework_->SetMetricsReportingEnabled(preferences_.AnalyticsEnabled());
      }
      break;
    case PreferenceChange::kShortcuts:
      // The keyboard hook reads the effective chords live; the ⋯ menus
      // spell them in their chord column, so each is rebuilt (the Mac
      // rebuilds its menu after every change).
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->RebuildAppMenu();
      }
      return;
    case PreferenceChange::kNewTab:
      // Likewise: the refill / seed tab of an empty window is decided there.
      PushNewTabPreferences();
      break;
    case PreferenceChange::kPreviews:
    case PreferenceChange::kAgentControl:
      // A "Deny" at the connection prompt stands only until the user next
      // touches the switch; the next connection asks again (or is admitted).
      if (dispatcher_) {
        dispatcher_->ForgetAgentControlDenial();
        if (!preferences_.AllowAgentControl()) {
          // OFF cuts every agent that is connected now — the switch is not
          // only a door for newcomers (the Mac severs all live connections).
          dispatcher_->RevokeAgentAccess();
        }
      }
      break;
    case PreferenceChange::kAgentAutoView:
      AgentRunStateChanged();  // Turning it on surfaces a running agent now.
      break;
    case PreferenceChange::kFolio:
      // The opt-in arms Mirage's site rules; a folder change needs nothing
      // live (each save resolves its folder when it starts).
      folio_.BroadcastArmedState();
      break;
    case PreferenceChange::kAgentUserSpaces:
      // Nothing on screen shows a shadow window, so none outlives the switch
      // that allowed it. Agent Spaces stay: the user can see and end those.
      if (!preferences_.AllowAgentUserSpaces()) {
        agent_manager_.CloseAllShadowWindows("agent user-Space access off");
      }
      break;
    case PreferenceChange::kDeveloper:
    case PreferenceChange::kAnimation:
    case PreferenceChange::kPinScope:
    case PreferenceChange::kSyncedMisc:
      break;  // Settings shows them; nothing else consumes a change.
  }
  NotifySettingsObservers(PhiSettingsChange::kPreferences);
}

// PhiSpaceManager::Observer ---------------------------------------------------

void PhiCoordinator::OnSpacesChanged(PhiSpaceManager::SpacesChange what) {
  using SpacesChange = PhiSpaceManager::SpacesChange;
  RememberStartupProfile();  // The default Space or its binding may move.
  // Phi native sync publishes the user's Space edits (not its own).
  if (core_ui_.store().route()==data_core::BrowserStore::Route::kLegacy &&
      sync_keys_ && !space_manager_->sync_applying()) {
    sync_keys_->NoteLocalSpacesChanged();
  }
  switch (what) {
    case SpacesChange::kOrder:
      // The chips, and Settings' Space list (a strip drag reorders it too).
      registry_.InvalidateAll();
      break;
    case SpacesChange::kList:
      registry_.InvalidateAll();
      break;
    case SpacesChange::kTheme:
      for (PhiShellWindow* controller : registry_.Controllers()) {
        controller->ApplyPalette();
      }
      break;
    case SpacesChange::kProfile:
      registry_.InvalidateAll();
      PushSpaceMenu();  // The wire's Space list carries the binding.
      break;
  }
  NotifySettingsObservers(PhiSettingsChange::kSpaces);
  if (what == SpacesChange::kList) {
    for (PhiShellWindow* controller : registry_.Controllers()) {
      if (controller->NeedsSpaceReplacement()) {
        SurfaceSpaceInSlot(controller->slot(), space_manager_->DefaultSpaceId(),
                           nullptr);
      }
    }
  }
}

void PhiCoordinator::RebuildSpacePalettes() {
  space_manager_->RebuildSpacePalettes();
}

void PhiCoordinator::OpenUrlInMainWindow(const std::string& url) {
  if (!framework_ || url.empty()) {
    return;
  }
  // The focused user window; a Kiosk has no Space of its own to prefer, so
  // the page lands wherever the user's browsing already lives — in the
  // browser that slot is SHOWING, never its original.
  PhiShellWindow* main = FocusedUserController();
  if (!main) {
    return;
  }
  framework_->OpenTab(ResolveBrowser(main->slot()), url.c_str());
  if (HWND shell = main->shell_hwnd()) {
    ::SetForegroundWindow(shell);
  }
}

void PhiCoordinator::MoveKioskPageToSpace(BrowserId kiosk,
                                          const std::string& space_id,
                                          const std::string& url) {
  RunAfterWindowlessRestore("Kiosk move", [this, kiosk, space_id, url] {
    // A Kiosk closed while the move waited took its page with it.
    if (registry_.Kiosk(kiosk)) {
      url_router_->RouteUrlToSpace(space_id, url, kiosk, kiosk);
    }
  });
}

std::string PhiCoordinator::KioskTargetSpaceId() const {
  return space_manager_->KioskTargetSpaceId();
}

std::string PhiCoordinator::KioskIncognitoSpaceId() {
  return ResolveIncognitoRouteSpace();
}

const PhiPalette& PhiCoordinator::PaletteForSlot(int64_t slot) const {
  return space_manager_->PaletteForSlot(slot);
}

const PhiPalette& PhiCoordinator::PaletteForSpace(
    const std::string& space_id) const {
  return space_manager_->PaletteForSpace(space_id);
}

std::string PhiCoordinator::SpaceThemeId(const std::string& space_id) const {
  return space_manager_->SpaceThemeId(space_id);
}

void PhiCoordinator::SetSpaceTheme(const std::string& space_id,
                                   const std::string& theme_id) {
  space_manager_->SetSpaceTheme(space_id, theme_id);
}

const PhiPalette& PhiCoordinator::Palette() const {
  return preferences_.Palette();
}

std::string PhiCoordinator::ThemeId() const {
  return preferences_.ThemeId();
}

PhiAppearance PhiCoordinator::Appearance() const {
  return preferences_.Appearance();
}

void PhiCoordinator::SetThemeId(const std::string& id) {
  preferences_.SetThemeId(id);
}

void PhiCoordinator::SetAutoPictureInPictureMode(const std::string& mode) {
  preferences_.SetAutoPictureInPictureMode(mode);
}

void PhiCoordinator::SetMiniPlayer(bool enabled, const std::string& mode) {
  preferences_.SetMiniPlayer(enabled, mode);
}

void PhiCoordinator::SetAppearance(PhiAppearance appearance) {
  preferences_.SetAppearance(appearance);
}

void PhiCoordinator::RequestAppearance(PhiAppearance appearance) {
  SetAppearance(appearance);
}

void PhiCoordinator::RequestSettings() {
  PhiSettingsWindow::Open(this, SettingsAnchor());
}

HWND PhiCoordinator::SettingsAnchor() {
  PhiShellWindow* focused = FocusedUserController();
  return focused ? focused->shell_hwnd() : nullptr;
}

void PhiCoordinator::RequestUrlRulesEditor(HWND anchor) {
  // The universal URL Rules editor: one app-global window over the router,
  // the Space list and the profile names (all PhiSettingsHost reads).
  PhiUrlRulesWindow::Open(this, anchor);
}

void PhiCoordinator::RequestAbout(HWND anchor) {
  // A link opens in the window the user is in (the Mac's active window
  // controller), else the first one.
  PhiAboutWindow::Open(anchor, [this](const std::string& url) {
    PhiShellWindow* focused = FocusedUserController();
    const SlotId slot = focused ? focused->slot() : registry_.FirstUserSlot();
    if (slot.valid()) {
      RequestOpen(slot.value, url);
      if (PhiShellWindow* window = registry_.Resolve(slot.value)) {
        ::SetForegroundWindow(window->shell_hwnd());
      }
    }
  });
}

void PhiCoordinator::RequestFeedback(int64_t slot,
                                     const PhiFeedbackContext& context) {
  PhiShellWindow* controller = registry_.Resolve(slot);
  account_.OpenFeedback(controller ? controller->shell_hwnd() : nullptr,
                        context);
}

void PhiCoordinator::OnShowFeedbackRequested() {
  // Chromium's IDC_FEEDBACK (Help ▸ Report an Issue via the framework, the
  // sad tab's Send feedback, …): the window the user is looking at —
  // an incognito one included.
  const HWND foreground = ::GetForegroundWindow();
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (!controller->is_agent() && controller->shell_hwnd() == foreground) {
      controller->OpenFeedback();
      return;
    }
  }
  if (PhiShellWindow* controller = FocusedUserController()) {
    controller->OpenFeedback();
  }
}

void PhiCoordinator::RequestSpaceIconPicker(const std::string& space_id) {
  PhiSettingsWindow::Open(this, SettingsAnchor());
  PhiSettingsWindow::ShowSpacePicker(space_id);
}

int64_t PhiCoordinator::SlotAtScreenPoint(POINT screen,
                                          int64_t exclude_slot) const {
  // WindowFromPoint respects z-order; a hit on the browser child (or any
  // shell child) normalizes to its top-level shell.
  const HWND at = ::GetAncestor(::WindowFromPoint(screen), GA_ROOT);
  if (!at) {
    return 0;
  }
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->slot() != SlotId{exclude_slot} &&
        controller->shell_hwnd() == at) {
      return controller->slot().value;
    }
  }
  return 0;
}

void PhiCoordinator::NoteTearOffDrop(POINT screen) {
  tear_off_drop_ = screen;
  tear_off_drop_at_ = ::GetTickCount64();
}

bool PhiCoordinator::TakeTearOffDrop(POINT* screen) {
  if (!tear_off_drop_at_) {
    return false;
  }
  // The Mac's tearOffPlacementTimeout: a tear-off the framework never
  // answered must not place some unrelated window later.
  constexpr ULONGLONG kTearOffPlacementTimeoutMs = 4000;
  const bool fresh =
      ::GetTickCount64() - tear_off_drop_at_ <= kTearOffPlacementTimeoutMs;
  tear_off_drop_at_ = 0;
  if (!fresh) {
    return false;
  }
  *screen = tear_off_drop_;
  return true;
}

bool PhiCoordinator::ConvertStoredRow(SlotId slot,
                                      const std::string& guid,
                                      bool to_bookmark,
                                      const std::string& parent_guid,
                                      int index) {
  const std::optional<PhiRow> found = tab_store_.Find(guid);
  if (!found) {
    return false;
  }
  const PhiRow row = *found;  // The store mutates below; keep a copy.
  if (to_bookmark ? row.type != PhiRowType::kPinnedTab
                  : row.type != PhiRowType::kBookmark) {
    return false;  // Folders and same-kind rows never convert.
  }
  // The NEW row belongs to the Space it was dropped in (the Mac passes the
  // state's profileId/spaceId) — not to the old row's owner: a profile- or
  // app-scoped pin carries no Space, and a bookmark made under that owner
  // would show in no sidebar at all.
  std::string profile_id, space_id;
  if (!OwnerForSlot(slot, &profile_id, &space_id)) {
    return false;
  }
  // Every live tab bound to the row — either pane — by tag.
  const std::vector<BoundTab> bound = TabsBoundTo(guid);
  // The other kind of row, same panes, same favicons, same arrangement —
  // the Mac's movePinnedTabOut(toBookmark:) / moveBookmarkOut(toPinnedTabs:).
  const std::string new_guid =
      to_bookmark
          ? tab_store_.AddBookmark(profile_id, space_id, parent_guid,
                                   row.title, row.url, /*folder=*/false,
                                   row.favicon_base64, row.favicon_width,
                                   row.favicon_height)
          : tab_store_.AddPinned(profile_id, space_id, row.title, row.url,
                                 row.favicon_base64, row.favicon_width,
                                 row.favicon_height);
  if (new_guid.empty()) {
    return false;
  }
  if (!row.url_b.empty()) {
    tab_store_.SetRowSecondary(new_guid, row.url_b, row.title_b,
                               row.favicon_b_base64, row.favicon_b_width,
                               row.favicon_b_height);
    tab_store_.SetRowExtraPanes(new_guid, row.more);
  }
  if (!row.layout.empty()) {
    tab_store_.SetRowLayout(new_guid, row.layout);
  }
  tab_store_.Reorder(new_guid, index >= 0 ? index
                                          : std::numeric_limits<int>::max());
  // Retarget the live tab(s) at the new row — the Mac's updateTabCustomValue
  // — BEFORE the old row goes, so nothing reads as closed in between.
  if (framework_) {
    for (const BoundTab& b : bound) {
      TagTab(b.browser, b.tab.value,
                                TagForPane(new_guid, b.pane).c_str());
    }
  }
  tab_store_.Remove(guid);
  registry_.InvalidateAll();
  NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  return true;
}

bool PhiCoordinator::RequestDropTabOnWindow(int64_t source_slot,
                                            int tab_a,
                                            int tab_b,
                                            int64_t target_slot) {
  PhiShellWindow* source = registry_.Resolve(source_slot);
  PhiShellWindow* target = registry_.Resolve(target_slot);
  if (!source || !target || !framework_) {
    return false;
  }
  // Never across the off-the-record boundary.
  if (source->is_incognito() != target->is_incognito()) {
    return false;
  }
  const BrowserId source_browser = ResolveBrowser(SlotId{source_slot});
  const BrowserId target_browser = ResolveBrowser(SlotId{target_slot});
  // By id, one move per member: a split pair moves both, and the framework
  // resolves each index inside the call, after the previous move shifted
  // the strip. A tab no longer in the source is a refused drop.
  bool ok = true;
  // A split of three or four moves every pane, whichever two were named.
  std::vector<TabId> moving = {TabId{tab_a}, TabId{tab_b}};
  if (const phi_framework::SplitSnapshot* split =
          window_model_.SplitOfTab(source_browser, TabId{tab_a})) {
    for (const TabId pane : PhiSplitPanes(*split)) {
      if (std::find(moving.begin(), moving.end(), pane) == moving.end()) {
        moving.push_back(pane);
      }
    }
  }
  for (const TabId tab : moving) {
    if (!tab.valid()) {
      continue;
    }
    ok = window_model_.FindTab(source_browser, tab) &&
         framework_->MoveTabToWindowById(source_browser, tab, target_browser) &&
         ok;
  }
  if (ok) {
    source->ScheduleRefresh();
    target->ScheduleRefresh();
  }
  return ok;
}

bool PhiCoordinator::AlwaysShowBookmarkBar() const {
  return preferences_.AlwaysShowBookmarkBar();
}

void PhiCoordinator::SetAlwaysShowBookmarkBar(bool enabled) {
  preferences_.SetAlwaysShowBookmarkBar(enabled);
}

bool PhiCoordinator::BookmarkBarOnNewTab() const {
  return preferences_.BookmarkBarOnNewTab();
}

void PhiCoordinator::SetBookmarkBarOnNewTab(bool enabled) {
  preferences_.SetBookmarkBarOnNewTab(enabled);
}

bool PhiCoordinator::AccountInfo(std::string* name,
                                 std::string* email) const {
  return account_.AccountInfo(name, email);
}

bool PhiCoordinator::AccountSigningIn() const {
  return account_.AccountSigningIn();
}

bool PhiCoordinator::AccountSignedInForNewTabPage() const {
  return account_.AccountInfo(nullptr, nullptr) ||
         account_.has_test_feedback_account();
}

bool PhiCoordinator::AccountIsGuest() const {
  // The Mac's ApplicationState.isGuest: the profile button shows no avatar
  // in Guest Mode even while a session is signing in over it.
  return access_ == Access::kGuest;
}

const std::vector<uint8_t>& PhiCoordinator::AccountAvatarCircle(int px) {
  return account_.AccountAvatarCircle(px);
}

void PhiCoordinator::RequestSignIn() {
  account_.RequestSignIn();
}

void PhiCoordinator::RequestSignOut() {
  const bool was_signed_in = access_ == Access::kSignedIn;
  if (was_signed_in && framework_) {
    // The Sign out is committed: whoever gets browser access next must not
    // get these windows back (the Mac's markSignOutSessionDiscard). Marked
    // first, so a quit or a crash from here on still discards at the next
    // launch.
    framework_->MarkSignOutSessionDiscard();
    sign_out_discard_pending_ = true;
  }
  account_.RequestSignOut();
  if (was_signed_in) {
    RequireLogin();  // The Mac's requireLogin: never silently to guest.
  }
}

void PhiCoordinator::DiscardSignedOutSession() {
  if (!sign_out_discard_pending_) {
    return;
  }
  sign_out_discard_pending_ = false;
  if (!framework_) {
    return;
  }
  // The Mac closes its windows at Sign out; this client keeps them hidden
  // behind the login gate, so their pages go here instead. A browser left
  // with no tab gets a fresh one or shows the placeholder, by the New tab
  // setting, as it does when the user closes its last tab. The mark made
  // every one of them close without a leave-page prompt.
  int closed = 0;
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    for (const std::string& space_id : controller->space_order()) {
      const BrowserId browser = controller->BrowserIdForSpace(space_id);
      const phi_framework::WindowSnapshot* snapshot =
          browser.valid() ? window_model_.Get(browser) : nullptr;
      if (!snapshot) {
        continue;
      }
      std::vector<TabId> tabs;
      for (const phi_framework::TabSnapshot& tab : snapshot->tabs) {
        tabs.push_back(tab.id);
      }
      for (const TabId tab : tabs) {
        surface_coordinator_.CloseSurfacesForOrigin(tab);
        closed += framework_->CloseTabById(browser.value, tab.value) ? 1 : 0;
      }
    }
  }
  // After the closes: they put entries into Undo Close, which this empties
  // along with Session restore.
  framework_->ConsumeSignOutSessionDiscard();
  LOG(INFO) << "[PhiClient] signed-out session discarded: " << closed
            << " tabs closed";
  registry_.InvalidateAll();
}

// --- The onboarding gate ------------------------------------------------------

void PhiCoordinator::ResolveInitialAccess() {
  if constexpr (!kPhiSupportsAuthentication) {
    // The open-source build is Guest-only (the Mac's
    // resolveBrowserAccessFromAuthentication → enterGuestMode): no session
    // was loaded, no sign-in screen, Chromium's windows show at once.
    preferences_.SetGuestModeEnabled(true);
    access_ = Access::kGuest;
    LOG(INFO) << "[PhiClient] access: guest (open-source build)";
    return;
  }
  const bool skip =
      preferences_.SkipOnboarding() ||
      base::CommandLine::ForCurrentProcess()->HasSwitch("skip-onboarding");
  const PhiAuth& auth = account_.auth();
  const bool session = auth.signed_in();
  const int phase = session ? preferences_.OnboardingPhase(auth.user().sub) : 0;
  // The Mac's resolveInitialAccess: a finished account, else the persisted
  // guest choice, else the sign-in screen.
  if (session && phase >= 6) {
    access_ = Access::kSignedIn;
    if(guest_committed_account_.empty())preferences_.SetGuestModeEnabled(false);
    LOG(INFO) << "[PhiClient] access: signed in";
    return;
  }
  if (preferences_.GuestModeEnabled()) {
    if (session) {
      // A persisted Guest choice never revives an unfinished session (the
      // Mac's discardUncommittedLoginCredentials).
      account_.DiscardSession();
    }
    access_ = Access::kGuest;
    LOG(INFO) << "[PhiClient] access: guest";
    return;
  }
  if (skip) {
    access_ = session ? Access::kSignedIn : Access::kGuest;
    LOG(INFO) << "[PhiClient] access: onboarding skipped (test rig)";
    return;
  }
  access_ = Access::kLoginRequired;
  LOG(INFO) << "[PhiClient] access: login required (session=" << session
            << " phase=" << phase << ")";
  PhiOnboardingWindow::Page page = PhiOnboardingWindow::Page::kLogin;
  if (session) {
    if (phase == 0) {
      preferences_.SetOnboardingPhase(auth.user().sub, 1);
    }
    page = PhiOnboardingWindow::PageForPhase(std::max(1, phase));
  }
  // Deferred a turn (see WM_PHI_OPEN_ONBOARDING).
  ::PostMessageW(msg_hwnd_, WM_PHI_OPEN_ONBOARDING,
                 static_cast<WPARAM>(static_cast<int>(page)), 0);
}

void PhiCoordinator::GrantAccess(Access access) {
  // Before anything of the windows shows again.
  DiscardSignedOutSession();
  access_ = access;
  // The account now known is the one whose data the windows show.
  SyncDataAccountToAccess();
  SyncChromiumAccount();
  for (PhiShellWindow* controller : registry_.Controllers()) {
    controller->ShowHeldShell();
  }
  CloseOnboarding();
  if (!registry_.FirstUserSlot().valid()) {
    OpenDefaultShellIfNoUserWindow("access granted");
  }
  PushSpaceMenu();
  NotifySettingsObservers(PhiSettingsChange::kAccount);
}

void PhiCoordinator::RequireLogin() {
  access_ = Access::kLoginRequired;
  SyncChromiumAccount();
  preferences_.SetGuestModeEnabled(false);
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    controller->HideShell();
  }
  // Incognito windows are no user slots, so the loop above left them up
  // and usable behind the login gate. They hold nothing worth keeping:
  // closed (through the normal close path), not hidden.
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->is_incognito() && !controller->is_agent() &&
        controller->shell_hwnd()) {
      ::PostMessageW(controller->shell_hwnd(), WM_CLOSE, 0, 0);
    }
  }
  // The Settings window (whose Sign out usually brought us here) belongs to
  // the signed-in session: hidden with the shells, not left over the Login
  // page. Posted — this runs inside its own click handler. Its WM_CLOSE
  // hides it; reopening after the sign-in is instant.
  if (const HWND settings = PhiSettingsWindow::Handle()) {
    ::PostMessageW(settings, WM_CLOSE, 0, 0);
  }
  // The session's other auxiliary windows — the Mac's closeNonBrowserWindows,
  // which takes every non-browser window down before the login window
  // shows, prompts and all (the sign-out is confirmed already). Kiosks
  // close through their own WM_CLOSE, which asks the framework to close
  // the browser (OnBrowserWindowClosing drops the window; a kiosk whose
  // browser is gone is gone with it). Feedback and URL rules skip their
  // discard prompts. Peek panels and the floating sidebar went with their
  // hidden shells.
  for (PhiKioskWindow* kiosk : registry_.Kiosks()) {
    if (const HWND hwnd = kiosk->hwnd()) {
      ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
  }
  PhiFeedbackWindow::CloseForSignOut();
  PhiUrlRulesWindow::CloseForSignOut();
  PhiCreateSpaceWindow::CloseForSignOut();
  PhiSyncSetupWindow::CloseForAccountChange();  // Usually gone already.
  if (PhiImportWindow* import = PhiImportWindow::Current()) {
    ::PostMessageW(import->hwnd(), WM_CLOSE, 0, 0);
  }
  PhiMigrationWindow::CloseForAccountChange();
  OpenOnboarding(PhiOnboardingWindow::Page::kLogin);
}

void PhiCoordinator::OpenOnboarding(PhiOnboardingWindow::Page page) {
  if (onboarding_) {
    onboarding_->ShowPage(page);
    ::SetForegroundWindow(onboarding_->hwnd());
    return;
  }
  onboarding_ =
      std::make_unique<PhiOnboardingWindow>(this, &preferences_, &account_);
  onboarding_->SetNavigator([this](BrowserId browser, const std::string& url) {
    if (framework_ && browser.valid()) {
      framework_->OpenTab(browser, url.c_str());
    }
  });
  if (!onboarding_->Open(page)) {
    onboarding_.reset();
    return;
  }
  if (onboarding_browser_.valid()) {
    // A browser from an earlier opening is still alive: nothing to attach
    // (it went back to the desktop when that window closed) — ask anew.
    if (framework_) {
      framework_->CloseBrowserWindow(onboarding_browser_.value);
    }
    onboarding_browser_ = BrowserId();
  }
}

void PhiCoordinator::CloseOnboarding() {
  if (!onboarding_) {
    return;
  }
  onboarding_->DetachBrowser();
  const HWND hwnd = onboarding_->hwnd();
  if (hwnd) {
    ::DestroyWindow(hwnd);
  }
  onboarding_.reset();
  if (onboarding_browser_.valid() && framework_) {
    // Only ever after GrantAccess showed a shell (or on quit): with no
    // other browser alive this would be the last one and Chromium would
    // start shutting down.
    framework_->CloseBrowserWindow(onboarding_browser_.value);
    onboarding_browser_ = BrowserId();
  }
}

void PhiCoordinator::RequestOnboardingBrowser() {
  if (onboarding_browser_.valid() || onboarding_browser_pending_ ||
      !framework_) {
    return;
  }
  PendingCreation pending;
  pending.onboarding = true;
  onboarding_browser_pending_ =
      // kSpace (kUser needs a source window to take the profile from, and
      // there is none behind the gate) and OFF THE RECORD: the framework
      // answers with a window in its Incognito Space OTR profile, so the
      // tenant's session cookie never reaches a browsing profile and goes
      // when that OTR profile's last window closes (this one, unless an
      // Incognito Space is open). The pending marker, not the kind or the
      // incognito bit, decides the hosting.
      RequestCreation(phi_framework::WindowKind::kSpace, "Default",
                      /*incognito=*/true, BrowserId(), std::move(pending))
          .valid();
}

void PhiCoordinator::DeferGuestWriterHandoff(const std::string& subject) {
  // Keep the existing guest binding until normal shutdown drains the
  // archive, restore and DB writers. Startup rechecks the persisted session.
  if (subject.empty() || guest_transfer_notice_subject_==subject) return;
  preferences_.SetGuestModeEnabled(true);
  FlushDirtyStores();
  auto next=data_core::DiscoverSignedInUpgrade(user_data_dir_);
  if (dirty_stores_ || !account_defaults_.Flush() || !next ||
      next->request.account_storage_id!=subject) {
    ShowGuestTransferBlocked();
    return;
  }
  guest_transfer_notice_subject_=subject;
  data_core::Trace("guest writer deferred");
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  if(!data_core::TracePath().empty() && GetFileAttributesW((user_data_dir_+L"\\writer-witness").c_str())!=INVALID_FILE_ATTRIBUTES)return;
#endif
  if (::MessageBoxW(nullptr,L"Close Phi Browser now to finish importing Guest data the next time you open it? Your Guest data will be kept.",
        L"Phi Browser",MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION)==IDYES)
    RequestQuit();
}

void PhiCoordinator::ReconcileAccessAfterAuth() {
  const PhiAuth& auth = account_.auth();
  if (auth.signing_in() || !auth.signed_in() || auth.reauth_required()) {
    return;
  }
  if (access_ != Access::kGuest) {
    return;  // Signed in already, or the onboarding window is driving.
  }
  if (GuestTransferBlocked(true, core_ui_.store().route() == data_core::BrowserStore::Route::kLegacy)) {
    if (guest_transfer_notice_subject_ != auth.user().sub) {
      guest_transfer_notice_subject_ = auth.user().sub;
      ShowGuestTransferBlocked();
    }
    return;
  }
  // A sign-in from Guest Mode (Settings ▸ You): a finished account is in
  // at once; a new one runs its remaining onboarding over the browser.
  const std::string& sub = auth.user().sub;
  int phase = preferences_.OnboardingPhase(sub);
  if (phase >= 6) {
    if(data_core::GuestWriterActive()){
      DeferGuestWriterHandoff(sub);
      return;
    }
    // The Mac's guest_mode_exited: the account is in, from Settings ▸ You.
    CaptureAnalytics(kAnalyticsModuleAccount, kEventGuestModeExited,
                     PhiGuestModeExitedProperties("account_setting"));
    // The Guest data moves into the account (the Mac's GuestDataMigration)
    // before the account's store opens.
    BeginGuestMigration(sub);
    preferences_.SetGuestModeEnabled(false);
    access_ = Access::kSignedIn;
    SyncDataAccountToAccess();
    FinishGuestMigration(sub);
    NotifySettingsObservers(PhiSettingsChange::kAccount);
    return;
  }
  if (phase == 0) {
    phase = 1;
    preferences_.SetOnboardingPhase(sub, phase);
  }
  if (!onboarding_) {
    OpenOnboarding(PhiOnboardingWindow::PageForPhase(phase));
  }
}

void PhiCoordinator::OnboardingSignIn() {
  account_.RequestSignIn();  // Lands in OpenHostedLogin below.
}

void PhiCoordinator::OpenHostedLogin(const std::string& url) {
  // Every sign-in — the gate's Login page, Settings ▸ You, the feedback
  // form, the test rig — rides in the onboarding window's embedded
  // off-the-record browser. Opened here when it is not up (a guest or a
  // reauthentication-required account signing in over the browser): a
  // STANDALONE sign-in, whose cancel or refusal dismisses the window rather
  // than falling back to the gate's Login page.
  if (!onboarding_) {
    OpenOnboarding(PhiOnboardingWindow::Page::kSigningIn);
    if (!onboarding_) {
      return;
    }
    onboarding_->SetStandaloneSignIn(true);
  } else if (onboarding_->page() != PhiOnboardingWindow::Page::kSigningIn) {
    onboarding_->ShowPage(PhiOnboardingWindow::Page::kSigningIn);
  }
  RequestOnboardingBrowser();
  onboarding_->NavigateEmbedded(url);
}

void PhiCoordinator::OnboardingCancelSignIn() {
  account_.RequestCancelSignIn();
}

void PhiCoordinator::OnboardingContinueAsGuest(bool share_metrics) {
  preferences_.SetAnalyticsEnabled(share_metrics);
  preferences_.SetGuestModeEnabled(true);
  // Guests get the Comfortable layout (the Mac's completeGuestOOBE).
  preferences_.RequestLayoutMode(PhiLayoutMode::kComfortable);
  // And open new tabs with the Omnibox (the Mac's 5196706b).
  SetNewTabBehavior(PhiNewTabBehavior::kOmnibox);
  GrantAccess(Access::kGuest);
}

bool PhiCoordinator::SetProfileCardStyle(
    const std::string& sub,
    const std::map<std::string, std::string>& style) {
  return preferences_.SetProfileCardStyle(sub, style);
}

void PhiCoordinator::OnboardingSetPhase(int phase) {
  const PhiAuth& auth = account_.auth();
  if (auth.signed_in()) {
    preferences_.SetOnboardingPhase(auth.user().sub, phase);
  }
}

bool PhiCoordinator::CanFinishOnboarding() {
  const PhiAuth& auth = account_.auth();
  const bool from_guest = (preferences_.GuestModeEnabled() || access_ == Access::kGuest) && auth.signed_in();
  if (GuestTransferBlocked(from_guest, core_ui_.store().route() == data_core::BrowserStore::Route::kLegacy)) {
    if (guest_transfer_notice_subject_ != auth.user().sub) {
      guest_transfer_notice_subject_ = auth.user().sub;
      ShowGuestTransferBlocked();
    }
    return false;
  }
  return true;
}

void PhiCoordinator::OnboardingFinished(bool share_metrics) {
  const PhiAuth& auth = account_.auth();
  const bool from_guest = preferences_.GuestModeEnabled() && auth.signed_in();
  if (!CanFinishOnboarding()) return;
  preferences_.SetAnalyticsEnabled(share_metrics);
  if (auth.signed_in()) {
    preferences_.SetOnboardingPhase(auth.user().sub, 6);
    if (preferences_.GuestModeEnabled()) {
      // A guest who signed in from Settings ▸ You and finished the rest of
      // the onboarding over the browser: the Mac's guest_mode_exited.
      CaptureAnalytics(kAnalyticsModuleAccount, kEventGuestModeExited,
                       PhiGuestModeExitedProperties("account_setting"));
    }
  }
  if(from_guest && data_core::GuestWriterActive()){
    DeferGuestWriterHandoff(auth.user().sub);
    return;
  }
  if (from_guest) {
    BeginGuestMigration(auth.user().sub);
  }
  preferences_.SetGuestModeEnabled(false);
  GrantAccess(auth.signed_in() ? Access::kSignedIn : Access::kGuest);
  if (from_guest) {
    FinishGuestMigration(auth.user().sub);
  }
}

void PhiCoordinator::OnboardingClosed() {
  if (CanUseBrowser()) {
    // Onboarding over a usable browser: just dismissed. A sign-in still
    // pending loses its browser with the window, so it is abandoned here
    // (the Settings pane's "finish signing in" note would otherwise stay).
    if (account_.auth().signing_in()) {
      account_.RequestCancelSignIn();
    }
    CloseOnboarding();
    return;
  }
  // Behind the gate the window IS the app: closing it quits. Every browser
  // goes, the onboarding one last; Chromium exits with its last Browser.
  LOG(INFO) << "[PhiClient] onboarding closed behind the gate; quitting";
  if (onboarding_) {
    onboarding_->DetachBrowser();
  }
  if (framework_) {
    for (const BrowserId browser : window_model_.Browsers()) {
      if (browser != onboarding_browser_) {
        framework_->CloseBrowserWindow(browser.value);
      }
    }
    if (onboarding_browser_.valid()) {
      framework_->CloseBrowserWindow(onboarding_browser_.value);
      onboarding_browser_ = BrowserId();
    }
  }
}

void PhiCoordinator::OnboardingFocusBrowser(BrowserId browser) {
  if (framework_ && browser.valid()) {
    framework_->FocusBrowserWindow(browser.value);
  }
}

void PhiCoordinator::OnboardingOpenLink(const std::string& url) {
  ::ShellExecuteW(nullptr, L"open", base::UTF8ToWide(url).c_str(), nullptr,
                  nullptr, SW_SHOWNORMAL);
}

void PhiCoordinator::OpenUrlInFirstUserSlot(const std::string& url) {
  if (const SlotId slot = registry_.FirstUserSlot(); slot.valid()) {
    RequestOpen(slot.value, url);
  }
}

std::string PhiCoordinator::SyncSummaryPhaseName() const {
  if (!sync_keys_) {
    return sync::SummaryPhaseName(sync::SummaryPhase::kNotStarted);
  }
  const PhiSyncKeyService::Snapshot& snap = sync_keys_->snapshot();
  const PhiProfileService::SyncStatusRows status =
      profile_service_->SyncStatus(snap.NativeContext());
  return sync::SummaryPhaseName(
      sync::ReduceStatus(snap.paired, status.required, status.contexts).phase);
}

void PhiCoordinator::NoteAccountChanged() {
  if (!account_.auth().signed_in()) guest_transfer_notice_subject_.clear();
  NotifySettingsObservers(PhiSettingsChange::kAccount);
  // The sidebar's profile button reads the account at paint time: every
  // shell's bottom bar recomposes, so a late avatar fetch reaches it.
  for (PhiShellWindow* controller : registry_.Controllers()) {
    controller->InvalidateBottomBar();
    controller->NoteSignInChanged();
  }
  if (onboarding_) {
    onboarding_->OnAccountChanged();
  }
  ReconcileAccessAfterAuth();
  if (core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy &&
      access_==Access::kSignedIn && !account_.auth().signing_in())
    SyncDataAccountToAccess();
  // Chromium sync re-reads the account, and the token a refresh brought.
  SyncChromiumAccount();
  chromium_sync_.NotifyAuthChanged();
}

void PhiCoordinator::SyncChromiumAccount() {
  const PhiAuth& auth = account_.auth();
  if (access_ == Access::kGuest || !auth.signed_in()) {
    chromium_sync_.SetAccount(PhiChromiumSync::AccountState::kSignedOut,
                              std::string(), std::string());
  } else {
    // Reauthentication keeps the identity; the token is what it withholds.
    chromium_sync_.SetAccount(PhiChromiumSync::AccountState::kSignedIn,
                              auth.user().sub, auth.user().email);
  }
  UpdateSyncKeyService();
}

void PhiCoordinator::UpdateSyncKeyService() {
  ::KillTimer(msg_hwnd_, kSyncWriterRetryTimer);
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy){
    // Retired legacy workers keep their identity lease until their bounded
    // requests drain; a core mount must wait for that real join separately.
    if(sync_keys_){PhiSyncSetupWindow::CloseForAccountChange();sync_keys_.reset();}
    return;
  }
  const PhiAuth& auth = account_.auth();
  // The key layer belongs to a finished sign-in (the Mac builds it on
  // loginCompleted); Guest Mode and a pending onboarding have none.
  const std::string subject =
      access_ == Access::kSignedIn && auth.signed_in() ? auth.user().sub
                                                       : std::string();
  if (sync_keys_ && sync_keys_->subject() == subject) {
    return;
  }
  if (sync_keys_) {
    // Retire first: nothing of the previous account's may reach Chromium or
    // the next account's files. Its setup window goes with it.
    PhiSyncSetupWindow::CloseForAccountChange();
    sync_keys_.reset();
    sync_launch_metrics_.Load(user_data_dir_);
    sync_launch_metrics_.ResetForAccountChange();
    chromium_sync_.ClearProfileKeys();
    sync_profile_ids_.clear();
    space_manager_->SetSyncHiddenSpaces({});
  }
  if (subject.empty() || user_data_dir_.empty()) {
    return;
  }
  const std::wstring account_dir = PhiEnsureAccountDir(user_data_dir_, subject);
  if (account_dir.empty()) {
    return;
  }
  // Phi native sync's state (docs/user-data-parity.md S5): the marker beside
  // the account's data, the engine cursor outside it (logical time must not
  // roll back with a restored folder).
  PhiSyncKeyService::NativeSyncConfig native;
  sync_launch_metrics_.Load(user_data_dir_);
  native.launch_metrics = &sync_launch_metrics_;
  native.marker_path = account_dir + L"\\sync\\marker.json";
  native.state_path = user_data_dir_ + L"\\Phi\\syncstate\\" +
                      base::UTF8ToWide(PhiAccountDirName(subject)) + L".json";
  // Create resolves the sidecar path only after acquiring both writer leases.
  native.build_identity = std::string("windows/") + PHI_WIN_VERSION_FULL_STRING;
  native.make_settings =
      [this, subject](
          std::function<bool(const std::function<void()>&)> run_on_ui,
          PhiSyncSidecarFile* held,
          std::function<std::optional<std::string>(const std::string&)>
              space_lookup) {
        PhiSyncSettingsHooks hooks;
        hooks.set_pin_scope = [this, subject](const std::string& scope_name) {
          store::PinScope scope = store::PinScope::kProfile;
          if (data_account_ == subject &&
              store::PinScopeFromName(scope_name, &scope) &&
              scope != tab_store_.pin_scope()) {
            SetPinScope(scope);
          }
        };
        hooks.space_lookup = std::move(space_lookup);
        hooks.apply_default_space = [this, subject](const std::string& space_id) {
          if (data_account_ == subject) {
            space_manager_->ApplyAccountDefaultSpace(space_id);
          }
        };
        return PhiSyncableSettings(&preferences_, std::move(run_on_ui), held,
                                   std::move(hooks));
      };
  native.default_space_id = [this] { return space_manager_->DefaultSpaceId(); };
  native.create_profile =
      [this](const std::string& display_name,
             std::function<void(const std::string&)> done) {
        sync_profile_creations_[display_name].push_back(std::move(done));
        PendingProfile pending;
        pending.display_name = display_name;
        pending.then = PendingProfile::Then::kSyncPairing;
        RequestProfile(std::move(pending));
      };
  native.chromium_invalidation = [this, subject](
                                     const std::string& uuid,
                                     const std::vector<int>& types,
                                     const std::string& excluding) {
    chromium_sync_.Invalidate(subject, uuid, types, excluding);
  };
  space_manager_->set_on_default_role_moved([this](const std::string& space_id) {
    if (sync_keys_) {
      sync_keys_->NoteDefaultSpaceHandOff(space_id);
    }
  });
  // The Space kind: this account's Space list, flushed so the store holds
  // the user's latest edits, and only while this account's data is open.
  native.space_table_path = account_dir + L"\\sync\\spaces.json";
  native.spaces = [this, subject]() -> PhiSpaceManager* {
    if (data_account_ != subject || !local_store_.is_open()) {
      return nullptr;
    }
    FlushDirtyStores();
    return space_manager_.get();
  };
  // This account's data is the one meant to be open, yet its store is not
  // (failed, or needs a newer Phi): persistent, unlike an account switch.
  native.space_store_unavailable = [this, subject] {
    return data_account_ == subject && !local_store_.is_open();
  };
  native.known_profiles = [this] {
    std::set<std::string> ids = {store::kDefaultProfileId};
    for (const keys::LocalProfile& local : SyncLocalProfiles()) {
      ids.insert(local.profile_id);
    }
    return ids;
  };
  native.set_hidden_spaces = [this, subject](std::set<std::string> hidden) {
    if (data_account_ == subject) {
      space_manager_->SetSyncHiddenSpaces(hidden);
    }
  };
  // Bookmarks and pins: the open account's store; a landing repaints.
  native.bookmarks_table_path = account_dir + L"\\sync\\bookmarks-cursors.json";
  native.pins_table_path = account_dir + L"\\sync\\pins-cursors.json";
  native.rules_table_path = account_dir + L"\\sync\\urlrules-cursors.json";
  native.owned.store = [this, subject]() -> store::LocalStore* {
    return data_account_ == subject && local_store_.is_open() ? &local_store_
                                                              : nullptr;
  };
  native.owned.applying = [this](bool applying) {
    owned_sync_applying_ = applying;
  };
  native.owned.landed = [this] {
    UnbindTabsOfMissingRows();
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  };
  native.owned.flush_rules = [this] { FlushDirtyStores(); };
  native.owned.rules_landed = [this] {
    // The Space model mirrors the rules and Save diffs against the store.
    space_manager_->ReloadUrlRulesFromStore();
    SchedulePushRoutingTable();
    NotifySettingsObservers(PhiSettingsChange::kSpaces);
  };
  // The user's own row edits start a round (not sync's landings).
  local_store_.set_on_rows_changed([this] {
    if (sync_keys_ && !owned_sync_applying_) {
      sync_keys_->NoteLocalOwnedChanged();
    }
  });
  sync_keys_ = PhiSyncKeyService::Create(
      user_data_dir_, account_dir, subject, account_.auth_for_sync_keys(),
      [this] { return SyncLocalProfiles(); }, [this] { OnSyncKeysChanged(); },
      std::move(native));
  if (!sync_keys_) {
    // A retiring worker may still be draining a request. Stay off until its
    // lease is released; a migration reservation continues to refuse retries.
    ::SetTimer(msg_hwnd_, kSyncWriterRetryTimer, 1000, nullptr);
    return;
  }
  for (const keys::LocalProfile& local : SyncLocalProfiles()) {
    sync_profile_ids_.insert(local.profile_id);
  }
  sync_keys_->SilentUnlockAndResolve();
}

void PhiCoordinator::OnSyncKeysChanged() {
  if (!sync_keys_) {
    return;
  }
  std::map<std::string, PhiChromiumSync::ProfileKey> exposed;
  for (const auto& [profile_id, key] : sync_keys_->snapshot().exposed) {
    exposed[profile_id] = PhiChromiumSync::ProfileKey{key.uuid, key.passphrase};
  }
  chromium_sync_.ReplaceProfileKeys(exposed);
  sync_launch_metrics_.RecordPaired(sync_keys_->snapshot().paired);
  NotifySettingsObservers(PhiSettingsChange::kAccount);
}

PhiSyncKeyService* PhiCoordinator::SyncKeys() {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return nullptr;
  return sync_keys_.get();
}

void PhiCoordinator::RequestSyncSetup(HWND anchor) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return;
  PhiSyncSetupWindow::Open(this, anchor);
}

void PhiCoordinator::SyncSetupCreateProfile(const std::string& display_name) {
  PendingProfile pending;
  pending.display_name = display_name;
  pending.then = PendingProfile::Then::kSyncPairing;
  RequestProfile(std::move(pending));
}

bool PhiCoordinator::SyncProfileNameExists(const std::string& display_name) {
  for (const keys::LocalProfile& local : SyncLocalProfiles()) {
    if (local.display_name == display_name) {
      return true;
    }
  }
  return false;
}

void PhiCoordinator::SyncSetupClosed() {
  NotifySettingsObservers(PhiSettingsChange::kAccount);
}

void PhiCoordinator::SyncPairingProfileCreated(const std::string& display_name,
                                               const std::string& profile_id) {
  const auto waiting = sync_profile_creations_.find(display_name);
  if (waiting != sync_profile_creations_.end() && !waiting->second.empty()) {
    // Sync's own request (an account profile this PC lacked).
    std::function<void(const std::string&)> done = std::move(waiting->second.front());
    waiting->second.erase(waiting->second.begin());
    if (waiting->second.empty()) {
      sync_profile_creations_.erase(waiting);
    }
    done(profile_id);
    return;
  }
  PhiSyncSetupWindow::NoteProfileCreated(display_name, profile_id);
}

bool PhiCoordinator::RunCoreNativeEffect(const std::string& account,
    const std::string& store, const data_core::host::Effect& effect,
    std::shared_ptr<void> writer_fence,
    std::function<void(data_core::host::EffectCompletion)> done) {
  if (!msg_hwnd_ || ::GetWindowThreadProcessId(msg_hwnd_, nullptr) != ::GetCurrentThreadId() ||
      !framework_ || account != data_account_ || !writer_fence || !done ||
      core_native_pending_.size() >= 128 || next_core_native_request_ == UINT64_MAX) return false;
  // Repeat the platform name check at dispatch. Agent/device-only profiles
  // never enter this account's native mutation lane.
  const auto* create = std::get_if<data_core::host::Effect::kCreateProfile>(&effect.kind);
  const auto* rename = std::get_if<data_core::host::Effect::kRenameProfile>(&effect.kind);
  const bool lookup = create ? create->lookup : rename ? rename->lookup : true;
  if (!lookup) {
    data_core::host::Effect check;
    check.token = effect.token;
    auto& names = check.kind.emplace<data_core::host::Effect::kCheckProfileNames>();
    names.candidates = {create ? create->name : rename->name};
    if (rename) names.excluding = rename->profile;
    auto checked = ReadCoreNativeEffect(account, check);
    const auto* response = std::get_if<data_core::host::EffectCompletion::kProfileNames>(&checked.result);
    const auto* rows = response ? std::get_if<data_core::host::ProfileNamesChecked::kChecked>(&response->kind) : nullptr;
    if (!rows || (create && !rows->refused.empty())) return false;
    if (rename) {
      bool found = false;
      for (const auto& profile : rows->profiles) {
        if (profile.id == rename->profile) { found = !profile.device_only; break; }
      }
      if (!found) return false;
    }
  }
  auto request = data_core::NativeProfileRequest(effect, account, store);
  if (!request) return false;
  const auto id = ++next_core_native_request_;
  core_native_pending_.emplace(id, CoreNativePending{
      account, effect,
      std::make_shared<data_core::RetirementBarrier::NativeOperation>(
          core_retirement_barrier_, std::move(writer_fence)),
      std::move(done)});
  framework_->CoreProfileOperation(id, request->c_str());
  return true;
}

void PhiCoordinator::OnCoreProfileOperation(uint64_t id, const char* json) {
  auto found = core_native_pending_.find(id);
  if (found == core_native_pending_.end()) return;
  auto pending = std::move(found->second);
  core_native_pending_.erase(found);
  auto answer = pending.account == data_account_ && json
      ? data_core::NativeProfileAnswer(pending.effect, json)
      : data_core::DeclinedEffect(pending.effect);
  if (auto* observed = std::get_if<data_core::host::EffectCompletion::kProfileObserved>(&answer.result)) {
    if (auto* present = std::get_if<data_core::host::ProfileObserved::kPresent>(&observed->kind)) {
      present->importing = import_run_.has_value() || ArcMigrationRunning();
      // Conservatively hold deletion while any agent activity exists; the
      // native identity observation must never silently clear these blockers.
      present->agent = !agent_manager_.spaces().empty() || !agent_manager_.shadows().empty() ||
          preferences_.IsAgentProfile(present->profile, ProfileDisplayName(present->profile));
    }
  }
  pending.done(std::move(answer));
  // pending.writer_fence releases after the reply has been delivered.
}

data_core::host::EffectCompletion PhiCoordinator::ReadCoreNativeEffect(
    const std::string& account, const data_core::host::Effect& effect) const {
  if (!msg_hwnd_ || ::GetWindowThreadProcessId(msg_hwnd_, nullptr) != ::GetCurrentThreadId() ||
      !framework_ || account.empty() || account != data_account_) {
    return data_core::DeclinedEffect(effect);
  }
  const auto parsed = base::JSONReader::Read(framework_->ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_list()) return data_core::DeclinedEffect(effect);
  std::vector<data_core::host::NativeProfile> profiles;
  for (const auto& value : parsed->GetList()) {
    const auto* row = value.GetIfDict();
    const auto* id = row ? row->FindString("id") : nullptr;
    const auto* name = row ? row->FindString("name") : nullptr;
    if (!id || !name) return data_core::DeclinedEffect(effect);
    profiles.push_back({*id, *name, preferences_.IsAgentProfile(*id, *name)});
  }
  return data_core::NativeProfileQuery(effect, profiles, PhiPreferences::kAgentProfileName);
}

std::vector<keys::LocalProfile> PhiCoordinator::SyncLocalProfiles() {
  std::vector<keys::LocalProfile> out;
  if (!framework_) {
    return out;
  }
  // phi::ListProfiles already leaves out the reserved (Phi Chat) profile;
  // agent-only profiles are left out here — they are never synced.
  std::optional<base::Value> list = base::JSONReader::Read(
      framework_->ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!list || !list->is_list()) {
    return out;
  }
  for (const base::Value& entry : list->GetList()) {
    const base::DictValue* d = entry.GetIfDict();
    const std::string* id = d ? d->FindString("id") : nullptr;
    const std::string* name = d ? d->FindString("name") : nullptr;
    if (id && !id->empty() &&
        !preferences_.IsAgentProfile(*id, name ? *name : std::string())) {
      // Chromium's "Default" basename is this device's Default profile
      // (the Mac's LocalStore.defaultProfileId): the one that registers as
      // the account default and pairs only with one.
      out.push_back(keys::LocalProfile{*id, name ? *name : std::string(),
                                       *id == "Default"});
    }
  }
  return out;
}

void PhiCoordinator::RequestDefaultBrowser() {
  if (framework_) {
    framework_->RequestDefaultBrowser();
  }
}

PhiLayoutMode PhiCoordinator::LayoutMode() const {
  return preferences_.LayoutMode();
}

void PhiCoordinator::RequestLayoutMode(PhiLayoutMode mode) {
  preferences_.RequestLayoutMode(mode);
}

std::vector<PhiSpaceView> PhiCoordinator::Spaces() const {
  return space_manager_->Spaces();
}

std::vector<PhiAgentPipView> PhiCoordinator::AgentSpaces(
    int64_t slot) const {
  return agent_manager_.Pips(slot);
}

void PhiCoordinator::RequestWatchAgentSpace(const std::string& task_id,
                                            int64_t watcher_slot) {
  agent_manager_.RequestWatch(task_id, watcher_slot);
}

void PhiCoordinator::RequestLeaveWatchedAgentSpace(
    const std::string& space_id) {
  // Slot-hosted: the swap back IS the leave (EndWatch runs it, to the
  // Space the user picked). Fallback: the watcher comes back first, then
  // shows the Space the user picked (attached already, or requested cold).
  const bool hosting = agent_manager_.hosting();
  const int64_t slot = agent_manager_.EndWatch(/*park_agent=*/true, space_id);
  if (hosting || slot == 0 || space_id.empty()) {
    return;
  }
  // The Space the window already shows needs no swap — running one
  // anyway re-slid the band over a page that never changed (part of the
  // "whole window blinked" on the way back from an agent Space).
  if (PhiShellWindow* shell = ControllerForSlot(slot);
      shell && shell->active_space() == space_id) {
    return;
  }
  bool pending = false;
  bool cold = false;
  SwitchSlotToSpace(SlotId(slot), space_id, &pending, &cold);
}

void PhiCoordinator::RequestAgentTakeControl(const std::string& task_id) {
  agent_manager_.RequestTakeControl(task_id);
}

void PhiCoordinator::RequestAgentHandBack(const std::string& task_id) {
  agent_manager_.RequestHandBack(task_id);
}

void PhiCoordinator::RequestAgentFinish(const std::string& task_id) {
  agent_manager_.RequestFinish(task_id);
}

PhiShellWindow* PhiCoordinator::ControllerForAgentWindow(
    BrowserId window_id) {
  return registry_.Resolve(window_id.value);
}

PhiShellWindow* PhiCoordinator::ControllerForSlot(int64_t slot) {
  return registry_.Resolve(slot);
}

PhiShellWindow* PhiCoordinator::SlotHostingAgentTask(
    const std::string& task_id) {
  // A browser sits in one frame, so at most one shell answers. Agent
  // shells never host (a watch asked from one is remapped to its
  // watcher); incognito windows have no strip to ask from but are walked
  // for the same reason the handoff prompt may anchor on one.
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (!controller->is_agent() && controller->HoldsAgentTask(task_id)) {
      return controller;
    }
  }
  return nullptr;
}

void PhiCoordinator::RebindAgentBrowser(BrowserId browser, int64_t slot) {
  if (slot != 0) {
    registry_.Bind(browser, SlotId(slot));
    return;
  }
  const SlotId own = SlotId::OpenedBy(browser);
  if (registry_.Get(own)) {
    registry_.Bind(browser, own);
  } else {
    registry_.Unbind(browser);
  }
}

void PhiCoordinator::OnAgentBrowserReturned(const std::string& task_id,
                                            HWND child) {
  agent_manager_.OnAgentBrowserReturned(task_id, child);
}

void PhiCoordinator::ShowAgentHandoffPrompt(const std::string& task_id,
                                            const std::string& message) {
  PhiAgentHandoffPrompt::Show(FirstUserController(), task_id, message, this);
}

void PhiCoordinator::DismissAgentHandoffPrompt(const std::string& task_id) {
  PhiAgentHandoffPrompt::DismissFor(task_id);
}

void PhiCoordinator::AgentRunStateChanged() {
  if (msg_hwnd_) {
    ::PostMessageW(msg_hwnd_, WM_PHI_AUTOVIEW, 0, 0);
  }
}

void PhiCoordinator::AutoViewReevaluate() {
  if (!preferences_.AgentAutoView() || !preferences_.AllowAgentControl()) {
    return;
  }
  PhiAgentSpaces& spaces = agent_manager_.spaces();
  const std::string watched = agent_manager_.watched_task();
  if (!watched.empty()) {
    if (const PhiAgentSpaces::Space* current = spaces.Find(watched)) {
      // Watching a running agent, or holding control of one — stay put.
      if (current->status == "running" ||
          current->ownership == PhiAgentSpaces::Ownership::kUser) {
        return;
      }
    }
  }
  const PhiAgentSpaces::Space* next = nullptr;
  for (const auto& [task_id, space] : spaces.entries()) {
    if (space.status == "running" &&
        space.ownership == PhiAgentSpaces::Ownership::kAgent &&
        space.window_id.valid() && (!next || space.number < next->number)) {
      next = &space;
    }
  }
  if (!next || next->task_id == watched) {
    return;
  }
  LOG(INFO) << "[PhiAgent] autoview: surfacing running task "
            << next->task_id;
  PhiShellWindow* watcher = FirstUserController();
  agent_manager_.RequestWatch(next->task_id,
                              watcher ? watcher->slot().value : 0);
}

PhiShellWindow* PhiCoordinator::FirstUserController() {
  // A regular window: an incognito one has no Spaces to switch, watch an
  // agent in, or present a hand-over over.
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    if (controller->shell_hwnd()) {
      return controller;
    }
  }
  return nullptr;
}

void PhiCoordinator::InvalidateUserSlots() {
  registry_.InvalidateUserSlots();
}

void PhiCoordinator::InvalidateAll() {
  registry_.InvalidateAll();
}

void PhiCoordinator::BroadcastControlEvent(const std::string& type,
                                           const std::string& payload_json) {
  control_server_.BroadcastEvent(type, payload_json);
}

void PhiCoordinator::CompleteAgentReply(int reply_id, std::string json) {
  dispatcher().CompletePendingReply(reply_id, std::move(json));
}

// The keep-alive sweep: the agent Spaces and shadows are the manager's, the
// creations in flight are the registry's and the profile service's. The
// framework has no failure callback for either creation, so the deadline is
// the only way a waiting verb learns its window (or profile) is not coming.
void PhiCoordinator::SweepAgentSpaces() {
  const uint64_t now_ms = ::GetTickCount64();
  agent_manager_.Sweep(now_ms);
  for (const PendingCreation& lost : registry_.ExpirePending(now_ms)) {
    LOG(ERROR) << "[PhiClient] window request timed out (kind "
               << static_cast<int>(lost.kind) << ", profile '"
               << lost.profile_id << "', space '" << lost.space_id
               << "', task '" << lost.task_id << "')";
    if (lost.pending_reply_id) {
      dispatcher().CompletePendingReply(lost.pending_reply_id,
                                        kCreateTimeoutReply);
    }
  }
  profile_service_->ExpirePending(now_ms, kCreateTimeoutReply);
  UpdateSweepTimer();
}

void PhiCoordinator::RequestNewWindow(int64_t slot) {
  // Same request the agentSpace.newWindow verb makes: a kUser window whose
  // source is the LIVE browser the slot shows.
  const SlotId source = SlotId{slot};
  const BrowserId browser = ResolveBrowser(source);
  if (!browser.valid()) {
    OpenDefaultShellIfNoUserWindow("New Window from a slot with no browser");
    return;
  }
  PendingCreation pending;
  pending.kind = phi_framework::WindowKind::kUser;
  RequestCreation(phi_framework::WindowKind::kUser, std::string(),
                  /*incognito=*/false, browser, std::move(pending));
}

void PhiCoordinator::RequestSwitchSpace(int64_t slot,
                                        const std::string& space_id) {
  base::DictValue payload;
  payload.Set("windowId", static_cast<double>(slot));
  payload.Set("spaceId", space_id);
  std::string json;
  base::JSONWriter::Write(payload, &json);
  dispatcher().ExecuteControlOnUi(
      "agentSpace.spaces.switch", json,
      PhiControlDispatcher::ControlCaller::kInternal);
}

void PhiCoordinator::RequestCreateSpace(int64_t slot, bool new_profile) {
  // Same profile as the slot's current Space unless a new one was asked for.
  std::string profile_id = "Default";
  if (PhiShellWindow* controller = registry_.Resolve(slot)) {
    if (const Space* s = space_manager_->Find(controller->active_space())) {
      profile_id = s->profile_id;
    }
  }
  if (new_profile && framework_) {
    // Profile creation is asynchronous and the basename is only known once
    // OnProfileCreated reports it; the Space (bound to that profile —
    // bindings are immutable, so it must not be created against the wrong
    // one first) follows there.
    PendingProfile pending;
    pending.display_name =
        "Phi Space " + std::to_string(space_manager_->next_space_id());
    pending.slot = SlotId{slot};
    pending.then = PendingProfile::Then::kOpenSpace;
    RequestProfile(std::move(pending));
    return;
  }
  base::DictValue payload;
  payload.Set("name",
              "Space " + std::to_string(space_manager_->next_space_id()));
  payload.Set("profileId", profile_id);
  std::string json;
  base::JSONWriter::Write(payload, &json);
  const std::string created = dispatcher().ExecuteControlOnUi(
      "agentSpace.spaces.create", json,
      PhiControlDispatcher::ControlCaller::kInternal);
  std::optional<base::DictValue> r =
      base::JSONReader::ReadDict(created, base::JSON_PARSE_RFC);
  if (r) {
    if (const std::string* id = r->FindString("id")) {
      RequestSwitchSpace(slot, *id);
    }
  }
}

void PhiCoordinator::RequestNewIncognitoSpace(int64_t slot) {
  // The Mac's openNewIncognitoSpace: the Space joins the asking window's
  // strip and that window switches to it. An incognito window or an agent
  // shell has no strip: the first user window takes it instead.
  // (No analytics event: the Mac fires none for it.)
  PhiShellWindow* asking = registry_.Resolve(slot);
  PhiShellWindow* shell = asking;
  if (!shell || shell->is_agent() || shell->is_incognito()) {
    shell = FirstUserController();
  }
  const std::string id = space_manager_->CreateIncognitoSpace();
  if (shell) {
    RequestSwitchSpace(shell->slot().value, id);
    if (shell != asking) {
      shell->BringToFront();
    }
    return;
  }
  // No user window: its browser comes up in a shell of its own
  // (AdoptCreatedWindow hosts a slot-less incognito Space browser so).
  PendingCreation pending;
  pending.space_id = id;
  RequestCreation(phi_framework::WindowKind::kSpace, "Default",
                  /*incognito=*/true, BrowserId(), std::move(pending));
}

void PhiCoordinator::RequestCloseIncognitoSpace(
    const std::string& requested_space) {
  // A copy: a caller's reference may be a shell's active_space(), which the
  // switch-away below rewrites — the retire would then take the REGULAR
  // Space's browser and leave the Incognito Space standing.
  const std::string space_id = requested_space;
  if (!model::IsIncognitoSpaceId(space_id) ||
      !space_manager_->Find(space_id)) {
    return;
  }
  // The Mac's closeIncognitoSpace: every slot showing it moves to its last
  // regular Space (else the default) first, so no window is left blank;
  // then its browsers go — a slot with nothing else keeps its browser
  // until the replacement attaches (PhiSpaceBrowsers::NeedsReplacement) —
  // and the entry with them. When the last one is closed the framework
  // tears the shared off-the-record session down with its last browser.
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->is_agent() || controller->active_space() != space_id) {
      continue;
    }
    std::string back = controller->last_regular_space();
    if (back.empty() || !space_manager_->Find(back)) {
      back = DefaultSpaceId();
    }
    SurfaceSpaceInSlot(controller->slot(), back, nullptr);
  }
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (!controller->is_agent() && controller->HasSpace(space_id)) {
      controller->RetireSpaceBrowser(space_id);
    }
  }
  space_manager_->RemoveIncognitoSpace(space_id);
  PushSpaceMenu();
}

void PhiCoordinator::RequestCreateProfileForSpaceForm(int64_t slot,
                                                      const std::string& name) {
  if (name.empty()) {
    return;
  }
  // Same asynchronous flow as "New Space with New Profile" — except the
  // form gets the id (OnProfileCreated) instead of a ready-made Space.
  PendingProfile pending;
  pending.display_name = name;
  pending.slot = SlotId{slot};
  pending.then = PendingProfile::Then::kFillForm;
  RequestProfile(std::move(pending));
}

bool PhiCoordinator::RequestCreateSpaceWithOptions(
    int64_t slot,
    const PhiNewSpaceSpec& spec,
    const char* surface) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return QueueCoreSpaceWithOptions(slot,spec,true);
  return !CreateSpaceWithOptions(slot, spec, surface, /*activate=*/true).empty();
}

bool PhiCoordinator::RequestCreateSpaceInBackground(
    int64_t slot,
    const PhiNewSpaceSpec& spec,
    const char* surface) {
  // The Library's inline card: the new Space takes its place after the
  // window's current one and is not presented (the Mac's .library style).
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return QueueCoreSpaceWithOptions(slot,spec,false);
  return !CreateSpaceWithOptions(slot, spec, surface, /*activate=*/false).empty();
}

bool PhiCoordinator::QueueCoreSpaceWithOptions(int64_t slot,const PhiNewSpaceSpec& spec,bool activate){
    data_core::UiSession::SpacePlan plan;data_core::host::CreateSpace create;
    create.profile=spec.profile_id.empty()?"Default":spec.profile_id;create.name=spec.name.empty()?"Space "+std::to_string(spaces_model().spaces.size()+1):spec.name;
    create.icon_name=spec.icon;create.color_hex=spec.color_hex;create.root_title=store::kBookmarkRootTitle;
    if(!spec.after_space_id.empty())create.after=spec.after_space_id;plan.create=std::move(create);
    if(!spec.theme_id.empty()){
      if(spec.theme_id!=PhiThemeById(spec.theme_id).id)return false;
      data_core::host::SetSpaceTheme theme;theme.pinned=data_core::host::PinnedTheme{spec.theme_id,PhiThemeOverlayHex(spec.theme_id)};plan.theme=std::move(theme);
    }
    if(spec.saturation>=0){data_core::host::SetSpacePresentation p;p.value.emplace<data_core::host::SetSpacePresentation::kPureThemeSlider>(std::min(100,spec.saturation));plan.presentation.push_back(std::move(p));}
    if(spec.palette){
      data_core::host::SetSpacePresentation p;
      if(!space_manager_->BuildCorePalette(*spec.palette,&p))return false;
      plan.presentation.push_back(std::move(p));
    }
    return ApplyCoreSpacePlan(std::move(plan),0,slot,activate);
}

std::string PhiCoordinator::CreateSpaceWithOptions(int64_t slot,
                                                   const PhiNewSpaceSpec& spec,
                                                   const char* surface,
                                                   bool activate) {
  if(core_ui_.store().route()!=data_core::BrowserStore::Route::kLegacy)return {};
  // CreateSpacePanel.create: the Space through the one creation flow, then
  // its theme pinned (setTheme / setOverlaySaturation), then — when the
  // form's style presents it — activated in the window the form was in.
  base::DictValue payload;
  if (!spec.name.empty()) {
    payload.Set("name", spec.name);
  }
  payload.Set("profileId",
              spec.profile_id.empty() ? std::string("Default") : spec.profile_id);
  if (!spec.icon.empty()) {
    payload.Set("iconName", spec.icon);
  }
  if (!spec.color_hex.empty()) {
    payload.Set("colorHex", spec.color_hex);
  }
  // For space_created's `surface` only; an internal field the verb's
  // schema does not list, so the pipe never learns it.
  payload.Set("surface", surface);
  std::string json;
  base::JSONWriter::Write(payload, &json);
  const std::string created = dispatcher().ExecuteControlOnUi(
      "agentSpace.spaces.create", json,
      PhiControlDispatcher::ControlCaller::kInternal);
  std::optional<base::DictValue> r =
      base::JSONReader::ReadDict(created, base::JSON_PARSE_RFC);
  const std::string* id = r ? r->FindString("id") : nullptr;
  if (!id) {
    return {};
  }
  const std::string new_id = *id;
  if (!spec.theme_id.empty()) {
    space_manager_->PinSpaceTheme(new_id, spec.theme_id, spec.saturation);
  }
  // CreateSpacePanel.create: the draft palette is committed only after the
  // new Space exists, over the pin just written.
  if (spec.palette) {
    space_manager_->SetSpacePalette(new_id, *spec.palette);
  }
  // The Mac's afterSpaceId: the new Space lands right after the one the
  // form opened from rather than at the row's end — while that Space still
  // exists. Nothing else (sync, the verb) names one, so those keep
  // appending.
  if (!spec.after_space_id.empty()) {
    const auto& spaces = space_manager_->model().spaces;
    const auto source =
        std::find_if(spaces.begin(), spaces.end(), [&](const auto& space) {
          return space.id == spec.after_space_id;
        });
    if (source != spaces.end()) {
      space_manager_->ReorderSpace(
          new_id, static_cast<int>(source - spaces.begin()) + 1);
    }
  }
  if (activate) {
    RequestSwitchSpace(slot, new_id);
  } else {
    // Not presented: the strips and menus still learn of the new Space.
    registry_.InvalidateAll();
  }
  return new_id;
}

PhiShellWindow* PhiCoordinator::ControllerForSlot(SlotId slot) {
  // Wire windowIds may name a slot, a browser bound to one (what
  // spaces.list reports), or 0 for "the window": one resolver for all.
  return registry_.Resolve(slot.value);
}

BrowserId PhiCoordinator::ResolveBrowser(int64_t slot_or_browser) const {
  const BrowserId shown = ResolveBrowser(SlotId{slot_or_browser});
  return shown.valid() ? shown : BrowserId{slot_or_browser};
}

BrowserId PhiCoordinator::ResolveBrowser(SlotId slot) const {
  PhiShellWindow* controller = registry_.Resolve(slot.value);
  return controller ? controller->active_browser_id() : BrowserId();
}

RequestToken PhiCoordinator::RequestCreation(phi_framework::WindowKind kind,
                                             const std::string& profile_id,
                                             bool incognito,
                                             BrowserId source_window,
                                             PendingCreation pending) {
  phi_framework::CreateRequest request;
  request.kind = kind;
  request.profile_id = profile_id.c_str();
  request.incognito = incognito;
  request.source_window = source_window;
  const RequestToken token =
      framework_ ? framework_->RequestBrowser(request) : RequestToken();
  if (!token.valid()) {
    LOG(ERROR) << "[PhiClient] RequestBrowser refused (kind "
               << static_cast<int>(kind) << ", profile '" << profile_id
               << "')";
    if (pending.pending_reply_id) {
      dispatcher().CompletePendingReply(pending.pending_reply_id,
                           "{\"ok\":false,\"error\":\"create_failed\"}");
    }
    return token;
  }
  pending.kind = kind;
  pending.profile_id = profile_id;
  pending.deadline_tick = ::GetTickCount64() + kCreateTimeoutMs;
  LOG(INFO) << "[PhiClient] RequestBrowser token=" << token.value << " kind="
            << static_cast<int>(kind) << " profile='" << profile_id
            << "' slot=" << pending.slot.value << " space='"
            << pending.space_id << "' task='" << pending.task_id << "'";
  registry_.AddPending(token, std::move(pending));
  UpdateSweepTimer();
  return token;
}

void PhiCoordinator::AdoptCreatedWindow(
    const phi_framework::WindowCreation& creation) {
  using phi_framework::WindowKind;
  const BrowserId browser = creation.window;
  const HWND hwnd = reinterpret_cast<HWND>(creation.hwnd);
  LOG(INFO) << "[PhiClient] OnBrowserWindowCreated windowId=" << browser.value
            << " kind=" << static_cast<int>(creation.kind)
            << " token=" << creation.request_token.value
            << " opener=" << creation.opener_window.value
            << " restoredFrom=" << creation.restored_from
            << " incognito=" << creation.incognito;
  if (phase_ < AppPhase::kRestoring) {
    Transition(AppPhase::kRestoring, "window");
  }
  // The model learns the browser BEFORE anything is built on it: a
  // controller constructed below reads its rows from the model, and the
  // first push for this window is still a task away.
  window_model_.Refresh(framework_, browser);
  // A requested kind is matched to what RequestCreation filed by TOKEN — the
  // whole point of the contract (lane 1 F5): two cold switches in flight
  // can no longer take each other's browser. A token nothing waits for
  // (expired by the sweep, or unknown) has no instructions to follow, so
  // the window is hosted as the user's.
  WindowKind kind = creation.kind;
  std::optional<PendingCreation> pending;
  if (creation.request_token.valid()) {
    pending = registry_.TakePending(creation.request_token);
    if (!pending) {
      if (kind == WindowKind::kSpace) {
        // A Space browser past its request's deadline. One that carries
        // pages to open (Open Link in Space, a routed URL, a re-profiled
        // Space's tabs) is the only place those pages still exist: host it
        // as a shell of its own instead of closing it with them.
        if (std::optional<PendingCreation> late =
                registry_.TakeExpiredSpace(creation.request_token)) {
          HostLateSpaceBrowser(browser, hwnd, creation, std::move(*late));
          UpdateSweepTimer();
          return;
        }
        ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
        UpdateSweepTimer();
        return;
      }
      LOG(WARNING) << "[PhiClient] window " << browser.value
                   << " carries token " << creation.request_token.value
                   << " that is not pending; hosting as a user window";
      kind = WindowKind::kUser;
    }
    UpdateSweepTimer();
  } else if (kind == WindowKind::kSpace || kind == WindowKind::kAgent ||
             kind == WindowKind::kShadow) {
    LOG(WARNING) << "[PhiClient] window " << browser.value
                 << " announced as requested kind "
                 << static_cast<int>(kind) << " without a token";
    kind = WindowKind::kUser;
  }
  if (pending && pending->onboarding) {
    // The onboarding window's embedded browser — a plain off-the-record
    // browser (a shadow one skips activation and could never take the
    // keyboard), reparented into that window here (inside the announcement:
    // nothing else) and navigated on a later turn. Its bounds are a child's inside a dialog:
    // "space.agent" keeps them out of the profile's saved placement, as an
    // agent window's are.
    onboarding_browser_pending_ = false;
    onboarding_browser_ = browser;
    if (framework_) {
      framework_->SetWindowSpace(browser.value, "space.agent");
    }
    if (onboarding_) {
      onboarding_->AttachBrowser(hwnd, browser);
    }
    return;
  }
  switch (kind) {
    case WindowKind::kKiosk:
      // Ephemeral, single-tab, no Space and no slot.
      // An off-the-record Kiosk hands its page only to an Incognito Space.
      registry_.AddKiosk(browser, std::make_unique<PhiKioskWindow>(
                                      browser.value, hwnd, framework_,
                                      &window_model_, this,
                                      creation.incognito));
      if (!kiosk_preferred_space_.empty()) {
        if (::GetTickCount64() <= kiosk_preferred_space_deadline_) {
          for (PhiKioskWindow* kiosk : registry_.Kiosks()) {
            if (kiosk->window_id() == browser.value) {
              kiosk->SetPreferredSpace(kiosk_preferred_space_);
            }
          }
        }
        kiosk_preferred_space_.clear();
        kiosk_preferred_space_deadline_ = 0;
      }
      // The Mac's kiosk_opened (its window is up with its one tab; this
      // client has no profile-replacement Kiosk to exclude).
      CaptureAnalytics(kAnalyticsModuleKiosk, kEventKioskOpened,
                       base::DictValue());
      return;
    case WindowKind::kPeek:
    case WindowKind::kReaderPanel:
      if (HostSurfacePanel(creation)) {
        return;
      }
      break;  // No opener to float over: a plain shell beats a stray window.
    case WindowKind::kAgent:
    case WindowKind::kShadow:
      if (pending->profile_id.empty() && creation.profile_id) {
        pending->profile_id = creation.profile_id;  // "" = first profile.
      }
      HostAgentWindow(browser, hwnd, creation.incognito, *pending);
      return;
    case WindowKind::kSpace:
      if (AttachRequestedSpaceBrowser(browser, hwnd, *pending)) {
        return;
      }
      if (space_manager_->Find(pending->space_id)) {
        // No slot to join (none asked for, or it closed meanwhile): a
        // regular shell of its own whose first Space it is — for an
        // Incognito Space too, NOT an incognito-window shell, which has no
        // Spaces at all.
        HostRequestedSpaceShell(browser, hwnd, *pending);
        return;
      }
      break;
    case WindowKind::kPopup:
      // A window.open popup (a site's sign-in window), an app window,
      // undocked DevTools: Chromium frames and places it itself, with its
      // own caption and read-only location bar, as the Mac leaves these
      // alone too. Announced as kUser it was wrapped in a full shell —
      // sidebar, strip and all (feedback 206). The model keeps the id so
      // a quit still closes it; nothing of ours is built on it.
      return;
    case WindowKind::kUser:
      break;
  }
  // UNDO CLOSE (PHI-2287): checked before the lazy restore below, which a
  // parked Space that a closed Window takes along also carries.
  if (!creation.incognito && creation.restored_space_id &&
      *creation.restored_space_id &&
      AdoptUndoClosedWindow(browser, hwnd, creation)) {
    return;
  }
  // LAZY RESTORE: a materialized ghost carries the PREVIOUS session's window
  // id, which is how it is matched back to the Space that owned it — this
  // run's session_id() is freshly allocated and never matches what the
  // client persisted.
  if (creation.restored_from > 0 &&
      AttachRestoredGhost(browser, hwnd, BrowserId{creation.restored_from},
                          creation.profile_id ? creation.profile_id : "")) {
    return;
  }
  std::string user_space =
      creation.incognito ? std::string()
                         : SpaceForUserBrowser(creation.profile_id
                                                   ? creation.profile_id
                                                   : "");
  if (!pending && !creation.incognito) {
    // COLD-START REPAIR (PHI-2314, framework ABI 13): the replay report said
    // the session file no longer holds the window of the Space the user quit
    // in, so Chromium's own startup window shows THAT Space rather than the
    // default one, as the Mac reopens the entry's active Space.
    const std::string repair = session_restore_->ColdStartRepairSpace();
    const model::Space* space =
        repair.empty() ? nullptr : space_manager_->Find(repair);
    const std::string profile =
        creation.profile_id ? creation.profile_id : "";
    if (space && (profile.empty() || space->profile_id == profile) &&
        !BrowserForSpace(repair).valid()) {
      session_restore_->TakeColdStartRepairSpace();
      LOG(WARNING) << "[PhiClient] cold start repair: startup window "
                   << browser.value << " shows Space " << repair;
      user_space = repair;
    }
  }
  HostUserShell(browser, hwnd, creation.incognito, user_space);
  if (!pending && !creation.incognito) {
    // Chromium's own window (a launch whose replay parked every window of
    // this profile): when the Space it landed on still has its window from
    // the last run parked, that window takes the Space over.
    ScheduleAdoptParkedWindow(browser);
  }
}

bool PhiCoordinator::AdoptUndoClosedWindow(
    BrowserId browser,
    HWND hwnd,
    const phi_framework::WindowCreation& creation) {
  const std::string space_id = creation.restored_space_id;
  const std::string profile = creation.profile_id ? creation.profile_id : "";
  const std::string close_id =
      creation.window_close_id ? creation.window_close_id : "";
  if (creation.restored_from > 0) {
    session_restore_->NoteRestoredWindowArrived(
        BrowserId{creation.restored_from});
  }
  const Space* space = space_manager_->Find(space_id);
  if (!space || PhiIsAgentSpaceId(space_id) ||
      model::IsIncognitoSpaceId(space_id) ||
      (!profile.empty() && space->profile_id != profile)) {
    if (close_id.empty()) {
      return false;  // A window of its own on its profile, as before.
    }
    // The Mac's discardsWindowCloseMember (1099774d, adb9b209): every other
    // road puts its tabs into another Space. It goes, recording nothing,
    // and the rest of the Window comes back without it.
    LOG(INFO) << "[PhiClient] window " << browser.value
              << " of window close " << close_id
              << " has no Space to return to (" << space_id
              << "); closing it without recording";
    if (framework_) {
      framework_->MarkWindowRecordsNothingOnClose(browser.value);
    }
    ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return true;
  }
  // A parked Space the closed Window took along: this side's parked record
  // goes, and the window is the Space's own (as AttachRestoredGhost notes a
  // materialized one) before it is hosted.
  if (const PhiGhostSpaces::Ghost* ghost = session_restore_->ParkedWindow(
          BrowserId{creation.restored_closed_window_id});
      ghost && creation.restored_closed_window_id != 0 &&
      ghost->space_id == space_id) {
    session_restore_->ClearParked(ghost->window.window_id);
  }
  LOG(INFO) << "[PhiClient] Undo Close window " << browser.value
            << " on Space " << space_id << " close='" << close_id
            << "' front=" << creation.is_window_close_front;
  if (!close_id.empty()) {
    PhiShellWindow* shell =
        registry_.Get(registry_.WindowCloseSlot(close_id));
    if (shell && !shell->closing() && !shell->HasSpace(space_id)) {
      if (creation.is_window_close_front) {
        shell->AttachSpaceBrowser(space_id, browser, hwnd);
      } else {
        shell->AttachConcealedSpaceBrowser(space_id, browser, hwnd);
      }
      registry_.Bind(browser, shell->slot());
      NoteActiveSpace(shell->active_space());
      PushSpaceMenu();  // The Space gained a window id.
      return true;
    }
  }
  HostUserShell(browser, hwnd, /*incognito=*/false, space_id);
  if (!close_id.empty()) {
    registry_.SetWindowCloseSlot(close_id, SlotId::OpenedBy(browser));
  }
  return true;
}

void PhiCoordinator::OnWindowCloseSetSettled(const std::string& close_id) {
  LOG(INFO) << "[PhiClient] window close " << close_id << " settled";
  registry_.ForgetWindowClose(close_id);
}

void PhiCoordinator::NoteWindowClosing(const std::vector<int64_t>& window_ids,
                                       int64_t front_window_id) {
  SendWindowCloseRecord(
      base::Uuid::GenerateRandomV4().AsLowercaseString(), window_ids,
      front_window_id);
}

void PhiCoordinator::NoteWindowCloseVetoed(
    const std::vector<int64_t>& window_ids,
    int64_t front_window_id) {
  // The Mac's recoverFromVetoedCascade: the survivors no longer close with
  // the window that was announced, so the record is taken back (an empty
  // close id, the same parked ghosts), and the window is a live one again
  // for the restore record (CollectRestoreGroups skipped it while closing).
  SendWindowCloseRecord(std::string(), window_ids, front_window_id);
  RefreshRestoreRecord();
}

// --- Links from other applications (PHI-2362) --------------------------------

void PhiCoordinator::OnExternalUrls(std::vector<std::string> urls,
                                    bool cold_start,
                                    bool* taken) {
  if (urls.empty() || !msg_hwnd_) {
    return;  // Chromium opens them as it always has.
  }
  // Taken, always (the Mac's AppController owns every external open). They
  // open from the message loop: this call is inside Chromium's command-line
  // processing, no place to create windows in.
  *taken = true;
  LOG(INFO) << "[ExternalLinks] " << urls.size() << " link(s) from another "
            << "application" << (cold_start ? " at cold start" : "");
  for (std::string& url : urls) {
    pending_external_urls_.push_back(std::move(url));
  }
  if (cold_start) {
    external_open_attempts_ = 0;
  }
  ::SetTimer(msg_hwnd_, kExternalOpenTimer,
             cold_start ? kExternalOpenRetryMs : 1, nullptr);
}

bool PhiCoordinator::ExternalOpenReady() const {
  // The Mac's isReadyToForwardOpenURLs: the rules are in (the stores are
  // loaded and the routing table is pushed below), a regular window exists
  // to own or precede the open, and no cold-start restore is still placing
  // windows.
  if (phase_ < AppPhase::kSettled || !CanUseBrowser()) {
    return false;
  }
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    if (controller->active_browser_id().valid()) {
      return true;
    }
  }
  return false;
}

void PhiCoordinator::DrainExternalUrls() {
  if (pending_external_urls_.empty() || !framework_) {
    return;
  }
  const bool ready = ExternalOpenReady();
  if (!ready && external_open_attempts_ < kExternalOpenMaxAttempts) {
    ++external_open_attempts_;
    ::SetTimer(msg_hwnd_, kExternalOpenTimer, kExternalOpenRetryMs, nullptr);
    return;
  }
  // Ready, or out of patience (about 4 s): the Mac then forwards without
  // the rules ("last resort"). Rules apply only when the stores are in.
  const bool use_rules = phase_ >= AppPhase::kStoresLoaded && space_manager_;
  LOG(INFO) << "[ExternalLinks] opening " << pending_external_urls_.size()
            << " link(s)" << (ready ? "" : " without waiting longer")
            << (use_rules ? "" : ", URL rules not loaded");
  std::vector<std::string> urls;
  urls.swap(pending_external_urls_);
  external_open_attempts_ = kExternalOpenMaxAttempts;  // Later ones: at once.
  if (use_rules) {
    // The table the decision reads must be the current one.
    url_router_->PushRoutingTableNow();
  }
  // With no regular window up (only a Kiosk, or none), the session is
  // restored first, the Mac's runAfterWindowlessRestore.
  RunAfterWindowlessRestore("external link", [this, urls, use_rules]() {
    for (const std::string& url : urls) {
      OpenExternalUrl(url, use_rules);
    }
  });
}

void PhiCoordinator::OpenExternalUrl(const std::string& url, bool use_rules) {
  if (!use_rules) {
    OpenExternalUnmatched(url);
    return;
  }
  // The routing table's decision, the matcher the navigation throttle uses.
  // App rules ("app:<bundle id>") never match here: a Windows launch names
  // no sending application, and the rules carry Mac bundle ids.
  std::string kind = "none";
  std::string space_id;
  int64_t window_id = 0;
  if (std::optional<base::Value> v = base::JSONReader::Read(
          framework_->ResolveSpaceRouteJson(url.c_str()),
          base::JSON_PARSE_RFC);
      v && v->is_dict()) {
    if (const std::string* k = v->GetDict().FindString("kind")) {
      kind = *k;
    }
    if (const std::string* s = v->GetDict().FindString("spaceId")) {
      space_id = *s;
    }
    window_id = static_cast<int64_t>(
        v->GetDict().FindDouble("windowId").value_or(0));
  }
  const bool kiosk_preference = preferences_.OpenExternalLinksInKiosk();
  LOG(INFO) << "[ExternalLinks] decision=" << kind
            << (space_id.empty() ? "" : ":" + space_id)
            << " kioskPreference=" << kiosk_preference;
  PhiShellWindow* key = FocusedUserController();
  const BrowserId key_browser =
      key ? key->active_browser_id() : BrowserId{};
  if (kind == "ask") {
    // "Ask every time" wins over every target and over the Kiosk preference
    // (ExternalKioskURLRuleResolver); the chooser runs over the key window,
    // whose Space is the "keep here" choice.
    url_router_->OnAskSpaceForURL(url.c_str(), space_id.c_str(),
                                  key_browser.value,
                                  /*source_is_new_tab=*/false);
    return;
  }
  if (kind == "kiosk") {
    OpenExternalInKiosk(url, std::string());
    return;
  }
  if (kind == "window") {
    // Only the generic Incognito target is listed with a window (an
    // Incognito Space on screen): it opens there, whatever the preference.
    framework_->OpenTabBypassingSpaceRouting(window_id, url.c_str());
    if (PhiShellWindow* shell =
            registry_.ControllerForBrowser(BrowserId{window_id})) {
      shell->ScheduleRefresh();
      if (shell->shell_hwnd()) {
        ::SetForegroundWindow(shell->shell_hwnd());
      }
    }
    return;
  }
  if (kind == "space" && !space_id.empty()) {
    if (kiosk_preference && !UrlRuleTargetIsIncognito(space_id) &&
        !model::IsIncognitoSpaceId(space_id)) {
      // A user-Space rule gives the Kiosk its identity (profile), the Mac's
      // useKioskWithSpaceIdentity.
      OpenExternalInKiosk(url, space_id);
      return;
    }
    OpenExternalInSpace(space_id, url);
    return;
  }
  // No rule matched.
  if (kiosk_preference) {
    OpenExternalInKiosk(url, std::string());
    return;
  }
  OpenExternalUnmatched(url);
}

PhiShellWindow* PhiCoordinator::ExternalLinkWindowFor(
    const std::string& space_id) {
  std::vector<PhiShellWindow*> controllers = registry_.UserControllers();
  PhiShellWindow* key = FocusedUserController();
  if (key) {
    auto it = std::find(controllers.begin(), controllers.end(), key);
    if (it != controllers.end()) {
      std::rotate(controllers.begin(), it, it + 1);
    }
  }
  for (PhiShellWindow* controller : controllers) {
    if (!controller->closing() && controller->active_space() == space_id) {
      return controller;
    }
  }
  for (PhiShellWindow* controller : controllers) {
    if (!controller->closing() && controller->HasSpace(space_id)) {
      return controller;
    }
  }
  return key;
}

void PhiCoordinator::OpenExternalInSpace(const std::string& space_id,
                                         const std::string& url) {
  // A link from another application has no source window: it goes where the
  // target Space already is (ExternalLinkWindowFor), else the key window
  // brings it up; with no user window the router asks for a window of its
  // own. The open bypasses routing, so the rule cannot match it again.
  PhiShellWindow* window = UrlRuleTargetIsIncognito(space_id)
                               ? FocusedUserController()
                               : ExternalLinkWindowFor(space_id);
  url_router_->RouteUrlToSpace(
      space_id, url, window ? window->active_browser_id() : BrowserId{});
}

void PhiCoordinator::OpenExternalInKiosk(const std::string& url,
                                         const std::string& identity_space_id) {
  // A Kiosk takes the profile of the browser it is opened from. With a
  // Space's identity: a browser of that Space, else any regular browser of
  // its profile; otherwise (and as a last resort) the key window's, the
  // last-used profile.
  BrowserId source;
  if (!identity_space_id.empty()) {
    const model::Space* space = space_manager_->Find(identity_space_id);
    for (PhiShellWindow* controller : registry_.UserControllers()) {
      const BrowserId b = controller->BrowserIdForSpace(identity_space_id);
      if (b.valid()) {
        source = b;
        break;
      }
    }
    if (!source.valid() && space) {
      for (PhiShellWindow* controller : registry_.UserControllers()) {
        for (const std::string& other : controller->space_order()) {
          const model::Space* s = space_manager_->Find(other);
          const BrowserId b = controller->BrowserIdForSpace(other);
          if (s && b.valid() && s->profile_id == space->profile_id) {
            source = b;
            break;
          }
        }
        if (source.valid()) {
          break;
        }
      }
    }
  }
  if (!source.valid()) {
    if (PhiShellWindow* key = FocusedUserController()) {
      source = key->active_browser_id();
    }
  }
  // A Space's identity is also the Kiosk's "Open in" target (the Mac's
  // openNewKioskWindow(preferredSpaceId:)), taken when its window is
  // announced: inside this call, or soon after.
  kiosk_preferred_space_ = identity_space_id;
  kiosk_preferred_space_deadline_ =
      identity_space_id.empty() ? 0 : ::GetTickCount64() + 5000;
  if (!source.valid() || !framework_->OpenUrlInKiosk(source.value, url.c_str())) {
    kiosk_preferred_space_.clear();
    kiosk_preferred_space_deadline_ = 0;
    // The Mac's spawn-failure fallback: never dropped.
    LOG(WARNING) << "[ExternalLinks] Kiosk open failed; opening normally";
    if (!identity_space_id.empty()) {
      OpenExternalInSpace(identity_space_id, url);
    } else {
      OpenExternalUnmatched(url);
    }
  }
}

void PhiCoordinator::OpenExternalUnmatched(const std::string& url) {
  // No rule: a new foreground tab in the key regular window (the last-used
  // profile's), never an incognito or agent window. With no regular window,
  // the last active Space opens in a window of its own.
  PhiShellWindow* key = FocusedUserController();
  const BrowserId browser = key ? key->active_browser_id() : BrowserId{};
  if (!key || !browser.valid()) {
    const std::string space_id = LastActiveSpaceId();
    if (!space_id.empty()) {
      url_router_->RouteUrlToSpace(space_id, url, BrowserId{});
    }
    return;
  }
  framework_->OpenTabBypassingSpaceRouting(browser.value, url.c_str());
  key->PlaceKioskArrival(browser);
  key->ScheduleRefresh();
  if (key->shell_hwnd()) {
    ::SetForegroundWindow(key->shell_hwnd());
  }
}

void PhiCoordinator::SendWindowCloseRecord(
    const std::string& close_id,
    const std::vector<int64_t>& window_ids,
    int64_t front_window_id) {
  if (!framework_ || window_ids.empty()) {
    return;
  }
  // The Spaces still parked from the last run (lazy restore) go with the
  // Window too, as the Mac's windowCloseGhosts(for:) does for its slot:
  // each one a switch of THIS window would have materialized (its own
  // saved group's, or an unclaimed group's; PHI-2444). The strings stay
  // alive in `parked_spaces` for the call.
  const std::optional<SlotId> closing_slot =
      registry_.SlotFor(BrowserId{front_window_id});
  struct ParkedSpace {
    int32_t window_id;
    std::string space_id;
    std::string profile_id;
  };
  std::vector<ParkedSpace> parked_spaces;
  for (const model::Space& space : space_manager_->spaces()) {
    if (PhiIsAgentSpaceId(space.id) || model::IsIncognitoSpaceId(space.id)) {
      continue;
    }
    const PhiGhostSpaces::Ghost* ghost =
        closing_slot ? session_restore_->ParkedFor(*closing_slot, space.id)
                     : nullptr;
    const PhiGhostSpaces::Remembered* parked = ghost ? &ghost->window : nullptr;
    if (!parked || parked->profile.empty() ||
        parked->profile != space.profile_id) {
      continue;
    }
    parked_spaces.push_back({static_cast<int32_t>(parked->window_id.value),
                             space.id, parked->profile});
  }
  std::vector<phi_framework::PhiFramework::WindowCloseGhost> ghosts;
  ghosts.reserve(parked_spaces.size());
  std::string parked_log;
  for (const ParkedSpace& parked : parked_spaces) {
    phi_framework::PhiFramework::WindowCloseGhost ghost;
    ghost.window_id = parked.window_id;
    ghost.space_id = parked.space_id.c_str();
    ghost.profile_id = parked.profile_id.c_str();
    ghosts.push_back(ghost);
    parked_log += " " + parked.space_id + "@" + std::to_string(parked.window_id);
  }
  LOG(INFO) << "[PhiClient] window close "
            << (close_id.empty() ? std::string("record taken back (vetoed)")
                                 : close_id)
            << ": "
            << window_ids.size() << " window(s), front " << front_window_id
            << ", parked" << (parked_log.empty() ? " none" : parked_log);
  framework_->SetWindowClose(close_id.c_str(), window_ids.data(),
                             static_cast<int>(window_ids.size()),
                             front_window_id, ghosts.data(),
                             static_cast<int>(ghosts.size()));
}

void PhiCoordinator::ScheduleAdoptParkedWindow(BrowserId blank) {
  if (!msg_hwnd_ || !blank.valid()) {
    return;
  }
  adopt_parked_for_ = blank;
  adopt_parked_tries_ = 0;
  ::SetTimer(msg_hwnd_, kAdoptParkedTimer, kAdoptParkedDelayMs, nullptr);
}

void PhiCoordinator::TryAdoptParkedWindow() {
  // PHI-2006: hosted as it was, the blank window stood beside the parked one
  // and the Space's tabs stayed parked. The session then remembered both
  // (the blank one as a second row, release review B6), and the next launch
  // rebuilt the blank one as a second shell. Materialized into the slot
  // instead, the parked window shows the Space and the blank one closes.
  if (msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kAdoptParkedTimer);
  }
  const BrowserId blank = adopt_parked_for_;
  adopt_parked_for_ = BrowserId();
  PhiShellWindow* shell =
      blank.valid() ? registry_.ControllerForBrowser(blank) : nullptr;
  if (!shell || shell->is_incognito() || shell->is_agent() || !framework_ ||
      phase_ >= AppPhase::kClosing) {
    return;
  }
  const std::string space_id = shell->SpaceForBrowser(blank);
  const Space* space = space_manager_->Find(space_id);
  const PhiGhostSpaces::Ghost* parked =
      space ? session_restore_->ParkedFor(shell->slot(), space_id) : nullptr;
  const PhiGhostSpaces::Remembered* ghost = parked ? &parked->window : nullptr;
  if (!ghost || ghost->profile != space->profile_id) {
    return;
  }
  // Only a blank window: one Chromium opened for a link keeps its page.
  const PhiWindowModel::Snapshot* snapshot = window_model_.Get(blank);
  if (!snapshot) {
    return;
  }
  for (const PhiWindowModel::Tab& tab : snapshot->tabs) {
    if (!tab.url.empty() && tab.url != "about:blank" &&
        !PhiNewTabPage::IsNewTabUrl(tab.url)) {
      LOG(INFO) << "[PhiClient] startup window " << blank.value
                << " has a page open; Space " << space_id
                << " keeps its parked window";
      return;
    }
  }
  const std::string profile = ghost->profile;
  const BrowserId window_id = ghost->window_id;
  PendingCreation creation;
  creation.kind = phi_framework::WindowKind::kSpace;
  creation.slot = shell->slot();
  creation.space_id = space_id;
  creation.profile_id = profile;
  creation.materialized_ghost = true;
  creation.replaces = blank;
  creation.deadline_tick = ::GetTickCount64() + kCreateTimeoutMs;
  // Filed before the call, which may announce inside it.
  registry_.AddPendingGhost(window_id, creation);
  UpdateSweepTimer();
  const int outcome = framework_->MaterializeGhostWindow(
      profile.c_str(), static_cast<int>(window_id.value));
  LOG(INFO) << "[PhiClient] startup window " << blank.value << " on Space "
            << space_id << ": parked window " << window_id.value
            << " takes over, outcome=" << outcome;
  switch (outcome) {
    case 0:  // Arrives via AttachRestoredGhost, which retires the blank one.
      // Held, not dropped: a deferred rebuild can still fail
      // (OnGhostWindowRebuildFailed).
      session_restore_->AwaitRebuild(window_id);
      return;
    case 2:  // No such ghost: the blank window stays the Space's.
      registry_.TakePendingGhost(window_id);
      session_restore_->ClearParked(window_id);
      UpdateSweepTimer();
      return;
    default:  // Refused for now: a replay of the profile is running.
      registry_.TakePendingGhost(window_id);
      UpdateSweepTimer();
      if (++adopt_parked_tries_ < kAdoptParkedTries) {
        adopt_parked_for_ = blank;
        ::SetTimer(msg_hwnd_, kAdoptParkedTimer, kAdoptParkedDelayMs,
                   nullptr);
      }
      return;
  }
}

void PhiCoordinator::OnGhostWindowRebuildFailed(
    const char* profile_basename,
    int32_t window_id,
    phi_framework::GhostRebuildFailure reason) {
  // The deferred rebuild a MaterializeGhostWindow 0 promised did not
  // happen. The record is the session service's call (kept for the first
  // two reasons, dropped for kNoSuchGhost); what waits on the window here
  // is the switch's pending record.
  const std::string space_id = session_restore_->OnGhostWindowRebuildFailed(
      profile_basename, window_id, reason);
  std::optional<PendingCreation> pending =
      registry_.TakePendingGhost(BrowserId{window_id});
  UpdateSweepTimer();
  if (!pending) {
    return;  // Timed out already (the waiting verb was answered), or none.
  }
  const Space* space = space_manager_->Find(pending->space_id);
  if (reason == phi_framework::GhostRebuildFailure::kNoSuchGhost && space &&
      space->profile_id == pending->profile_id &&
      !pending->replaces.valid() && phase_ < AppPhase::kClosing &&
      !session_restore_->ParkedFor(pending->slot, pending->space_id)) {
    // Nothing will ever rebuild it: as the immediate answer 2 does, the
    // switch goes on with a fresh browser for the Space.
    LOG(INFO) << "[PhiClient] Space " << pending->space_id
              << ": parked window " << window_id
              << " is gone, opening the Space fresh";
    PendingCreation fresh = std::move(*pending);
    fresh.materialized_ghost = false;
    fresh.deadline_tick = 0;
    RequestSpaceBrowser(std::move(fresh), nullptr);
    return;
  }
  // Kept (the next switch retries), or a startup takeover whose blank
  // window simply stays the Space's: the waiting verb learns it failed.
  if (pending->pending_reply_id) {
    dispatcher().CompletePendingReply(pending->pending_reply_id,
                                      kCreateFailedReply);
  }
}

void PhiCoordinator::HostLateSpaceBrowser(
    BrowserId browser,
    HWND hwnd,
    const phi_framework::WindowCreation& creation,
    PendingCreation late) {
  // Its waiting reply was already answered (create_timeout), and the slot
  // it was for has moved on: a shell of its own, on its Space when that
  // still exists in this browser's profile, else where any user window of
  // the profile lands.
  late.slot = SlotId();
  late.pending_reply_id = 0;
  late.background = false;
  const std::string profile = creation.profile_id ? creation.profile_id : "";
  const Space* space = space_manager_->Find(late.space_id);
  LOG(WARNING) << "[PhiClient] Space browser " << browser.value
               << " arrived after its request expired; hosting it with "
               << late.open_urls.size() << " url(s)";
  if (space && (profile.empty() || space->profile_id == profile)) {
    HostRequestedSpaceShell(browser, hwnd, late);
    return;
  }
  if (creation.incognito) {
    // Its Incognito Space is gone: an incognito window, never a regular
    // Space's.
    HostUserShell(browser, hwnd, /*incognito=*/true);
  } else {
    late.space_id = SpaceForUserBrowser(profile);  // "" = the default.
    HostUserShell(browser, hwnd, /*incognito=*/false, late.space_id);
  }
  FinishRequestedSpaceBrowser(browser, late);
}

std::string PhiCoordinator::SpaceForUserBrowser(
    const std::string& profile_id) const {
  // A window's profile is baked in at spawn, so a user window shows a Space
  // of ITS profile: hosted as the default Space of another profile it
  // would run that Space's pages, cookies and extensions in the wrong
  // profile (the startup browser did, before the launch followed the
  // default Space's profile — PhiClientStartupProfile).
  const model::Space* fallback =
      space_manager_->Find(space_manager_->DefaultSpaceId());
  if (profile_id.empty() || !fallback || fallback->profile_id == profile_id) {
    return std::string();
  }
  // The Space the user last had up, when it is this profile's; else the
  // first of this profile's in strip order.
  std::string chosen;
  const std::string last = LastActiveSpaceId();
  if (const model::Space* space = space_manager_->Find(last);
      space && space->profile_id == profile_id &&
      !model::IsIncognitoSpaceId(last)) {
    chosen = last;
  }
  if (chosen.empty()) {
    for (const model::Space& space : space_manager_->spaces()) {
      if (space.profile_id == profile_id) {
        chosen = space.id;
        break;
      }
    }
  }
  if (!chosen.empty()) {
    LOG(INFO) << "[PhiClient] user window of profile " << profile_id
              << " hosted on Space " << chosen << ", not the default Space "
              << "(profile " << fallback->profile_id << ")";
    return chosen;
  }
  LOG(WARNING) << "[PhiClient] a user window of profile " << profile_id
               << " has no Space of its profile; hosted as the default "
                  "Space (profile "
               << fallback->profile_id << ")";
  return std::string();
}

void PhiCoordinator::RememberStartupProfile() {
  const model::Space* space =
      space_manager_->Find(space_manager_->DefaultSpaceId());
  if (session_restore_ && preferences_.RestoreLastSession()) {
    // With restore on the launch lands in the Space the user left, and the
    // framework replays that Space's profile first (PHI-1928): its window
    // is the one built at once, the other profiles' windows park.
    if (const model::Space* last =
            space_manager_->Find(session_restore_->LastActiveSpaceId())) {
      space = last;
    }
  }
  if (!space || user_data_dir_.empty() ||
      space->profile_id == startup_profile_written_) {
    return;
  }
  if (PhiWriteStartupProfile(user_data_dir_, space->profile_id)) {
    startup_profile_written_ = space->profile_id;
    LOG(INFO) << "[PhiClient] startup profile -> " << space->profile_id;
  }
}

bool PhiCoordinator::HostSurfacePanel(
    const phi_framework::WindowCreation& creation) {
  const BrowserId browser = creation.window;
  const HWND hwnd = reinterpret_cast<HWND>(creation.hwnd);
  BrowserId opener_window = creation.opener_window;
  TabId opener_tab = creation.opener_tab;
  if (creation.kind == phi_framework::WindowKind::kPeek) {
    // A link inside a surface — a Peek, a Reader View panel — peeks from the
    // strip tab that surface stands over: the surface's own browser has no
    // shell to float in. One peek per opener, so from inside a Peek the new
    // one replaces it (the Mac's openLinkAsPeek, phibrowser-mac 89dd8a48).
    if (const PhiSurfacePanel* source = surfaces().Find(opener_window)) {
      opener_window = BrowserId{source->origin_window_id()};
      opener_tab = TabId{static_cast<int32_t>(source->origin_tab_id())};
    }
  }
  // The opener is named by BROWSER id; the controller is filed under its
  // slot, and the two only coincide until that slot switches Space.
  PhiShellWindow* opener = registry_.ControllerForBrowser(opener_window);
  if (!opener) {
    LOG(WARNING) << "[PhiClient] surface " << browser.value
                 << " without an opener window " << opener_window.value;
    return false;
  }
  if (creation.kind == phi_framework::WindowKind::kReaderPanel) {
    // A Reader View surface: the extension's reading page, moved out of its
    // origin window's strip into a browser of its own so it can be hosted
    // over that origin's live page.
    LOG(INFO) << "[PhiClient] reader panel " << browser.value << " over tab "
              << creation.opener_tab.value << " in window "
              << creation.opener_window.value;
    // SPIKE: a Sidecar chat pane rides the same move, told apart by the
    // origin the surface coordinator is panelling right now.
    const bool sidecar =
        surface_coordinator_.pending_sidecar_origin() == creation.opener_tab;
    // The temporary surface is not a user-closed tab. Its origin remains in
    // the strip, and restoring this internal page cannot restore the article.
    framework_->MarkWindowRecordsNothingOnClose(browser.value);
    surfaces().Attach(std::make_unique<PhiReaderPanel>(
        browser.value, hwnd, creation.opener_window.value,
        creation.opener_tab.value, opener, framework_, &window_model_, this,
        sidecar));
    return true;
  }
  // A Peek: floats inside its opener window's content card rather than
  // taking a window of its own — over the opener's whole split when it is a
  // pane. One peek per opener: a second replaces the first (the Mac's
  // presentPeek `.replaced`).
  LOG(INFO) << "[PhiClient] peek " << browser.value << " over tab "
            << opener_tab.value << " in window " << opener_window.value;
  // The replaced peek hands no focus back: the new one takes its place
  // over whichever pane is focused. DEFERRED: this runs inside
  // Browser::Create (contract rule 2 — no closing browsers here), and for
  // a peek opened from inside a Peek the replaced one is the page whose
  // Shift-click is still on the stack.
  surface_coordinator_.DeferCloseSurfacesForOrigin(
      opener_tab, SidebarSurface::kPeek, "replaced",
      /*hands_back_strip=*/false);
  surfaces().Attach(std::make_unique<PhiPeekPanel>(
      browser.value, hwnd, opener_window.value, opener_tab.value, opener,
      framework_, &window_model_, this));
  // The preview is transient. Only a page explicitly opened as a real tab
  // should enter Reopen Closed Tab history.
  framework_->MarkWindowRecordsNothingOnClose(browser.value);
  // The opener's strip did not change, so nothing else re-reads its nav
  // state — and the address field now describes the presented peek's page
  // (PhiShellWindow::PageCommandBrowser): one coalesced rebuild.
  opener->ScheduleRefresh();
  // The Mac's peek_view_opened: the panel actually presented. "restored"
  // never happens here — a peek is omitted from session restore.
  CaptureAnalytics(
      kAnalyticsModulePeek, kEventPeekOpened,
      PhiPeekOpenedProperties(creation.peek_explicit ? "explicit" : "auto",
                              opener->PeekOpenerKind(opener_tab.value)));
  return true;
}

void PhiCoordinator::HostAgentWindow(BrowserId browser,
                                     HWND hwnd,
                                     bool incognito,
                                     const PendingCreation& pending) {
  // The switch went off while this window was on its way: never hosted.
  if (pending.needs_user_space_switch &&
      (!preferences_.AllowAgentControl() ||
       !preferences_.AllowAgentUserSpaces())) {
    LOG(INFO) << "[PhiClient] shadow window refused on arrival: "
              << pending.task_id;
    ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (pending.pending_reply_id) {
      dispatcher().CompletePendingReply(
          pending.pending_reply_id,
          "{\"ok\":false,\"error\":\"user_space_operations_disabled\"}");
    }
    return;
  }
  // An agent Space (or a shadow window, which is the same hidden surface
  // without a presence): host the browser OFF-SCREEN in a slot of its own.
  const SlotId slot = SlotId::OpenedBy(browser);
  // Hosted with the agent chrome whether or not the session is off the
  // record: nobody sees it, and the incognito shell's registry opt-out is
  // the agent path's already. The flag lives on the shadow record.
  PhiShellWindow* controller = registry_.Add(
      slot,
      std::make_unique<PhiShellWindow>(slot, browser, hwnd, framework_,
                                            SlotServices(), &window_model_,
                                            /*agent=*/true),
      /*agent=*/true, incognito);
  registry_.Bind(browser, slot);
  // Registered BEFORE the first rebuild, so every host lookup the rebuild
  // makes (OwnerForSlot, PaletteForSlot) already finds the slot (lane 1 D12).
  controller->ScheduleRefresh();
  const uint64_t now_ms = ::GetTickCount64();
  base::DictValue reply;
  reply.Set("ok", true);
  reply.Set("windowId", static_cast<double>(browser.value));
  agent_manager_.NoteAgentWindow(
      pending.kind == phi_framework::WindowKind::kAgent, pending.task_id,
      browser, pending.profile_id, pending.agent_name, pending.persistent,
      incognito, now_ms, &reply);
  if (pending.agent_profile) {
    reply.Set("agentProfile", true);
  }
  if (pending.kind == phi_framework::WindowKind::kAgent) {
    // The Mac's "agent task record is created" — its window is up.
    CaptureAnalytics(kAnalyticsModuleAgent, kEventAgentTaskStarted,
                     PhiAgentTaskProperties("phi_agent", pending.persistent,
                                            pending.agent_name));
    NoteFirstTimeAction(kFirstTimeActionAgentTask);
  } else {
    // A shadow window is a surface without a task: the Mac's
    // agent_shadow_window_opened, whose origin here is always the pipe.
    CaptureAnalytics(kAnalyticsModuleAgent, kEventAgentShadowWindowOpened,
                     PhiAgentShadowWindowProperties("phi_agent", incognito));
  }
  UpdateSweepTimer();  // The keep-alive sweep, while anything needs it.
  if (pending.pending_reply_id) {
    std::string json;
    base::JSONWriter::Write(reply, &json);
    dispatcher().CompletePendingReply(pending.pending_reply_id,
                                      std::move(json));
  }
}

bool PhiCoordinator::AttachRequestedSpaceBrowser(
    BrowserId browser,
    HWND hwnd,
    const PendingCreation& pending) {
  const Space* space = space_manager_->Find(pending.space_id);
  if (!space || space->profile_id != pending.profile_id) {
    ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (pending.pending_reply_id) {
      dispatcher().CompletePendingReply(pending.pending_reply_id,
                                        kCreateFailedReply);
    }
    return true;
  }
  PhiShellWindow* target = registry_.Get(pending.slot);
  if (!target) {
    if (pending.slot.valid()) {
      LOG(WARNING) << "[PhiClient] Space browser " << browser.value
                   << " arrived for slot " << pending.slot.value
                   << ", which is gone";
    }
    return false;
  }
  // A Space browser for an existing slot: attach, don't open a new shell.
  target->AttachSpaceBrowser(pending.space_id, browser, hwnd);
  registry_.Bind(browser, pending.slot);
  if (!target->is_agent()) {
    NoteActiveSpace(target->active_space());
  }
  PushSpaceMenu();  // The Space gained a window id.
  FinishRequestedSpaceBrowser(browser, pending);
  return true;
}

void PhiCoordinator::HostRequestedSpaceShell(BrowserId browser,
                                             HWND hwnd,
                                             const PendingCreation& pending) {
  // Read BEFORE the shell exists: hosting it may already make it the
  // foreground window.
  const HWND foreground = pending.background ? ::GetForegroundWindow()
                                             : nullptr;
  HostUserShell(browser, hwnd, /*incognito=*/false, pending.space_id);
  if (pending.background) {
    if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
      shell->PresentBehindOnFirstShow(foreground);
    }
  }
  FinishRequestedSpaceBrowser(browser, pending);
}

void PhiCoordinator::FinishRequestedSpaceBrowser(
    BrowserId browser,
    const PendingCreation& pending) {
  // "Open Link in Space" / a routed URL into a cold Space / a re-profiled
  // Space's tabs / spaces.openTab: they open once the Space's browser
  // exists. Bypassing URL routing — the URL may be the navigation a rule
  // just re-homed HERE, and the routing table rebuilt with the Space's new
  // window races the open, so exempt it outright.
  for (const std::string& url : pending.open_urls) {
    if (framework_) {
      framework_->OpenTabBypassingSpaceRouting(browser.value, url.c_str());
    }
  }
  // A Kiosk whose page just opened here. Posted: this runs inside the new
  // browser's creation announcement, too early for another browser's close.
  for (const BrowserId moved_from : pending.closing_kiosks) {
    if (PhiKioskWindow* kiosk = registry_.Kiosk(moved_from)) {
      ::PostMessageW(kiosk->hwnd(), WM_CLOSE, 0, 0);
    }
  }
  if (pending.pending_reply_id) {
    base::DictValue reply;
    reply.Set("ok", true);
    reply.Set("windowId", static_cast<double>(browser.value));
    // True only for a window this request opened fresh: the skill closes the
    // New Tabs it has not seen in one, which here would be the user's.
    reply.Set("windowOpened", !pending.materialized_ghost);
    std::string json;
    base::JSONWriter::Write(reply, &json);
    dispatcher().CompletePendingReply(pending.pending_reply_id,
                                      std::move(json));
  }
  if (pending.arc_migration) {
    NoteArcMigrationWindow(browser, pending.space_id);
  }
  if (awaiting_restore_fallback_ && !pending.slot.valid() && msg_hwnd_) {
    // The rescue shell landed; the opens waiting on it go a turn later, with
    // its seed tab in place.
    ::SetTimer(msg_hwnd_, kWindowlessRestoreTimer, 1, nullptr);
  }
}

void PhiCoordinator::OpenUserSpaceWindow(const std::string& space_id,
                                         const std::string& url,
                                         bool activate,
                                         int reply_id) {
  if (!activate) {
    // A background open is not one the user aimed at, and must not bring
    // their windows back.
    OpenUserSpaceWindowPastRestoreGate(space_id, url, false, reply_id);
    return;
  }
  RunAfterWindowlessRestore("agent open", [this, space_id, url, reply_id] {
    OpenUserSpaceWindowPastRestoreGate(space_id, url, true, reply_id);
  });
}

void PhiCoordinator::OpenUserSpaceWindowPastRestoreGate(
    const std::string& space_id,
    const std::string& url,
    bool activate,
    int reply_id) {
  const Space* space = space_manager_->Find(space_id);
  if (!space || model::IsIncognitoSpaceId(space_id) ||
      PhiIsAgentSpaceId(space_id)) {
    dispatcher().CompletePendingReply(
        reply_id, "{\"ok\":false,\"error\":\"unknown_space\"}");
    return;
  }
  if (!CanUseBrowser()) {
    // Behind the onboarding gate a shell would only sit hidden.
    dispatcher().CompletePendingReply(reply_id, kCreateFailedReply);
    return;
  }
  // A restore that held this open may have brought the Space's window back.
  if (const BrowserId restored = BrowserForSpace(space_id);
      restored.valid() && framework_) {
    if (!url.empty() && !PhiNewTabPage::IsNewTabUrl(url)) {
      framework_->OpenTabBypassingSpaceRouting(restored.value, url.c_str());
    }
    base::DictValue reply;
    reply.Set("ok", true);
    reply.Set("windowId", static_cast<double>(restored.value));
    reply.Set("windowOpened", false);
    std::string json;
    base::JSONWriter::Write(reply, &json);
    dispatcher().CompletePendingReply(reply_id, std::move(json));
    return;
  }
  PendingCreation creation;
  creation.space_id = space_id;
  creation.pending_reply_id = reply_id;
  // A fresh window seeds one New Tab, so "open a New Tab there" and "open
  // the Space" are the same ask — never a doubled New Tab.
  if (!url.empty() && !PhiNewTabPage::IsNewTabUrl(url)) {
    creation.open_urls.push_back(url);
  }
  if (activate) {
    // The switcher click: the user's focused window shows it. With no user
    // window at all, a window of its own (shown and activated as usual).
    if (PhiShellWindow* focused = FocusedUserController()) {
      creation.slot = focused->slot();
    }
  } else {
    creation.background = true;
  }
  LOG(INFO) << "[PhiClient] openWindow(" << space_id
            << ") activate=" << activate
            << " slot=" << creation.slot.value;
  RequestSpaceBrowser(std::move(creation), /*pending=*/nullptr);
}

bool PhiCoordinator::AttachRestoredGhost(BrowserId browser,
                                         HWND hwnd,
                                         BrowserId restored_from,
                                         const std::string& profile_id) {
  // The slot that asked for the materialization when one did
  // (SwitchSlotToSpace). A window restore rebuilt on its own joins no slot:
  // it is the shell of its own it was last run (below).
  std::optional<PendingCreation> pending =
      registry_.TakePendingGhost(restored_from);
  UpdateSweepTimer();
  session_restore_->NoteRestoredWindowArrived(restored_from);
  if (!pending) {
    const std::optional<PhiGhostSpaces::Ghost> saved =
        session_restore_->SavedWindow(restored_from);
    if (!saved) {
      return false;  // No saved group claims it: a user window of its profile.
    }
    const std::string space_id = saved->space_id;
    const Space* space = space_manager_->Find(space_id);
    if (!space || (!profile_id.empty() && space->profile_id != profile_id)) {
      // Its Space is gone, or moved to another profile since (its pages
      // would run in the wrong one): the caller hosts it as a user window
      // of its own profile (the Mac's fail-eager window).
      return false;
    }
    // A saved group's landing window: the window it was, a shell of its own
    // bound to THIS Space (release review B6: never the default Space's),
    // and that shell is the group — its other Spaces' parked windows are
    // the ones its switches materialize (PHI-2444).
    HostUserShell(browser, hwnd, /*incognito=*/false, space_id);
    session_restore_->LinkSlot(SlotId::OpenedBy(browser), saved->group);
    RefreshRestoreRecord();
    return true;
  }
  const std::string space_id = pending->space_id;
  const SlotId slot = pending->slot;
  PhiShellWindow* target = registry_.Get(slot);
  const Space* space = space_manager_->Find(space_id);
  if (!space || space->profile_id != pending->profile_id) {
    ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (pending->pending_reply_id) {
      dispatcher().CompletePendingReply(pending->pending_reply_id,
                                        kCreateFailedReply);
    }
    return true;
  }
  // The parked window, materialized (NoteRestoredWindowArrived cleared its
  // parked record). A window that speaks for no saved group yet (a blank
  // startup window, a fresh one) takes over the group whose window this
  // was, so that group's other parked windows are its own next.
  const std::optional<PhiGhostSpaces::Ghost> saved =
      session_restore_->SavedWindow(restored_from);
  if (target && pending->replaces.valid() &&
      target->BrowserIdForSpace(space_id) == pending->replaces) {
    // Taking the Space over from the blank startup browser: that one stays
    // on screen, retired, until this attaches, then closes (the slot's
    // deferred close); the record is rebuilt from what the window holds.
    target->RetireAndUnmapSpaceBrowser(space_id);
  }
  if (!target || target->HasSpace(space_id)) {
    // Asked for with no slot to join (OpenUserSpaceWindow), or the slot
    // that asked closed (or got the Space another way) meanwhile: the
    // rebuilt window is a shell of its own, as a fresh one would have been.
    HostRequestedSpaceShell(browser, hwnd, *pending);
    if (saved && registry_.Get(SlotId::OpenedBy(browser))) {
      session_restore_->LinkSlot(SlotId::OpenedBy(browser), saved->group);
    }
    RefreshRestoreRecord();
    return true;
  }
  if (saved) {
    session_restore_->LinkSlot(slot, saved->group);
  }
  target->AttachSpaceBrowser(space_id, browser, hwnd);
  registry_.Bind(browser, slot);
  NoteActiveSpace(target->active_space());
  PushSpaceMenu();
  FinishRequestedSpaceBrowser(browser, *pending);
  return true;
}

void PhiCoordinator::HostUserShell(BrowserId browser, HWND hwnd,
                                   bool incognito,
                                   const std::string& first_space) {
  // Option B: the client owns a shell window and reparents Chromium's
  // content in. The shell routes activation back through the framework. An
  // off-the-record browser (IDC_NEW_INCOGNITO_WINDOW) becomes an INCOGNITO
  // shell: fixed-dark, no Spaces/pins/bookmarks, unrouted.
  const SlotId slot = SlotId::OpenedBy(browser);
  PhiShellWindow* controller = registry_.Add(
      slot,
      std::make_unique<PhiShellWindow>(slot, browser, hwnd, framework_,
                                            SlotServices(), &window_model_,
                                            /*agent=*/false, incognito,
                                            /*start_hidden=*/!CanUseBrowser(),
                                            first_space),
      /*agent=*/false, incognito);
  registry_.Bind(browser, slot);
  controller->ApplyMiniPlayerPreference(preferences_.MiniPlayerEnabled(),
                                        preferences_.MiniPlayerMode());
  controller->ScheduleRefresh();  // After registration (lane 1 D12).
  if (incognito) {
    return;
  }
  // A user window exists: the cold-start fallback has nothing to rescue.
  session_restore_->NoteUserWindowUp();
  NoteActiveSpace(controller->active_space());
  PushSpaceMenu();  // The slot's Space gained a window id.
  if (notification_cards_) {
    // Cards that waited for a window show in this one once it is up.
    ::PostMessageW(msg_hwnd_, WM_PHI_REFRESH_CARDS, 0, 0);
  }
}

// static
LRESULT CALLBACK PhiCoordinator::MouseHookProc(int code,
                                               WPARAM wparam,
                                               LPARAM lparam) {
  PhiCoordinator* self = g_coordinator;
  const bool button_down =
      wparam == WM_LBUTTONDOWN || wparam == WM_RBUTTONDOWN ||
      wparam == WM_MBUTTONDOWN || wparam == WM_NCLBUTTONDOWN ||
      wparam == WM_NCRBUTTONDOWN || wparam == WM_NCMBUTTONDOWN;
  if (code == HC_ACTION && self &&
      (wparam == WM_XBUTTONDOWN || wparam == WM_XBUTTONDBLCLK ||
       wparam == WM_XBUTTONUP)) {
    // A press clears what an earlier one left owing (its release went to
    // another thread's window).
    const bool owed_up = std::exchange(g_swallow_side_button_up, false);
    if (wparam == WM_XBUTTONUP) {
      if (owed_up) {
        return 1;
      }
    } else if (self->surface_coordinator_.HasPeek() && self->msg_hwnd_) {
      // Over a Peek card, or the page pane around it, the side buttons are
      // the Peek's Back/Forward (PHI-2335), as Alt+Left/Right and the
      // toolbar buttons are: taken here, press and release, so Chromium
      // neither navigates the Peek a second time nor moves the opener's
      // history beneath the card. The sidebar keeps its Space switching.
      const auto* hook = reinterpret_cast<MOUSEHOOKSTRUCTEX*>(lparam);
      if (self->surface_coordinator_.PeekTakesSideButton(hook->hwnd,
                                                         hook->pt)) {
        ::PostMessageW(self->msg_hwnd_, WM_PHI_PEEK_SIDE_BUTTON,
                       reinterpret_cast<WPARAM>(hook->hwnd),
                       HIWORD(hook->mouseData) == XBUTTON2 ? 1 : 0);
        g_swallow_side_button_up = true;
        return 1;
      }
    }
  }
  if (code == HC_ACTION && self && button_down) {
    // A click during an Alt hold makes it a chord, not the bare tap that
    // summons the menu titles on release.
    if (self->accelerators_) {
      self->accelerators_->OnMouseButtonDown();
    }
    const auto* hook = reinterpret_cast<MOUSEHOOKSTRUCT*>(lparam);
    // An area selection belongs to the page beneath the overlay. Giving
    // that press to outside-click handling would close its Peek mid-capture.
    if (self->surface_coordinator_.HasSurfaces() && self->msg_hwnd_ &&
        !PhiScreenshotArea::OwnsWindow(hook->hwnd)) {
      // The click is delivered regardless: dismissing is a side effect of
      // clicking elsewhere, not a swallowed click (the Mac lets the click
      // through too) — and it runs on a turn of its own, after this press
      // has been dispatched (WM_PHI_DISMISS_PEEKS). The press's point goes
      // along: only a press on the page pane dismisses. A press in a pane's
      // reader focuses that pane on the same turn.
      ::PostMessageW(self->msg_hwnd_, WM_PHI_DISMISS_PEEKS,
                     reinterpret_cast<WPARAM>(hook->hwnd),
                     MAKELPARAM(hook->pt.x, hook->pt.y));
    }
  }
  return ::CallNextHookEx(nullptr, code, wparam, lparam);
}

HWND PhiCoordinator::ShellForFocus() const {
  HWND focus = ::GetFocus();
  if (!focus) {
    return nullptr;
  }
  HWND root = ::GetAncestor(focus, GA_ROOT);
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->shell_hwnd() == root) {
      return root;
    }
  }
  return nullptr;
}

HWND PhiCoordinator::FocusedShellHwnd() const {
  return ShellForFocus();
}

BrowserId PhiCoordinator::FocusedPeekBrowser(HWND shell) const {
  BrowserId target;
  const HWND focus = ::GetFocus();
  surface_coordinator_.registry().ForEach([&](PhiSurfacePanel& panel) {
    if (panel.kind() == SidebarSurface::kPeek &&
        ::IsWindowVisible(panel.hwnd()) &&
        ::GetAncestor(panel.hwnd(), GA_ROOT) == shell &&
        panel.ContainsWindow(focus)) {
      target = BrowserId{panel.window_id()};
    }
  });
  return target;
}

bool PhiCoordinator::PageTakesKeys(HWND shell) const {
  // The page's keys arrive on a window of the hosted browser; one of our
  // own controls holding the Win32 focus (the address field) keeps them.
  wchar_t focus_class[32] = {};
  ::GetClassNameW(::GetFocus(), focus_class, 32);
  if (!framework_ || wcsncmp(focus_class, L"Chrome_", 7) != 0) {
    return false;
  }
  const BrowserId peek = FocusedPeekBrowser(shell);
  if (peek.valid()) {
    return framework_->IsPageFocused(peek.value);
  }
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->shell_hwnd() == shell) {
      const BrowserId browser = controller->active_browser_id();
      return browser.valid() && framework_->IsPageFocused(browser.value);
    }
  }
  return false;
}

bool PhiCoordinator::DismissPeeksForShell(HWND shell) {
  // Esc's window-level escapes, nearest first: the floating sidebar slid
  // in over the page (windows-native-ui.md §4.4), then the Peek cards.
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->shell_hwnd() != shell) {
      continue;
    }
    if (controller->CancelSidebarDrag()) {
      return true;  // §4.8: Esc cancels a lifted row first.
    }
    if (controller->DismissFolderPreview()) {
      return true;
    }
    if (controller->TuckFloatingSidebar()) {
      return true;
    }
  }
  return surface_coordinator_.DismissPeeksForShell(shell, nullptr);
}

bool PhiCoordinator::ExtensionsButtonScreenRect(int64_t window_id,
                                                RECT* rect) {
  PhiShellWindow* shell = registry_.ControllerForBrowser(BrowserId{window_id});
  return shell && shell->ExtensionsButtonScreenRect(rect);
}

void PhiCoordinator::OnExtensionsChanged(int64_t window_id) {
  PhiExtensionsPopover::RefreshOpen();
  // The address capsule's pinned-extension icons follow the same change
  // notification (a pin toggle, an install, an icon decode).
  for (PhiShellWindow* controller : registry_.Controllers()) {
    controller->RefreshFieldExtensions();
  }
}

void PhiCoordinator::OnContentFullscreenChanged(int64_t window_id,
                                                bool fullscreen) {
  const BrowserId browser{window_id};
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    shell->OnContentFullscreenChanged(browser, fullscreen);
  }
}

void PhiCoordinator::OnWindowGroupCloseDecided(uint64_t token, bool closing) {
  // The token is the slot that asked; it may be gone already (the browsers
  // closed and took the shell with them).
  if (PhiShellWindow* shell =
          ControllerForSlot(SlotId(static_cast<int64_t>(token)))) {
    shell->OnGroupCloseDecided(closing);
  }
}

bool PhiCoordinator::OnBrowserFullscreenExitHint(int64_t window_id,
                                                 const std::string& toast_id,
                                                 const std::string& message,
                                                 const std::string& keycap) {
  const BrowserId browser{window_id};
  PhiShellWindow* shell = registry_.ControllerForBrowser(browser);
  if (!shell || !shell->shell_hwnd() || message.empty()) {
    return false;  // Chromium's own bubble.
  }
  if (preferences_.SuppressBrowserFullscreenExitHint()) {
    return true;  // Opted out: no hint at all, and no bubble either.
  }
  // A background Space's browser must not put its hint over the Space on
  // screen.
  if (shell->active_browser_id() != browser) {
    return true;
  }
  // Holding Esc asks again with the same id: leave a toast that is still up
  // alone, so it keeps its original timeout.
  if (fullscreen_hint_toast_id_ == toast_id &&
      PhiToastShownOver(shell->shell_hwnd())) {
    return true;
  }
  fullscreen_hint_toast_id_ = toast_id;
  PhiShowToastWithAction(
      shell->shell_hwnd(), shell->CurrentPalette(),
      base::UTF8ToWide(message), std::wstring(), kFullscreenHintToastMs,
      PhiStr("browser.fullscreenHint.dontShowAgain"),
      [this] { preferences_.SetSuppressBrowserFullscreenExitHint(true); });
  return true;
}

void PhiCoordinator::OnBrowserFullscreenExitHintDismissed(
    int64_t window_id,
    const std::string& toast_id) {
  if (toast_id != fullscreen_hint_toast_id_) {
    return;
  }
  fullscreen_hint_toast_id_.clear();
  if (PhiShellWindow* shell =
          registry_.ControllerForBrowser(BrowserId{window_id})) {
    PhiDismissToast(shell->shell_hwnd());
  }
}

bool PhiCoordinator::OnHostedWindowShow(BrowserId browser, bool activate) {
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    return shell->PresentBrowser(browser, activate);
  }
  return false;
}

bool PhiCoordinator::OnHostedWindowFullscreen(BrowserId browser,
                                              bool fullscreen,
                                              const RECT& target) {
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    shell->SetShellFullscreen(browser, fullscreen, target);
    return true;
  }
  return false;
}

void PhiCoordinator::OnContentBoundsChanged(int64_t window_id) {
  const BrowserId browser{window_id};
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    shell->OnContentBoundsChanged(browser);
    // A reader over one split pane follows that pane: a divider drag, the
    // panes' first layout after a tab switch.
    surface_coordinator_.NoteContentLayoutChanged(shell->slot());
  }
}

void PhiCoordinator::OnTabSurfaceCaptured(int request_id,
                                          const unsigned char* bgra,
                                          int width,
                                          int height) {
  for (PhiShellWindow* shell : registry_.Controllers()) {
    if (shell->OnTabSurfaceCaptured(request_id, bgra, width, height)) {
      return;
    }
  }
}

void PhiCoordinator::OnTargetURLChanged(int64_t window_id, const char* url) {
  const BrowserId browser{window_id};
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    shell->OnTargetURLChanged(browser, base::UTF8ToWide(url ? url : ""));
  }
}

void PhiCoordinator::OnOmniboxResults(int64_t window_id, const char* json) {
  const BrowserId browser{window_id};
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    shell->OnOmniboxResults(browser, json ? json : "");
  }
}

void PhiCoordinator::OnImportCompleted(const char* source, bool success) {
  // One source of the running import finished (the Mac matches its
  // continuation by browser type the same way).
  const std::optional<PhiImportSource> done =
      PhiImportSourceFromKey(source ? source : "");
  if (!import_run_ || !import_run_->awaiting || !done ||
      *done != *import_run_->awaiting) {
    LOG(WARNING) << "[Import] completion for " << (source ? source : "?")
                 << " matches no running import; dropped";
    return;
  }
  if (import_run_->dispatching) {
    import_run_->early_result = success;  // RunNextImport takes it from here.
    return;
  }
  NoteImportSourceDone(*done, success);
}

void PhiCoordinator::OnPlaceholderModeChanged(int64_t window_id,
                                              bool entered) {
  // A reader panel holds exactly the reading surface. Losing it means the
  // reader is over — but this fork keeps a tabless browser ALIVE in
  // placeholder mode, so the panel would otherwise stay parented over the
  // origin's page showing a new-tab page instead of revealing the article.
  // Retire it. Deferred: this arrives from inside the tab removal that
  // caused it, and closing a browser from there trips
  // `!observers_.is_notifying_observers()`.
  const BrowserId browser{window_id};
  if (surface_coordinator_.DeferRetireOnPlaceholder(browser, entered)) {
    return;
  }
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    shell->OnPlaceholderModeChanged(browser, entered);
  }
}

void PhiCoordinator::OnRefreshNewTab(int64_t window_id) {
  // A Space URL rule re-homed a navigation that began on this window's new
  // tab: the tab is a new tab again, so its native page goes back to its
  // clean state (the Mac's resetToInitialState).
  if (PhiShellWindow* shell =
          registry_.ControllerForBrowser(BrowserId{window_id})) {
    shell->ResetNativeNtp();
  }
}

void PhiCoordinator::NoteWindowSnapshot(
    const phi_framework::WindowSnapshot& snapshot,
    phi_framework::WindowChangeReason reason) {
  const BrowserId browser = snapshot.window;
  // Read against the stored snapshot, before it is replaced. A close the
  // reopen's command may have overtaken (both in this snapshot): which one
  // Chromium reopened is not known, so the watch ends.
  if (NoteCloseRemovals(snapshot)) {
    reopen_watch_.reset();
  }
  const auto detach = StoredPanesToDetach(snapshot);
  // Stored first: everything below, and every controller rebuild this
  // posts, reads the model rather than the framework.
  window_model_.Update(snapshot);
  if (crash_offer_made_ && !crash_restore_in_flight_ &&
      PhiStickyToastShown() && framework_ &&
      !framework_->CanRestoreSkippedSession()) {
    // The user acknowledged the crash (a window or tab of their own opened
    // outside the blank startup windows): Chromium saves again and the
    // crashed session is no longer the one a restore would bring back.
    LOG(INFO) << "[PhiClient] crash restore: no longer restorable, offer "
                 "withdrawn";
    PhiDismissStickyToast();
  }
  NoteClearedTabs(snapshot);
  ForgetReopenedArchives(snapshot);
  NoteOpenedTabs(snapshot);
  for (const TabId pane : detach) {
    TagTab(browser, pane.value, "");
  }
  if (!detach.empty()) {
    registry_.InvalidateAll();
  }
  if (PhiKioskWindow* kiosk = registry_.Kiosk(browser)) {
    kiosk->RefreshState();
    return;
  }
  if (PhiSurfacePanel* panel = surfaces().Find(browser)) {
    // A surface's own browser: the only thing that can change in it is the
    // page (a reader's only page change that matters is leaving reader.html).
    panel->RefreshState();
    // The origin window's address field describes a presented peek's page
    // (PhiShellWindow::PageCommandBrowser): its nav state follows the
    // peek's own pushes, coalesced like the window's.
    if (panel->kind() == SidebarSurface::kPeek) {
      if (PhiShellWindow* origin = registry_.ControllerForBrowser(
              BrowserId{panel->origin_window_id()})) {
        origin->ScheduleRefresh();
      }
    }
    return;
  }
  if (reason != phi_framework::WindowChangeReason::kFaviconReady &&
      reason != phi_framework::WindowChangeReason::kPageColor &&
      reason != phi_framework::WindowChangeReason::kAudio) {
    // The surfaces over this window settle now (re-fit, show only over the
    // active tab, close when the origin left the strip) and stale pin tags
    // are folded: rule 1 already puts us after commit, on a fresh task,
    // once per window per flush, so there is nothing to defer for. A
    // favicon landing, a page colour or a tab's sound moves no rows and
    // needs neither.
    CanonicalizePinTags(browser);
    surface_coordinator_.UpdateReaderPanelsForWindow(browser);
  }
  if (PhiShellWindow* shell = registry_.ControllerForBrowser(browser)) {
    // Coalesced: the sidebar repaints once per turn.
    shell->ScheduleRefresh();
    // The shell switches Spaces on its own (ShowSpace) without telling the
    // owner; strip activity in the browser on screen is the next best
    // signal for which Space the user is in.
    if (!shell->is_agent() && !shell->is_incognito() &&
        shell->active_browser_id() == browser) {
      NoteActiveSpace(shell->active_space());
      // A user shell is up and showing content: whatever restore path ran
      // (an unfiltered replay, a fresh window, an armed replay whose eager
      // window arrived and disarmed the fallback) has nothing left to
      // report, and no receipt or timer will settle it.
      if (phase_ < AppPhase::kSettled) {
        SettleRestore("window");
      }
    }
  }
}

void PhiCoordinator::RetireBrowserWindow(BrowserId browser) {
  LOG(INFO) << "[PhiClient] OnBrowserWindowClosing windowId=" << browser.value;
  if (browser == onboarding_browser_) {
    onboarding_browser_ = BrowserId();
    if (onboarding_) {
      onboarding_->DetachBrowser();
    }
  }
  std::erase_if(split_group_origins_, [&](const auto& entry) {
    return entry.first.first == browser.value;
  });
  window_model_.Remove(browser);
  clear_tabs_.erase(browser.value);
  stored_pane_closes_.erase(browser.value);
  RetireClosingBrowser(browser);
  MaybeEnterClosing();
}

void PhiCoordinator::QuitForUpdate() {
  QuitApp("update");
}

void PhiCoordinator::RequestQuit() {
  QuitApp("exit");
}

void PhiCoordinator::QuitApp(const char* reason) {
  if (phase_ >= AppPhase::kClosing) {
    return;
  }
  LOG(INFO) << "[PhiClient] quitting the app (" << reason << ")";
  if (!CanUseBrowser()) {
    OnboardingClosed();  // Behind the gate the onboarding window is the app.
    return;
  }
  // The user's own close of one window is WM_CLOSE on its shell (Close
  // Window, the caption's close). A quit sends that to every shell and
  // Kiosk, so each saves and unwinds as it would by hand; the onboarding
  // window, if up over a usable browser, is dismissed. Chromium exits with
  // its last Browser (MaybeEnterClosing flushes the stores then).
  CloseOnboarding();
  // The Space the user is looking at is the one the next launch opens on;
  // the shells closing in map order must not overwrite it.
  PhiShellWindow* focused = FocusedUserController();
  if (focused) {
    NoteActiveSpace(focused->active_space());
  }
  // Every user window comes back on its own Space next launch (the Mac's
  // cold start lands each window group on its active Space): the record is
  // rebuilt from the windows as they stand, then frozen — the windows
  // closing one by one below never rewrite it (CollectRestoreGroups). A
  // hidden Space browser stays parked behind its window, so it is never an
  // extra window (PHI-2444; PHI-2317 used to forget the New-Tab-only ones
  // here, which a "Stay" prompt could not undo).
  RefreshRestoreRecord();
  closing_all_windows_ = true;  // A quit: the record stays as it is now.
  for (PhiShellWindow* controller : registry_.Controllers()) {
    ::PostMessageW(controller->shell_hwnd(), WM_CLOSE, 0, 0);
  }
  for (const BrowserId browser : window_model_.Browsers()) {
    if (PhiKioskWindow* kiosk = registry_.Kiosk(browser)) {
      ::PostMessageW(kiosk->hwnd(), WM_CLOSE, 0, 0);
    } else if (!registry_.IsBound(browser) && framework_) {
      // A browser no window of ours hosts (a shadow window, a surface whose
      // shell is already gone): the framework closes it directly.
      framework_->CloseBrowserWindow(browser.value);
    }
  }
  if (msg_hwnd_) {
    ::SetTimer(msg_hwnd_, kQuitAbandonTimer, kQuitAbandonMs, nullptr);
  }
}

void PhiCoordinator::OnQuitAbandonTimer() {
  if (msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kQuitAbandonTimer);
  }
  if (phase_ >= AppPhase::kClosing || !closing_all_windows_ ||
      registry_.UserControllers().empty()) {
    return;  // The quit went through, or is still unwinding its last window.
  }
  // A window refused to close (beforeunload "Stay"): Chrome clears its
  // trying-to-quit state then, and so does this. The record was only
  // frozen, never edited, by the quit: it is rebuilt from the windows still
  // open (those the quit did close are gone, as in Chrome), and windows
  // closed by hand from now on are closed for good again.
  LOG(INFO) << "[PhiClient] quit abandoned: a window stayed open";
  closing_all_windows_ = false;
  if (PhiShellWindow* focused = FocusedUserController()) {
    NoteActiveSpace(focused->active_space());
  }
  RefreshRestoreRecord();
}

void PhiCoordinator::MaybeEnterClosing() {
  if (phase_ >= AppPhase::kClosing || !window_model_.Browsers().empty() ||
      registry_.HasPending()) {
    return;
  }
  // No browser of any kind is left and none is on its way: Chromium exits
  // once its last Browser goes, and no WM_ENDSESSION accompanies that, so
  // flush here or the coalesced saves die with the timer. (A keep-alive —
  // a download prompt, a background extension — can keep the process up
  // past this point; the flush is then early but never wrong.)
  Transition(AppPhase::kClosing, "lastwindow");
  FlushForShutdown();
}

void PhiCoordinator::RemoveSlot(SlotId slot) {
  window_undo_.erase(slot.value);  // Closing a window drops its history.
  if (session_restore_) {
    session_restore_->NoteSlotGone(slot, /*closed_by_hand=*/false);
  }
  std::optional<PhiWindowRegistry::Slot> taken = registry_.Take(slot);
  if (!taken || !taken->controller) {
    return;
  }
  const HWND window = taken->controller->shell_hwnd();
  if (!window || PhiModalDepthFor(window) == 0) {
    return;  // `taken` destroys the controller here, as Remove did.
  }
  parked_controllers_.push_back(std::move(*taken));
  if (msg_hwnd_) {
    ::SetTimer(msg_hwnd_, kParkedControllersTimer, kParkedControllersRetryMs,
               nullptr);
  }
}

bool PhiCoordinator::RemoveKioskSafely(BrowserId browser) {
  PhiWindowRegistry::KioskPtr taken = registry_.TakeKiosk(browser);
  if (!taken) {
    return false;
  }
  const HWND window = taken->hwnd();
  if (window && PhiModalDepthFor(window) > 0) {
    parked_kiosks_.push_back(std::move(taken));
    if (msg_hwnd_) {
      ::SetTimer(msg_hwnd_, kParkedControllersTimer, kParkedControllersRetryMs,
                 nullptr);
    }
  }
  return true;  // Not parked: `taken` destroys the kiosk here.
}

void PhiCoordinator::ReleaseParkedControllers() {
  // The timer also fires inside the loop that parked a controller (a menu
  // dispatches WM_TIMER): only controllers whose loops are gone are freed.
  std::erase_if(parked_controllers_, [](const PhiWindowRegistry::Slot& slot) {
    const HWND window = slot.controller ? slot.controller->shell_hwnd() : nullptr;
    return !window || PhiModalDepthFor(window) == 0;
  });
  std::erase_if(parked_kiosks_, [](const PhiWindowRegistry::KioskPtr& kiosk) {
    const HWND window = kiosk ? kiosk->hwnd() : nullptr;
    return !window || PhiModalDepthFor(window) == 0;
  });
  if (parked_controllers_.empty() && parked_kiosks_.empty() && msg_hwnd_) {
    ::KillTimer(msg_hwnd_, kParkedControllersTimer);
  }
}

void PhiCoordinator::RetireClosingBrowser(BrowserId browser) {
  if (RemoveKioskSafely(browser)) {
    return;  // A Kiosk owns nothing else — no slot, no Space, no bookkeeping.
  }
  // A surface's own browser closing (its close chip, Esc, the reader's
  // surface tab removed, click-outside) is the whole teardown. Hand the
  // strip back to the origin, the way the Mac reveals the page the overlay
  // was covering, and repaint the row that carried the indicator.
  if (PhiSurfacePanel* panel = surfaces().Find(browser);
      panel && panel->kind() == SidebarSurface::kPeek &&
      phase_ < AppPhase::kClosing) {
    // The Mac's peek_view_ended: how it ended and how long it lived. A
    // close nobody announced is the page's own (window.close()); window
    // teardown reports nothing — the orphan sweep below detaches those
    // before their browsers close, and the app's own exit is gated out.
    const auto* peek = static_cast<const PhiPeekPanel*>(panel);
    const char* reason = peek->end_reason() ? peek->end_reason() : "page_closed";
    CaptureAnalytics(
        kAnalyticsModulePeek, kEventPeekEnded,
        PhiPeekEndedProperties(
            reason, static_cast<int>((::GetTickCount64() - peek->opened_tick()) /
                                     1000)));
  }
  if (const std::optional<PhiSurfaceRegistry::Origin> gone =
          surfaces().Detach(browser)) {
    if (framework_ && gone->hands_back_strip) {
      framework_->ActivateTabById(gone->origin_window_id.value,
                                  gone->origin_tab_id.value);
    }
    // Repaint by the origin WINDOW: the origin tab may be hidden in a pin or
    // bookmark cell, which no visible-row lookup would find — and when it
    // was already active, re-activating it raises no tab notification.
    // SPIKE: a closed Sidecar pane gives the page its width back.
    surface_coordinator_.UpdateReaderPanelsForWindow(gone->origin_window_id);
    if (PhiShellWindow* origin =
            registry_.ControllerForBrowser(gone->origin_window_id)) {
      origin->ScheduleRefresh();
    } else if (PhiShellWindow* shown =
                   WindowShowingTab(gone->origin_tab_id)) {
      shown->ScheduleRefresh();
    }
    return;
  }
  // An origin window is going: every surface over it goes with it. They are
  // browsers of their own, so nothing else would close them — and a
  // surviving panel browser keeps the whole process alive after the last
  // window is gone (the Mac's teardown*ForWindowClose, for BOTH kinds).
  std::vector<BrowserId> orphaned;
  for (PhiSurfacePanel* panel : surfaces().OverWindow(browser)) {
    orphaned.push_back(BrowserId{panel->window_id()});
  }
  for (const BrowserId panel_id : orphaned) {
    surfaces().Detach(panel_id);
    if (framework_) {
      framework_->CloseBrowserWindow(panel_id.value);
    }
  }
  // A shadow window closing (shadow.close, the keep-alive sweep, a crash)
  // drops its record; it had no presence to take down. An agent Space's
  // hidden window closing (via complete(), the user closing the surfaced
  // window, or a crash) drops its record — the skill learns the task ended
  // from its absence in the list. Both live in a slot of their own.
  const SlotId agent_slot = SlotId::OpenedBy(browser);
  if (agent_manager_.RetireHiddenWindow(browser)) {
    // The watch overlay may be bound to this shell: unhook it BEFORE the
    // controller (and its HWND) goes, or it keeps a dangling binding.
    if (PhiShellWindow* shell = registry_.Get(agent_slot)) {
      agent_manager_.HideOverlayBoundTo(shell);
    }
    RemoveSlot(agent_slot);  // Drops the browser's binding with it.
    UpdateSweepTimer();
    registry_.InvalidateUserSlots();
    return;
  }
  const std::optional<SlotId> slot = registry_.SlotFor(browser);
  if (!slot) {
    return;  // A browser no slot ever hosted (an unrequested stray).
  }
  registry_.Unbind(browser);
  PhiShellWindow* shell = registry_.Get(*slot);
  if (!shell) {
    return;
  }
  // The Space on screen as the window goes is what the next cold start
  // should rebuild first — noted before the controller can vanish. Not for
  // a window closing whole: RequestClose noted it once, and the Spaces the
  // slot falls back to as its browsers go one by one are no user choice.
  if (!shell->is_incognito() && !shell->closing()) {
    NoteActiveSpace(shell->active_space());
  }
  const std::string closed_space = shell->SpaceForBrowser(browser);
  const bool user_window = !shell->is_incognito() && !shell->is_agent();
  // The slot survives while any Space browser remains.
  if (!shell->ForgetBrowser(browser)) {
    // PHI-2444 (GitHub #39): a window closed by hand while another regular
    // window stays up is closed for good — the Mac's closed group. It
    // leaves the record now (written at once), and the windows its group
    // still had parked are offered to no other window; the next launch
    // drops them. The last window's close, and Exit, freeze the record
    // instead (CollectRestoreGroups refuses), so they keep everything.
    bool closed_by_hand = false;
    if (user_window && !closing_all_windows_ &&
        phase_ < AppPhase::kClosing) {
      for (PhiShellWindow* controller : registry_.UserControllers()) {
        if (controller->slot() != *slot && !controller->is_incognito() &&
            !controller->is_agent() && !controller->closing()) {
          closed_by_hand = true;
          break;
        }
      }
    }
    session_restore_->NoteSlotGone(*slot, closed_by_hand);
    RemoveSlot(*slot);
    if (closed_by_hand) {
      RefreshRestoreRecord();
      SaveNow(StoreDomain::kRestore);
    }
  } else if (user_window) {
    RefreshRestoreRecord();  // The window holds one Space browser fewer.
  }
  // An Incognito Space whose last browser went another way than its own
  // close (a script's window.close(), Chromium closing it) goes with it —
  // the Mac's reapIncognitoSpaceIfWindowless. Its own close already
  // dropped the entry.
  if (model::IsIncognitoSpaceId(closed_space) &&
      space_manager_->Find(closed_space)) {
    bool held = registry_.FindPendingSpace(SlotId(), closed_space) != nullptr;
    for (PhiShellWindow* controller : registry_.Controllers()) {
      held = held || controller->HasSpace(closed_space) ||
             registry_.FindPendingSpace(controller->slot(), closed_space);
    }
    if (!held) {
      space_manager_->RemoveIncognitoSpace(closed_space);
    }
  }
  PushSpaceMenu();  // A Space lost its window id.
}

bool PhiCoordinator::SwitchSlotToSpace(
    SlotId slot,
    const std::string& space_id,
    bool* pending,
    bool* cold,
    const std::vector<std::string>* reopen_urls) {
  PhiShellWindow* shell = ControllerForSlot(slot);
  const Space* space = space_manager_->Find(space_id);
  if (!shell || !space) {
    return false;
  }
  // An incognito window has no Spaces, and a hidden agent shell switches
  // through the agent manager: neither takes a user Space switch (it
  // hijacked a lone incognito window for Ctrl+Alt+N).
  if (shell->is_incognito() || shell->is_agent()) {
    return false;
  }
  if (shell->HasSpace(space_id)) {
    const bool ok = shell->ShowSpace(space_id);
    if (ok) {
      if (!shell->is_agent()) {
        NoteActiveSpace(space_id);
      }
      PushSpaceMenu();  // The visible-Space routing map changed.
    }
    return ok;
  }
  if (!framework_) {
    return false;
  }
  // What OnBrowserWindowCreated does with the browser when it arrives.
  PendingCreation creation;
  creation.slot = shell->slot();
  creation.space_id = space_id;
  if (reopen_urls) {
    creation.open_urls = *reopen_urls;
  }
  if (cold) {
    *cold = true;
  }
  return RequestSpaceBrowser(std::move(creation), pending);
}

bool PhiCoordinator::RequestSpaceBrowser(PendingCreation creation,
                                         bool* pending) {
  const Space* space = space_manager_->Find(creation.space_id);
  if (!framework_ || !space) {
    if (creation.pending_reply_id) {
      dispatcher().CompletePendingReply(creation.pending_reply_id,
                                        kCreateFailedReply);
    }
    return false;
  }
  const std::string space_id = creation.space_id;
  if (pending) {
    *pending = true;
  }
  // Already asked for: a second switch before the browser arrives must not
  // ask for a second browser (the doubled-Space bug of the single-flight
  // globals). Anything new to open rides on the request in flight, and so
  // does a waiting reply when the request in flight has none.
  PendingCreation* in_flight =
      registry_.FindPendingSpace(creation.slot, space_id);
  if (!in_flight) {
    // A parked window rebuilding for it (a deferred rebuild while its
    // profile loads) is in flight too.
    in_flight = registry_.FindPendingGhostSpace(creation.slot, space_id);
  }
  if (in_flight) {
    in_flight->open_urls.insert(in_flight->open_urls.end(),
                                creation.open_urls.begin(),
                                creation.open_urls.end());
    if (creation.pending_reply_id) {
      if (in_flight->pending_reply_id) {
        dispatcher().CompletePendingReply(creation.pending_reply_id,
                                          kCreateFailedReply);
      } else {
        in_flight->pending_reply_id = creation.pending_reply_id;
      }
    }
    return true;
  }
  // LAZY RESTORE: this Space may exist only as a PARKED window from the
  // previous session. Rebuild that window rather than spawning a fresh one —
  // the session file still describes the parked one, so a fresh window would
  // stand beside it as a doubled Space. A materialized window is announced
  // with the PREVIOUS session's id rather than a token, so that id keys the
  // pending record — filed BEFORE the call, which may announce inside it.
  if (const PhiGhostSpaces::Ghost* parked =
          session_restore_->ParkedFor(creation.slot, space_id)) {
    // This window's own parked window of the Space (its saved group's),
    // else an unclaimed group's (PhiSessionRestore::ParkedFor).
    const std::string profile = parked->window.profile;
    const BrowserId window_id = parked->window.window_id;
    creation.profile_id = profile;
    creation.deadline_tick = ::GetTickCount64() + kCreateTimeoutMs;
    creation.materialized_ghost = true;
    registry_.AddPendingGhost(window_id, creation);
    UpdateSweepTimer();
    const int outcome = framework_->MaterializeGhostWindow(
        profile.c_str(), static_cast<int>(window_id.value));
    switch (outcome) {
      case 0:  // Materialized: the window arrives via OnBrowserWindowCreated.
        // Held rather than dropped until it does: for a profile that was
        // not loaded the rebuild comes later and can still fail
        // (OnGhostWindowRebuildFailed), and a dropped record would make the
        // next switch open a fresh window beside the parked one.
        session_restore_->AwaitRebuild(window_id);
        return true;
      case 2:
        // No such ghost — nothing will ever satisfy this. DROP the record,
        // or the Space stays pinned on a materialization that cannot
        // succeed, and fall through to spawning it fresh.
        registry_.TakePendingGhost(window_id);
        session_restore_->ClearParked(window_id);
        break;
      default:
        // Refused FOR NOW (profile still loading, a replay in flight). KEEP
        // the record so the next switch retries; spawning instead would
        // double the Space.
        registry_.TakePendingGhost(window_id);
        UpdateSweepTimer();
        if (pending) {
          *pending = false;
        }
        if (creation.pending_reply_id) {
          dispatcher().CompletePendingReply(creation.pending_reply_id,
                                            kCreateFailedReply);
        }
        return false;
    }
  }
  // First visit: ask for this Space's browser IN ITS PROFILE; the request
  // attaches it to the slot when it arrives (a cold profile loads first).
  // An Incognito Space's browser is the shared incognito-Space session.
  const RequestToken token = RequestCreation(
      phi_framework::WindowKind::kSpace, space->profile_id,
      /*incognito=*/model::IsIncognitoSpaceId(space_id), BrowserId(),
      std::move(creation));
  if (!token.valid() && pending) {
    *pending = false;
  }
  return token.valid();
}

BrowserId PhiCoordinator::BrowserForSpace(const std::string& space_id) const {
  if (space_id.empty()) {
    return BrowserId();
  }
  // Only the Space's own user-facing windows count: an agent or shadow
  // shell nominally adopts the DEFAULT Space as its first Space, and
  // resolving that here listed the agent's tabs under the user's Space —
  // or landed the user's tab in an invisible window (the Mac's a4e46767).
  const bool agent_space = PhiIsAgentSpaceId(space_id);
  for (PhiShellWindow* controller : registry_.Controllers()) {
    if (controller->is_agent() && !agent_space) {
      continue;
    }
    // Nor an incognito WINDOW: it nominally holds the default Space too,
    // and a regular Space's tab must never resolve into it.
    if (controller->is_incognito()) {
      continue;
    }
    const BrowserId browser = controller->BrowserIdForSpace(space_id);
    if (browser.valid()) {
      return browser;
    }
  }
  return BrowserId();
}

PhiShellWindow* PhiCoordinator::FocusedUserController() {
  // Regular windows only: what callers do with it (open a Space or a page,
  // present a Space form) must never land in an incognito window.
  const std::vector<PhiShellWindow*> controllers = registry_.UserControllers();
  const HWND foreground = ::GetForegroundWindow();
  for (PhiShellWindow* controller : controllers) {
    if (foreground && controller->shell_hwnd() == foreground) {
      return controller;
    }
  }
  if (controllers.size() < 2) {
    return controllers.empty() ? nullptr : controllers.front();
  }
  // Another application is in front: a file double-clicked in Explorer, a
  // link clicked in another app. The window the user left last is the one
  // highest in the z-order (activating a window raises it); registry order
  // is only creation order, and its first window sent those opens to the
  // first window's Space whatever the user was in.
  struct Search {
    const std::vector<PhiShellWindow*>* controllers;
    PhiShellWindow* found = nullptr;
  } search{&controllers};
  ::EnumWindows(
      [](HWND hwnd, LPARAM param) -> BOOL {
        auto* s = reinterpret_cast<Search*>(param);
        for (PhiShellWindow* controller : *s->controllers) {
          if (controller->shell_hwnd() == hwnd) {
            s->found = controller;
            return FALSE;  // Top-down: the first match is the topmost.
          }
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&search));
  return search.found ? search.found : controllers.front();
}

}  // namespace phi_client

namespace phi_client {

// --- PHI-2501: the skipped post-crash restore --------------------------------
// The framework restores the session after an unclean exit, but skips that
// restore when an earlier run began one less than two minutes before this
// process started (a session that crashes the browser must not be restored
// on every launch). Each profile then opens one blank window and keeps its
// crashed session, unacknowledged. The client cleans up the blank windows and
// offers the restore the guard skipped; the user's choice is no crash loop.
// macOS Phi has no counterpart: there the tabs are left in Recently Closed.

void PhiCoordinator::OnPostCrashRestoreSkipped(const std::string& profile_id) {
  LOG(INFO) << "[PhiClient] crash restore: skipped by the framework for '"
            << profile_id << "'";
  if (crash_offer_made_ || profile_id.empty()) {
    return;  // Once per run; a profile opened later is not the launch's.
  }
  crash_skipped_profiles_.insert(profile_id);
  if (msg_hwnd_) {
    // Each profile's launch reports on its own; the offer waits for the last
    // one's blank window.
    ::SetTimer(msg_hwnd_, kCrashOfferTimer, kCrashOfferDelayMs, nullptr);
  }
}

bool PhiCoordinator::IsBlankStartupWindow(BrowserId browser) const {
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
  if (!snapshot || snapshot->incognito) {
    return false;
  }
  for (const phi_framework::TabSnapshot& tab : snapshot->tabs) {
    if (!tab.url.empty() && !PhiNewTabPage::IsNewTabUrl(tab.url) &&
        tab.url != "about:blank") {
      return false;
    }
  }
  return true;
}

void PhiCoordinator::OfferSkippedCrashRestore() {
  if (crash_offer_made_ || crash_skipped_profiles_.empty()) {
    return;
  }
  if (phase_ < AppPhase::kSettled && msg_hwnd_) {
    // The launch is still bringing its windows up: wait for it.
    ::SetTimer(msg_hwnd_, kCrashOfferTimer, kCrashOfferDelayMs, nullptr);
    return;
  }
  crash_offer_made_ = true;
  if (phase_ >= AppPhase::kClosing || !CanUseBrowser() || !framework_ ||
      !framework_->CanRestoreSkippedSession()) {
    LOG(INFO) << "[PhiClient] crash restore: nothing to offer (phase "
              << static_cast<int>(phase_) << ", browser "
              << CanUseBrowser() << ")";
    return;
  }
  // The user's windows, the startup browser (the lowest id) first.
  std::vector<std::pair<BrowserId, PhiShellWindow*>> windows;
  for (PhiShellWindow* shell : registry_.UserControllers()) {
    if (shell && shell->shell_hwnd() && shell->active_browser_id().valid()) {
      windows.emplace_back(shell->active_browser_id(), shell);
    }
  }
  std::sort(windows.begin(), windows.end(),
            [](const auto& a, const auto& b) {
              return a.first.value < b.first.value;
            });
  if (windows.empty()) {
    return;
  }
  // The startup profile's window stays: the default Space's profile, which
  // Phi starts Chromium in (phi_startup_profile.h); failing that the first
  // window. Chromium builds the profiles' windows in last-active order, so
  // the first window is not always that profile's. The other profiles' blank
  // windows go: they hold nothing, and the restore brings each profile's own
  // windows back.
  std::string startup_profile;
  if (const model::Space* space =
          space_manager_->Find(space_manager_->DefaultSpaceId())) {
    startup_profile = space->profile_id;
  }
  const PhiShellWindow* keep = nullptr;
  BrowserId keep_browser;
  for (const auto& [browser, shell] : windows) {
    const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
    if (snapshot && snapshot->profile_id == startup_profile) {
      keep = shell;
      keep_browser = browser;
      break;
    }
  }
  if (!keep) {
    keep = windows.front().second;
    keep_browser = windows.front().first;
  }
  const phi_framework::WindowSnapshot* kept = window_model_.Get(keep_browser);
  crash_startup_profile_ = kept ? kept->profile_id : std::string();
  crash_blank_windows_.clear();
  int closed = 0;
  for (const auto& [browser, shell] : windows) {
    if (!IsBlankStartupWindow(browser)) {
      continue;
    }
    if (shell == keep) {
      crash_blank_windows_.push_back(browser);
      continue;
    }
    const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
    if (snapshot && snapshot->profile_id != crash_startup_profile_ &&
        crash_skipped_profiles_.count(snapshot->profile_id)) {
      LOG(INFO) << "[PhiClient] crash restore: closing the blank window "
                << browser.value << " of '" << snapshot->profile_id << "'";
      framework_->CloseBrowserWindow(browser.value);
      ++closed;
    }
  }
  LOG(INFO) << "[PhiClient] crash restore: offering in window "
            << keep_browser.value << " (profile '"
            << crash_startup_profile_ << "', " << closed
            << " blank window(s) closed)";
  PhiShowStickyToast(
      keep->shell_hwnd(), keep->CurrentPalette(),
      PhiStr("crashRestore.title"), PhiStr("crashRestore.message"),
      PhiStr("crashRestore.restore"), [this] { RestoreSkippedCrashSession(); },
      PhiStr("crashRestore.notNow"),
      [] { LOG(INFO) << "[PhiClient] crash restore: declined"; });
}

void PhiCoordinator::RestoreSkippedCrashSession() {
  if (crash_restore_in_flight_ || phase_ >= AppPhase::kClosing ||
      !framework_ || !session_restore_) {
    return;
  }
  if (!framework_->CanRestoreSkippedSession()) {
    LOG(INFO) << "[PhiClient] crash restore: asked, no longer restorable";
    if (PhiShellWindow* shell = FirstUserController();
        shell && shell->shell_hwnd()) {
      PhiShowToast(shell->shell_hwnd(), shell->CurrentPalette(),
                   PhiStr("crashRestore.unavailable"));
    }
    return;
  }
  LOG(INFO) << "[PhiClient] crash restore: restoring";
  crash_restore_in_flight_ = true;
  session_restore_->BeginSkippedCrashRestore(crash_startup_profile_);
}

void PhiCoordinator::FinishSkippedCrashRestore() {
  crash_restore_in_flight_ = false;
  // The kept blank window goes once the restore brought another user window
  // up; with none (nothing came back) it stays, so the app keeps a window.
  std::vector<BrowserId> blank;
  for (BrowserId browser : crash_blank_windows_) {
    if (window_model_.Has(browser) && IsBlankStartupWindow(browser)) {
      blank.push_back(browser);
    }
  }
  crash_blank_windows_.clear();
  int others = 0;
  for (PhiShellWindow* shell : registry_.UserControllers()) {
    if (shell && shell->shell_hwnd() &&
        std::find(blank.begin(), blank.end(), shell->active_browser_id()) ==
            blank.end()) {
      ++others;
    }
  }
  LOG(INFO) << "[PhiClient] crash restore: settled, " << others
            << " restored window(s), " << blank.size() << " blank";
  if (others == 0) {
    return;
  }
  for (BrowserId browser : blank) {
    framework_->CloseBrowserWindow(browser.value);
  }
}

}  // namespace phi_client
