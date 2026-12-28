// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_COORDINATOR_H_
#define PHIBROWSER_WIN_CLIENT_PHI_COORDINATOR_H_

#include <windows.h>

#include <cstdint>
#include <deque>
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
#include "chrome/browser/phinomenon/phi_framework/phi_window_snapshot.h"
#include "client/phi_account_storage.h"
#include "client/phi_data_core_native_profiles.h"
#include "client/phi_data_core_ui_session.h"
#include "client/phi_data_core_tab_reader.h"
#include "client/phi_data_core_session_binding.h"
#include "client/phi_data_core_ui_mailbox.h"
#include "client/phi_data_core_browser_host.h"
#include <thread>
#include "client/phi_agent_space_manager.h"
#include "client/phi_chromium_sync.h"
#include "client/phi_sync_key_service.h"
#include "client/phi_content_blocking.h"
#include "client/phi_sync_launch_metrics.h"
#include "client/phi_arc_migration.h"
#include "client/phi_import_window.h"
#include "client/phi_migration_window.h"
#include "client/phi_sync_setup_window.h"
#include "client/phi_control_server.h"
#include "client/phi_client_analytics.h"
#include "client/phi_credential_service.h"
#include "client/phi_kiosk_window.h"
#include "client/phi_notification_cards.h"
#include "client/phi_peek_panel.h"
#include "client/phi_emoji.h"
#include "client/phi_prompt.h"
#include "client/phi_reader_panel.h"
#include "client/phi_surface_coordinator.h"
#include "client/phi_account_feedback.h"
#include "client/phi_onboarding_window.h"
#include "client/phi_feedback_window.h"
#include "client/phi_folio.h"
#include "client/phi_site_preview_store.h"
#include "client/phi_settings_window.h"
#include "client/phi_url_router.h"
#include "client/phi_app_model.h"
#include "client/phi_session_restore.h"
#include "client/phi_framework_dispatcher.h"
#include "client/phi_keyboard_accelerators.h"
#include "client/phi_local_store.h"
#include "client/phi_preferences.h"
#include "client/phi_profile_service.h"
#include "client/phi_space_manager.h"
#include "client/phi_space_undo.h"
#include "client/phi_store.h"
#include "client/phi_tab_store.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"
#include "client/phi_window_model.h"
#include "client/phi_window_registry.h"

namespace phi_client {

class PhiTabArchive;

class PhiControlDispatcher;
class PhiMetricsConsentWatch;

// The client's implementation of the framework delegate — the Windows twin of
// the Mac PhiChromiumCoordinator. Registered with the framework before
// ChromeMain; the framework calls it back on the browser UI thread.
//
// Phase 4 (docs/architecture-review.md §3.4) is turning it into a
// composition root over services: PhiPreferences, PhiSpaceManager and
// PhiUrlRouter own their domains, stores and invariants; the coordinator
// wires them (their Host/Observer seams below), keeps the app operations
// that span several of them, and still implements the shell's and the
// settings window's host interfaces by forwarding.
class PhiCoordinator : public SidebarHost,
                       public SpacesHost,
                       public ChromePrefsHost,
                       public AgentHost,
                       public WindowHost,
                       public PhiSettingsHost,
                       public PhiPreferences::Observer,
                       public PhiSpaceManager::Observer,
                       public PhiSpaceManager::Host,
                       public PhiUrlRouter::Host,
                       public PhiKeyboardAccelerators::Host,
                       public PhiAccountAndFeedback::Host,
                       public PhiOnboardingWindow::Host,
                       public PhiCredentialService::Host,
                       public PhiSessionRestore::Host,
                       public PhiProfileService::Host,
                       public PhiSyncSetupWindow::Host,
                       public PhiImportWindow::Host,
                       public PhiArcMigration::Host,
                       public PhiMigrationWindow::Host,
                       public PhiSurfaceCoordinator::Host,
                       public PhiAgentSpaceManager::Host,
                       public PhiFolio::Host,
                       public PhiSitePreviewStoreDelegate {
 public:
  PhiCoordinator();
  ~PhiCoordinator() override;

  PhiCoordinator(const PhiCoordinator&) = delete;
  PhiCoordinator& operator=(const PhiCoordinator&) = delete;

  // The app's lifecycle (docs/architecture-review.md §3.4), strictly
  // forward. Each phase names what the coordinator may rely on:
  //   kBooting        OnFrameworkReady is running; no store is loaded.
  //   kStoresLoaded   every client store is in memory; safe to answer the
  //                   cold-start restore plan.
  //   kRestorePlanned OnColdStartRestorePlan answered (armed or not).
  //   kRestoring      the first window or the first park receipt landed.
  //   kSettled        the restore's verdict is in: orphan ghosts dropped,
  //                   the no-window rescue decided.
  //   kRunning        steady state (folded onto kSettled immediately).
  //   kClosing        the session is ending or the last window went.
  //   kFlushed        FlushForShutdown ran; every store is on disk.
  // The value order IS the allowed order: Transition refuses to move back.
  enum class AppPhase {
    kBooting,
    kStoresLoaded,
    kRestorePlanned,
    kRestoring,
    kSettled,
    kRunning,
    kClosing,
    kFlushed,
  };
  AppPhase phase() const { return phase_; }
  static const char* AppPhaseName(AppPhase phase);

  // --- The framework's callbacks --------------------------------------------
  // Reached through PhiFrameworkDispatcher, which is the delegate: it holds
  // no state and forwards each callback to the service that owns the domain
  // (docs/architecture-review.md §3.4). What is left here is what the
  // coordinator itself owns — the bootstrap, the creation switch, the
  // window-facing relays and the analytics ring.
  void OnFrameworkReady(phi_framework::PhiFramework* framework,
                        const char* user_data_dir_utf8);
  // Pushes the client's per-profile mirrors (restore-on-startup) into the
  // profile that just loaded, and the global ones (peek, display language)
  // once, on the first load — the ONE place the framework learns them, so
  // no path that happens to load a profile has to remember to.
  void OnProfileLoaded(const char* profile_id);
  // Delivered INSIDE Browser::Create (contract rule 2): adopts the HWND by
  // `creation.kind`, matching a requested window to what RequestCreation
  // filed under its token. Creates and closes no browsers. The dispatcher
  // has already captured the struct into a value.
  void AdoptCreatedWindow(const phi_framework::WindowCreation& creation);
  void RetireBrowserWindow(BrowserId browser);
  // The ONE strip/nav/split/group notification the client consumes (the
  // legacy OnTabsChanged that follows it is left unimplemented): stores the
  // snapshot in window_model_, settles the surfaces over the window and
  // posts the slot's rebuild. Delivered under contract rule 1, so the
  // framework may be called from inside it.
  void NoteWindowSnapshot(const phi_framework::WindowSnapshot& snapshot,
                          phi_framework::WindowChangeReason reason);
  void OnTargetURLChanged(int64_t window_id, const char* url);
  void OnOmniboxResults(int64_t window_id, const char* json);
  void OnImportCompleted(const char* source, bool success);
  void OnPlaceholderModeChanged(int64_t window_id, bool entered);
  // Undo Close brought back every member of the window close `close_id`
  // (PHI-2287): later windows no longer join its slot.
  void OnWindowCloseSetSettled(const std::string& close_id);
  void OnRefreshNewTab(int64_t window_id);
  void OnContentFullscreenChanged(int64_t window_id, bool fullscreen);
  // The answer to a window's CloseBrowserWindowGroup (token = its slot).
  void OnWindowGroupCloseDecided(uint64_t token, bool closing);
  // Chromium's browser fullscreen exit hint, shown as a toast over the
  // window; true = taken (Chromium keeps its own bubble down).
  bool OnBrowserFullscreenExitHint(int64_t window_id,
                                   const std::string& toast_id,
                                   const std::string& message,
                                   const std::string& keycap);
  void OnBrowserFullscreenExitHintDismissed(int64_t window_id,
                                            const std::string& toast_id);
  // A key-down the focused page left unhandled; true when a shortcut took it.
  bool OnUnhandledPageKey(int vk, bool ctrl, bool shift, bool alt) {
    return accelerators_ && accelerators_->OnUnhandledPageKey(
                                static_cast<UINT>(vk), ctrl, shift, alt);
  }
  // PHI-2501 (framework ABI 20): the framework's startup guard against a
  // crash loop skipped the restore of `profile_id` after an unclean exit, so
  // it opened a blank window. Once the launch settles the client keeps the
  // startup profile's blank window, closes the other profiles' blank ones,
  // and offers "Restore windows" (OfferSkippedCrashRestore).
  void OnPostCrashRestoreSkipped(const std::string& profile_id);
  // One of Phi's rows on the page's right-click menu (PHI-2099): "folio.save",
  // "capture.area" or "capture.page". True when it was one of those.
  bool OnPageMenuCommand(std::string_view command) {
    return accelerators_ && accelerators_->RunPageMenuCommand(command);
  }
  bool OnHostedWindowShow(BrowserId browser, bool activate);
  bool OnHostedWindowFullscreen(BrowserId browser,
                                bool fullscreen,
                                const RECT& target);
  void OnContentBoundsChanged(int64_t window_id);
  // A page's pixels the comfortable Space slide asked for
  // (PhiShellWindow::StartSlideCapture): to the shell whose request it is.
  void OnTabSurfaceCaptured(int request_id,
                            const unsigned char* bgra,
                            int width,
                            int height);
  void OnExtensionsChanged(int64_t window_id);
  // The puzzle button of the shell hosting `window_id`, in screen px — the
  // anchor Chromium asks for before it shows an extension bubble. False
  // without a shell or with the button off the layout.
  bool ExtensionsButtonScreenRect(int64_t window_id, RECT* rect);
  void OnShowFeedbackRequested();
  void OnTabDistillable(int64_t window_id, int tab_id, bool distillable);
  // A tab the user opened from a link (PhiFrameworkDelegate::
  // OnUserOpenedLinkTab): the hosting slot may group it with its opener.
  void OnUserOpenedLinkTab(int64_t window_id,
                           int64_t tab_id,
                           int64_t opener_tab_id,
                           const std::string& opener_search_terms);
  void OnExtensionMessage(const char* request_id,
                          const char* sender_id,
                          const char* type,
                          const char* payload_json);
  // One phi_analytics event as it crossed the framework boundary, into the
  // ring below.
  void RecordAnalyticsEvent(const char* module,
                            const char* event_name,
                            const char* properties_json);
  // The client's OWN events (phi_client_analytics.h): the same path as the
  // framework's, so the harness ring and the collector see one stream.
  void CaptureAnalytics(const char* module,
                        const char* event_name,
                        base::DictValue properties) override;
  // The Mac's first_time_action: `action` succeeded — captured the FIRST
  // time only, per user data directory (PhiFirstTimeActions).
  void NoteFirstTimeAction(const char* action);
  void RequestBrowserImport() override;
  // PhiImportWindow::Host — the Mac's BrowserDataImporter.startImportData.
  bool StartBrowserImport(const PhiImportRequest& request) override;
  bool BrowserImportRunning() const override;
  // "Migrate from Arc…" (PHI-2342, phi_coordinator_arc_migration.cc).
  void RequestArcMigration() override;
  bool ArcMigrationRunning() const override;
  // The current account's last Arc migration report, for
  // agentSpace.migration.status (empty when none ran this session).
  base::DictValue ArcMigrationLastReport() const;
  bool ArcMigrationAvailable() const override;
  // The framework delegate itself: the client's ONE entry point from the
  // browser, handed to the framework by PhiClientCreateDelegate.
  PhiFrameworkDispatcher& framework_dispatcher() {
    return framework_dispatcher_;
  }

  // --- Reader View and Peek -------------------------------------------------
  // The surfaces service (docs/architecture-review.md §3.4) and the seams
  // the panels, the settings window and the verb ladder reach it through.
  PhiSurfaceCoordinator& surface_coordinator() { return surface_coordinator_; }
  PhiReaderBridge& reader() { return surface_coordinator_.reader(); }
  PhiFolio& folio() { return folio_; }
  // The window whose ON-SCREEN browser holds `tab_id` (by the model, so a
  // tab hidden in a pin or bookmark cell still counts), or null when the
  // tab is not on screen anywhere (a background Space, or a tab already
  // gone). PhiSurfaceCoordinator::Host.
  PhiShellWindow* WindowShowingTab(TabId tab_id) override;
  // Closes every surface of `kind` (kContent = all kinds) attached to the
  // tab: the panel browsers close, and OnBrowserWindowClosing forgets them.
  void CloseSurfacesForOrigin(TabId origin_tab_id,
                              SidebarSurface kind = SidebarSurface::kContent,
                              const char* peek_end_reason = "closed",
                              bool hands_back_strip = true) {
    surface_coordinator_.CloseSurfacesForOrigin(origin_tab_id, kind,
                                                peek_end_reason,
                                                hands_back_strip);
  }
  // A link inside the reading surface navigated it away from reader.html:
  // hand `url` back to the origin window as a normal tab and drop the panel.
  // (PhiReaderPanel's seam.)
  void ExpandReaderPanelIntoTab(int64_t panel_window_id,
                                const std::string& url) {
    surface_coordinator_.ExpandReaderPanelIntoTab(panel_window_id, url);
  }

  // The control plane: the /phi-agent verb ladder, peer consent and the
  // deferred replies (docs/architecture-review.md §3.4). Built in
  // OnFrameworkReady, before the pipe server starts; the client's own UI
  // still calls verbs through it (ExecuteControlOnUi, ControlCaller::
  // kInternal) and the creation/reader paths answer deferred replies
  // through it (CompletePendingReply).
  PhiControlDispatcher& dispatcher() { return *dispatcher_; }
  PhiControlServer& control_server() { return control_server_; }

  // What a shell is constructed with: the five interfaces this coordinator
  // implements, as one struct. It outlives every controller, so the
  // pointers are non-owning.
  ShellServices SlotServices() {
    return ShellServices{this, this, this, this, this};
  }

  // The shell's five services — SidebarHost, SpacesHost, ChromePrefsHost,
  // AgentHost and WindowHost (called on the UI thread by a slot). The
  // coordinator is the composition root, so it implements all five and
  // forwards each to the service that owns it; a shell is handed
  // SlotServices() and each of its components only the ones it calls
  // (docs/architecture-review.md §3.5).
  std::vector<PhiSpaceView> Spaces() const override;
  void RequestSwitchSpace(int64_t slot, const std::string& space_id) override;
  void RequestNewWindow(int64_t slot) override;
  void NoteAppActivation(bool active) override;
  void NoteUserSpaceSwitched() override;
  std::vector<PhiAgentPipView> AgentSpaces(int64_t slot) const override;
  void RequestWatchAgentSpace(const std::string& task_id,
                              int64_t watcher_slot) override;
  void RequestLeaveWatchedAgentSpace(const std::string& space_id) override;
  void OnAgentBrowserReturned(const std::string& task_id,
                              HWND child) override;
  void RequestAgentTakeControl(const std::string& task_id) override;
  void RequestAgentHandBack(const std::string& task_id) override;
  void RequestAgentFinish(const std::string& task_id) override;

  void RequestCreateSpace(int64_t slot, bool new_profile) override;
  void RequestNewIncognitoSpace(int64_t slot) override;
  void RequestCloseIncognitoSpace(const std::string& space_id) override;
  // WindowHost's account seam (the sidebar's profile button); RequestSignIn
  // is PhiSettingsHost's as well.
  bool AccountInfo(std::string* name, std::string* email) const override;
  bool AccountSigningIn() const;
  bool AccountIsGuest() const override;
  bool AccountSignedInForNewTabPage() const override;
  const std::vector<uint8_t>& AccountAvatarCircle(int px) override;
  void RequestSignIn() override;
  void RequestSignOut() override;

  // --- Browser access: the onboarding gate (docs/login-port.md §8) --------
  // The Mac's BrowserAccessState. Login required = no shell is shown; the
  // onboarding window is the only window up.
  enum class Access { kLoginRequired, kGuest, kSignedIn };
  Access access() const { return access_; }
  PhiOnboardingWindow* onboarding() { return onboarding_.get(); }
  bool CanUseBrowser() const { return access_ != Access::kLoginRequired; }
  // PhiOnboardingWindow::Host:
  void OnboardingSignIn() override;
  void OnboardingCancelSignIn() override;
  void OnboardingContinueAsGuest(bool share_metrics) override;
  void OnboardingSetPhase(int phase) override;
  bool CanFinishOnboarding() override;
  void OnboardingFinished(bool share_metrics) override;
  void OnboardingClosed() override;
  void OnboardingOpenLink(const std::string& url) override;
  void OnboardingFocusBrowser(BrowserId browser) override;
  void RequestDefaultBrowser() override;
  PhiLayoutMode LayoutMode() const override;
  void RequestLayoutMode(PhiLayoutMode mode) override;
  const PhiPalette& Palette() const override;
  const PhiPalette& PaletteForSlot(int64_t slot) const override;
  const PhiPalette& PaletteForSpace(
      const std::string& space_id) const override;

  // Opens `url` as a foreground tab in the first shell window and raises it —
  // how a Kiosk window hands its page over when the user expands it.
  void OpenUrlInMainWindow(const std::string& url);
  // Routes the Kiosk `kiosk`'s page `url` into `space_id` — its Space menu —
  // and closes the Kiosk once the page has opened there. May tear the Kiosk
  // down before it returns.
  void MoveKioskPageToSpace(BrowserId kiosk,
                            const std::string& space_id,
                            const std::string& url);
  // The Space a Kiosk offers to hand its page to: the main window's ACTIVE
  // Space, the Space holding the default role when no window is up — the
  // Mac's KioskSpaceMenuTargetResolver.primarySpace.
  std::string KioskTargetSpaceId() const;
  // An OFF-THE-RECORD Kiosk's hand-over target: the first Incognito Space,
  // created when there is none. Never a regular Space.
  std::string KioskIncognitoSpaceId();
  void RequestSettings() override;
  void RequestQuit() override;
  void RequestUrlRulesEditor(HWND anchor) override;
  void RequestAbout(HWND anchor) override;
  // PhiSettingsHost + PhiSyncSetupWindow::Host (the same answer for both).
  PhiSyncKeyService* SyncKeys() override;
  void RequestSyncSetup(HWND anchor) override;
  // PhiSyncSetupWindow::Host:
  void SyncSetupCreateProfile(const std::string& display_name) override;
  bool SyncProfileNameExists(const std::string& display_name) override;
  void SyncSetupClosed() override;
  void RequestFeedback(int64_t slot,
                       const PhiFeedbackContext& context) override;
  void RequestSpaceIconPicker(const std::string& space_id) override;

  void RequestCreateProfileForSpaceForm(int64_t slot,
                                        const std::string& name) override;
  bool RequestCreateSpaceWithOptions(int64_t slot,
                                            const PhiNewSpaceSpec& spec,
                                            const char* surface) override;
  bool RequestCreateSpaceInBackground(int64_t slot,
                                             const PhiNewSpaceSpec& spec,
                                             const char* surface) override;
  int64_t SlotAtScreenPoint(POINT screen, int64_t exclude_slot) const override;
  bool RequestDropTabOnWindow(int64_t source_slot,  // tab ids
                              int index,
                              int b_index,
                              int64_t target_slot) override;
  void NoteTearOffDrop(POINT screen) override;
  bool TakeTearOffDrop(POINT* screen) override;
  bool AlwaysShowBookmarkBar() const override;
  void SetAlwaysShowBookmarkBar(bool enabled) override;
  bool BookmarkBarOnNewTab() const override;
  void SetBookmarkBarOnNewTab(bool enabled) override;
  void NoteStoredRowSeen(const std::string& guid) override;
  std::vector<PhiStoredRowView> PinnedRows(int64_t slot) const override;
  std::vector<SidebarStoredItem> SidebarStoredItems(int64_t slot) const override;
  bool Apply(int64_t slot,
             const SidebarCommand& command,
             const SidebarTree& tree) override;
  // Apply's body: Apply wraps it in one Undo step when the command is one
  // the window history records (phi_coordinator_undo.cc).
  bool ApplyCommand(int64_t slot,
                    const SidebarCommand& command,
                    const SidebarTree& tree);
  // The Undo action a command records as (nullptr: none), and the Spaces
  // besides the slot's it may change.
  const char* UndoActionFor(const SidebarCommand& command,
                            const SidebarTree& tree,
                            std::vector<std::string>* extra_spaces) const;
  std::map<int, SidebarSurface> AttachedSurfaces(int64_t browser) const override;
  BrowserId PresentedPeekBrowser(int64_t browser) const override;
  HWND PresentedPeekHwnd(int64_t browser) const override;
  HWND PresentedPeekControlsHwnd(int64_t browser) const override;
  BrowserId PresentedReaderBrowser(TabId origin) const override;
  BrowserId ShownSidecarBrowser(int64_t browser) const override;
  std::vector<int64_t> SurfaceBrowsersOver(int64_t browser) const override;
  HWND ShownSidecarHwnd(int64_t browser) const override;
  std::vector<PhiStoredRowView> BookmarkRows(
      int64_t slot,
      const std::string& parent_guid) const override;
  // The Library's Space-scoped rows (phi_library.cc).
  std::vector<PhiStoredRowView> PinnedRowsForSpace(
      const std::string& space_id) const override;
  std::vector<PhiStoredRowView> BookmarkRowsForSpace(
      const std::string& space_id,
      const std::string& parent_guid) const override;
  std::string AddPinnedToSpace(const std::string& space_id,
                               const std::string& title,
                               const std::string& url) override;
  std::string AddBookmarkToSpace(const std::string& space_id,
                                 const std::string& parent_guid,
                                 const std::string& title,
                                 const std::string& url,
                                 bool folder) override;
  bool TransferPinToSpace(const std::string& guid,
                          const std::string& space_id) override;
  bool RequestLibraryRow(const std::string& space_id,const std::string& parent,
      const std::string& title,const std::string& url,bool pin,bool folder,
      std::function<void(std::string)> done) override;
  void RequestOpen(int64_t slot, const std::string& url) override;
  void RequestBookmarkActiveTab(int64_t slot, int64_t browser) override;
  std::string AddBookmarkFolder(int64_t slot,
                                const std::string& parent_guid,
                                const std::string& title) override;
  void RemoveStoredRow(const std::string& guid) override;
  bool SetStoredRowIcon(const std::string& guid,
                        const std::string& icon) override;
  std::vector<StoredPane> StoredSplitPanes(
      const std::string& guid) const override;
  bool SetStoredSplitPanes(const std::string& guid,
                           const std::vector<StoredPane>& panes) override;
  void NoteStoredPaneClosing(int64_t browser_id, int tab_id) override;
  bool CloseStoredSplitOfTab(int64_t browser_id, int tab_id) override;
  void NoteStoredPaneReplaced(int64_t browser_id,
                              int evicted_tab,
                              int incoming_tab) override;
  bool SetStoredRowUrl(const std::string& guid,
                       const std::string& url) override;
  bool SetStoredRowLayout(const std::string& guid,
                          const std::string& layout) override;
  // The divider axis ("vertical" / "horizontal") of the live split holding
  // `tab`, for stored rows; empty when the tab is in no split.
  std::string LiveSplitLayout(BrowserId browser, TabId tab) const;
  bool EditCoreStoredRow(const std::string& guid,data_core::UiSession::TabEdit edit);
  bool StoreCoreTabs(SlotId slot,TabId first,TabId second,bool bookmark,
      const std::string& parent,int index,bool bind,int reply_id=-1);
  void CoreStoredRowWithReply(const std::string& guid,data_core::UiSession::TabEdit edit,bool remove,int reply_id);
  void CorePinCreateWithReply(const std::string& profile,const std::string& space,
      const std::string& title,const std::string& url,std::optional<int64_t> index,int reply_id);
  void CoreBookmarkCreateWithReply(const std::string& profile,const std::string& space,
      const std::string& parent,const std::string& title,const std::string& url,
      bool folder,std::optional<int64_t> index,int reply_id);
  bool MoveCoreBookmark(const std::string& guid,const std::string& profile,
      const std::string& space,const std::string& parent,int index,int reply_id=-1);
  bool RenameStoredRow(const std::string& guid,
                       const std::string& name) override;
  std::string DuplicateBookmarkRow(const std::string& guid) override;
  bool RequestDuplicateBookmark(int64_t slot,const std::string& guid) override;
  void ReorderSpace(const std::string& space_id, int new_index) override;
  int SidebarWidth() const override;
  void RequestSidebarWidth(int dip) override;
  int SidecarPaneWidth() const override;
  void RequestSidecarPaneWidth(int dip) override;
  bool ShellFrameForContent(const RECT& content, RECT* shell) const override;
  void RememberShellFrame(const RECT& previous,
                          const RECT& content,
                          const RECT& shell) override;

  // PhiSettingsHost:
  std::string ThemeId() const override;
  PhiAppearance Appearance() const override;
  void RequestAppearance(PhiAppearance appearance) override;
  int Saturation() const override;
  std::optional<std::wstring> RebindableChordLabel(UINT command) const override;
  UINT MatchRebindableChord(UINT vk,
                            bool ctrl,
                            bool shift,
                            bool alt) const override;
  void SetThemeId(const std::string& id) override;
  void SetAppearance(PhiAppearance appearance) override;
  void SetSaturation(int value) override;
  // Kept for the VERB LADDER's settings.get (the settings window reads
  // PhiPreferences directly now); no longer a settings-host virtual.
  PhiNewTabBehavior NewTabBehavior() const;
  void SetNewTabBehavior(PhiNewTabBehavior behavior) override;
  bool SetProfileCardStyle(
      const std::string& sub,
      const std::map<std::string, std::string>& style) override;
  void SetAutoPictureInPictureMode(const std::string& mode) override;
  void SetMiniPlayer(bool enabled, const std::string& mode) override;
  bool AlwaysShowFullUrl() const override;
  void SetAlwaysShowFullUrl(bool enabled) override;
  bool SuppressCloseIncognitoSpaceWarning() const override;
  void SetSuppressCloseIncognitoSpaceWarning(bool suppress) override;
  bool ShowTabPreviews() const override;
  bool ShowOpenTabIndicators() const override;
  bool DimUnloadedTabIcons() const override;
  bool DoubleClickToCloseTabs() const override;
  bool KeepPinnedTabsLoaded() const override;
  bool BottomBarShows(PhiBottomButton button) const override;
  void SetBottomBarShows(PhiBottomButton button, bool shown) override;
  std::string BottomBarOrder() const override;
  void SetBottomBarOrder(const std::string& order) override;
  bool TabSwitcherIncludesAllSpaces() const override;
  bool DirectionalTabClosing() const override;
  bool GroupTabsOpenedFromLinks() const override;
  bool NewTabsAtTop() const override;
  bool BookmarkRootCollapsed(const std::string& space_id) const override;
  void SetBookmarkRootCollapsed(const std::string& space_id,
                                bool collapsed) override;
  int SidebarTransparency() const override;
  bool TranslucentFrame() const override;
  bool PageMargin() const override;
  bool SpaceSwitcherAtBottom() const override;
  bool MicaMaterial() const override;
  void NoteSlotActiveSpace(const std::string& space_id) override;
  void NoteWindowCloseVetoed(const std::vector<int64_t>& window_ids,
                             int64_t front_window_id) override;
  // Links opened from other applications (framework ABI 18, PHI-2362): the
  // Mac's application(_:open:). The client always takes them; they wait
  // until the URL rules are in, a user window is up and the session restore
  // has settled (cold start), then each goes where the Mac sends it.
  void OnExternalUrls(std::vector<std::string> urls,
                      bool cold_start,
                      bool* taken);
  void NoteWindowClosing(const std::vector<int64_t>& window_ids,
                         int64_t front_window_id) override;
  void NoteSpaceWindow(const std::string& space_id,
                       int64_t browser_window_id) override;
  void NoteTabDistillable(int64_t window_id, int tab_id,
                          bool distillable) override;
  bool IsReaderOfferable(int tab_id, const std::string& url) const override;
  bool IsReaderActive(int tab_id, const std::string& url) const override;
  void RequestToggleSidecar(int tab_id) override;
  void RequestToggleReaderView(int tab_id,
                               const std::string& url,
                               const char* entry_point) override;
  void RequestCloseSurfaces(int tab_id) override;
  bool CanSaveToFolio(int tab_id) const override;
  void RequestSaveToFolio(int tab_id) override;
  void RequestOpenFolio() override;
  bool RequestClosePartnerPeek(int64_t browser, int tab_id) override;
  void RequestDismissPeek(BrowserId peek) override;
  bool SurfaceFaviconForOrigin(int tab_id,
                               std::vector<unsigned char>* bgra,
                               int* width,
                               int* height) override;
  void NoteContentLayoutChanged(int64_t slot) override;
  void RaiseReaderPanels(int64_t slot) override;
  bool IsTabAgentDriven(int tab_id) const override;
  bool IsTabReclaimed(int tab_id) const override;
  void RequestReclaimTab(int tab_id) override;
  void RequestReleaseTab(int tab_id) override;
  void SetShowTabPreviews(bool enabled) override;
  void SetShowOpenTabIndicators(bool enabled) override;
  void SetDimUnloadedTabIcons(bool enabled) override;
  void SetDoubleClickToCloseTabs(bool enabled) override;
  void SetKeepPinnedTabsLoaded(bool enabled) override;
  void SetSitePreviewSettings(const PhiSitePreviewSettings& settings) override;
  void SetTabSwitcherIncludesAllSpaces(bool enabled) override;
  void SetDirectionalTabClosing(bool enabled) override;
  void SetGroupTabsOpenedFromLinks(bool enabled) override;
  void SetNewTabsAtTop(bool enabled) override;
  void SetSidebarTransparency(int percent) override;
  void SetInterfaceTextSize(int size) override;
  void SetTranslucentFrame(bool enabled) override;
  void SetPageMargin(bool enabled) override;
  bool AdaptiveTint() const override;
  void SetAdaptiveTint(bool enabled) override;
  void SetSpaceSwitcherAtBottom(bool bottom) override;
  void SetMicaMaterial(bool mica) override;
  void SetAnimationEffects(PhiAnimationMode mode) override;
  std::string LanguagePreference() const;
  void SetLanguagePreference(const std::string& tag) override;
  bool RestoreLastSession() const;
  void SetRestoreLastSession(bool enabled) override;
  void FocusWindowForBrowser(int64_t browser_window_id) override;
  bool NewTabOpensOmnibox() const override;
  std::string AddBookmarkRow(int64_t slot,
                             const std::string& parent_guid,
                             const std::string& title,
                             const std::string& url) override;
  // Pushes the persisted restore choice into every loaded profile — the
  // ON-CHANGE push. A profile that loads later gets it from OnProfileLoaded.
  void PushRestorePreference();
  bool PeekViewEnabled() const;
  void SetPeekViewEnabled(bool enabled) override;
  bool AutoPeekViewEnabled() const;
  void SetAutoPeekViewEnabled(bool enabled) override;
  void SetAutoPeekSameSiteLinks(bool enabled) override;
  void SetPeekPanelSize(const std::string& size) override;
  // Pushes both Peek switches into the framework, which owns the two
  // decisions they gate (the context-menu item and the cross-domain
  // throttle's diversion). Run on the first profile load and on every change.
  void PushPeekPreferences();
  bool OpenKioskOnCtrlAltClick() const;
  void SetOpenKioskOnCtrlAltClick(bool enabled) override;
  void SetOpenExternalLinksInKiosk(bool enabled) override;
  void SetFolioGlobalFolder(const std::string& path) override;
  void SetFolioFolderOverride(const std::string& profile_id,
                              const std::string& path) override;
  void SetFolioAutoSaveOnSiteActions(bool enabled) override;
  void OpenFolioAutoSaveSites() override;
  // Pushes the Ctrl+Alt-click Kiosk switch the same way: the framework's
  // Browser::OpenURLFromTab is where the click is remapped.
  void PushKioskPreferences();
  // Settings ▸ Appearance to the framework (PHI-2200), so Chromium's own
  // surfaces — the page context menus, prefers-color-scheme for pages and
  // Reader View — follow Phi's Light/Dark rather than the Windows app mode.
  void PushAppearance();
  // The Mini Player: the framework watches media sessions only while it is
  // on, and every shell's card follows the switch and the mode.
  void PushMiniPlayerPreference();
  // The framework's OnMediaSessionsChanged: every shell re-reads.
  void OnMediaSessionsChanged();
  // Pushes the "New tab behavior" switch the same way: the framework's
  // Browser::TabStripEmpty (refill tab or placeholder) and RequestBrowser
  // (blank tab or an empty window in placeholder mode) read it there.
  void PushNewTabPreferences();
  bool AnalyticsEnabled() const;
  // Makes the client's analyticsEnabled the stored Chromium consent's
  // value without pushing it back (PHI-2394, phi_metrics_consent.h).
  void AdoptStoredMetricsConsent(bool enabled);
  void SetAnalyticsEnabled(bool enabled) override;
  PhiPinScope PinScope() const override;
  void SetPinScope(PhiPinScope scope) override;
  bool PinScopeLocked() const override { return ArcMigrationRunning(); }
  std::string SpaceThemeId(const std::string& space_id) const override;
  void SetSpaceIcon(const std::string& space_id,
                    const std::string& icon) override;
  void SetSpaceSaturation(const std::string& space_id, int value) override;
  void SetSettingsWindowSize(int width, int height) override;
  int SpaceSaturation(const std::string& space_id) const override;
  std::optional<PhiThemePalette> SpacePalette(
      const std::string& space_id) const override;
  void SetSpacePalette(const std::string& space_id,
                       const PhiThemePalette& palette) override;
  std::vector<PhiThemePalette> SavedThemePalettes() const override;
  void SetSavedThemePalettes(
      const std::vector<PhiThemePalette>& palettes) override;
  void PreviewSpacePalette(const std::string& space_id,
                           const PhiThemePalette& palette) override;
  bool RenameSpace(const std::string& space_id,
                   const std::string& name) override;
  void RenameSpaceWithReply(const std::string& space_id,const std::string& name,int reply_id);
  const data_core::UiSession& CoreUi() const { return core_ui_; }
  const std::optional<data_core::host::SyncReport>& CoreSyncReport()const{return core_sync_report_;}
  data_core::host::SyncStatus CoreSyncStatus()const{return core_sync_status_;}
  bool RequestCoreSync();
  data_core::UiSession* CoreSpaces() override { return &core_ui_; }
  data_core::UiSession* CoreRules() override { return &core_ui_; }
  bool ApplyCoreSpacePlan(data_core::UiSession::SpacePlan plan,int reply_id,int64_t slot,bool activate);
  void EditCoreSpaceWithReply(data_core::host::Command command,int reply_id);
  bool DeleteSpace(const std::string& space_id) override;
  // The Space holding the DEFAULT role (the Mac's currentDefaultSpaceId):
  // the landing target for retreats and windows opened without a Space, the
  // pre-selected bookmark target, the badge in Settings. Starts on "1" and,
  // when its holder is deleted, is handed to the first remaining Space —
  // persisted with the Space list so the hand-off survives relaunches.
  std::string DefaultSpaceId() const override;
  // Everything is deletable except the LAST remaining Space: retreat targets
  // and new-window fallbacks need one persisted Space to land on.
  bool CanDeleteSpace(const std::string& space_id) const override;
  // Re-binds a Space to another profile (the Mac's changeProfile): its
  // browser is closed and respawned in the new profile with its open tabs,
  // and the rows it owns move with it. Refused for the default Space, whose
  // browser is the one a fresh shell binds to.
  bool SetSpaceProfile(const std::string& space_id,
                       const std::string& profile_id) override;
  bool DeleteProfileById(const std::string& profile_id) override;
  bool RenameProfileById(const std::string& profile_id,
                         const std::string& name) override;
  void RenameProfileWithReply(const std::string& profile_id,
                             const std::string& name, int reply_id);
  void RebindShortcut(const std::string& name,
                      UINT vk,
                      bool ctrl,
                      bool shift,
                      bool alt) override;
  void RestoreAllShortcuts() override;
  void RestoreShortcut(const std::string& name) override;
  bool DeveloperMode() const;
  void SetDeveloperMode(bool enabled) override;
  bool AllowAgentControl() const override;
  void SetAllowAgentControl(bool enabled) override;
  bool AgentAutoView() const override;
  void RequestAgentAutoView(bool enabled) override;
  bool AllowAgentUserSpaces() const;
  void SetAllowAgentUserSpaces(bool enabled) override;
  bool MV2SupportEnabled() const override;
  bool MV2SupportInEffect() const override;
  void SetMV2SupportEnabled(bool enabled) override;
  int HistoryRetentionDays() const override;
  void SetHistoryRetentionDays(int days) override;
  void SetAgentProfileAllowed(const std::string& profile_id,
                              bool allowed) override;
  void OpenBrowserSettings() override;
  void OpenBrowserPage(const std::string& url) override;
  void OpenBrowserPageInProfile(const std::string& profile_id,
                                const std::string& url) override;
  void SetSpaceTheme(const std::string& space_id,
                     const std::string& theme_id) override;
  std::vector<std::string> ProfileSummaries() const override;
  void CreateProfileNamed(const std::string& name) override;
  bool SetSearchEngine(const std::string& profile_id,
                       const std::string& keyword) override;
  // The VERB LADDER's search-engine door: agentSpace.settings.get answers
  // these wire rows verbatim (PhiSearchEngineWireRow), so the encoding is
  // part of the control-plane contract. The settings pane takes the structs
  // off PhiProfileService.
  std::vector<std::string> SearchEngines(const std::string& profile_id) const;
  std::string DownloadDirectory(const std::string& profile_id) const;
  bool SetDownloadDirectory(const std::string& profile_id,
                            const std::string& dir) override;
  void CreateSpaceNamed(const std::string& name) override;
  bool OpenCreateSpaceWindow(const std::string& initial_profile_id,
                             HWND anchor) override;
  bool OpenLibrarySpaces() override;
  bool OpenSpaceThemeEditor(const std::string& space_id,
                            HWND owner,
                            const RECT& anchor_screen) override;
  // The URL-rule door the VERB LADDER still takes: wire rows and POSITIONAL
  // edits (agentSpace.urlRules.*, which resolve a wire id to an index of
  // their own before calling in). The settings window takes PhiUrlRouter
  // directly and addresses rules by id; when the ladder does the same these
  // five go with them.
  std::vector<std::string> URLRuleRows() const;
  void EditCoreRulesWithReply(data_core::host::EditRules edits,int reply_id);
  void AddURLRule(const std::string& space_id,
                  const std::string& host,
                  const std::string& path_prefix,
                  bool ask);
  void SetURLRulePattern(int index,
                         const std::string& host,
                         const std::string& path_prefix);
  void SetURLRuleTarget(int index, const std::string& space_id, bool ask);
  void RemoveURLRule(int index);
  void AddSettingsObserver(PhiSettingsObserver* observer) override;
  void RemoveSettingsObserver(PhiSettingsObserver* observer) override;
  // The services the settings window reads directly (PhiSettingsHost): the
  // owners of the domains the panes show. The coordinator has nothing to
  // add to a READ, and its per-field forwards were the only reason the
  // interface reached 75 virtuals (docs/architecture-review.md §3.5).
  const PhiPreferences& Preferences() const override;
  const PhiSpaceManager& SpaceList() const override;
  const PhiProfileService& ProfileList() const override;
  PhiAccountAndFeedback& Account() override;
  PhiUrlRouter& UrlRules() override;
  PhiContentBlocking& ContentBlocking() override;

  // --- The control plane's view of the app ----------------------------------
  // What the verb ladder (PhiControlDispatcher) reaches: the model values and
  // registries by reference, and the coordinator operations the verbs are
  // built on. Phase 4 step one exposes them as-is so the ladder could move
  // out unchanged; the service extraction (§3.4) replaces them with the
  // services' own interfaces and must keep every one of them working
  // meanwhile.
  // The services (docs/architecture-review.md §3.4) and, through them,
  // the persisted domains. The ladder still reads the settings and writes
  // the Spaces model directly; the next extraction step gives it the
  // services' own interfaces.
  PhiPreferences& preferences() { return preferences_; }
  PhiSpaceManager& space_manager() { return *space_manager_; }
  PhiUrlRouter& url_router() { return *url_router_; }
  const model::PhiSettings& settings() const { return preferences_.settings(); }
  // A verb edited the Space LIST in the model directly (spaces.create):
  // the broadcast the manager makes for its own list edits — every
  // window's strip rebuilds, Settings relists.
  void NoteSpaceListChanged() {
    OnSpacesChanged(PhiSpaceManager::SpacesChange::kList);
  }
  const model::PhiSpacesModel& spaces_model() const {
    return space_manager_->model();
  }
  // Only legacy mutation entry points may use this. Core reads use the
  // immutable projection above; never populate this as a second store.
  model::PhiSpacesModel& mutable_spaces_model() {
    return space_manager_->mutable_model();
  }
  model::PhiConsentModel& consent() { return consent_; }
  // Window state, the shell slots, the surfaces, the stored rows.
  PhiWindowModel& window_model() { return window_model_; }
  PhiWindowRegistry& registry() { return registry_; }
  PhiSurfaceRegistry& surfaces() { return surface_coordinator_.registry(); }
  PhiTabStore& tab_store() { return tab_store_; }
  // Auto Archive and Archived Tabs (PHI-2287, the Mac's
  // TabArchiveCoordinator).
  PhiTabArchive& tab_archive() { return *tab_archive_; }
  // Read-only native effects for the core host's UI queue. Never call from
  // the core worker. Account switches and malformed inventories refuse the
  // observation; replies return through BrowserHost::CompleteEffect.
  data_core::host::EffectCompletion ReadCoreNativeEffect(
      const std::string& account, const data_core::host::Effect& effect) const;
  // UI-thread native mutations. Keeps the account writer fence alive until
  // the framework's durable callback, including while the host retires.
  bool RunCoreNativeEffect(const std::string& account, const std::string& store,
      const data_core::host::Effect& effect, std::shared_ptr<void> writer_fence,
      std::function<void(data_core::host::EffectCompletion)> done);
  void OnCoreProfileOperation(uint64_t request_id, const char* json);
  // The framework, once ready (null before OnFrameworkReady).
  phi_framework::PhiFramework* framework() const { return framework_; }
  // The agent Spaces, the shadow windows and the operating mask
  // (docs/architecture-review.md §3.4). The verb ladder's seams below are
  // one-line forwarders onto it.
  PhiAgentSpaceManager& agent_manager() { return agent_manager_; }
  PhiAgentSpaces& agent_spaces() { return agent_manager_.spaces(); }
  using ShadowWindow = PhiAgentSpaceManager::ShadowWindow;
  std::map<std::string, ShadowWindow>& shadow_windows() {
    return agent_manager_.shadows();
  }
  ShadowWindow* FindShadowByWindow(BrowserId window_id) {
    return agent_manager_.FindShadowByWindow(window_id);
  }
  void TouchShadow(ShadowWindow* shadow, int ttl_seconds, uint64_t now_ms) {
    agent_manager_.TouchShadow(shadow, ttl_seconds, now_ms);
  }
  void CloseShadowWindow(const std::string& task_id, const char* reason) {
    agent_manager_.CloseShadowWindow(task_id, reason);
  }
  void CloseAllShadowWindows(const char* reason) {
    agent_manager_.CloseAllShadowWindows(reason);
  }
  void CloseAgentSpace(const std::string& task_id) {
    agent_manager_.CloseAgentSpace(task_id);
  }
  void PushOwnershipChanged(const std::string& task_id) {
    agent_manager_.PushOwnershipChanged(task_id);
  }
  void RefreshAgentOverlay() { agent_manager_.RefreshOverlay(); }
  // The verb ladder's seams onto the agent host (the overrides below are
  // private): the pips repaint, the Autoview edge, the shells.
  void InvalidateAgentPips() { registry_.InvalidateUserSlots(); }
  void NoteAgentRunStateChanged() { AgentRunStateChanged(); }
  PhiShellWindow* FirstUserShell() { return FirstUserController(); }
  // The profile service (docs/architecture-review.md §3.4) and the seams the
  // verb ladder reaches it through. `PendingProfile` keeps its old spelling
  // here so the ladder's `PhiCoordinator::PendingProfile` still names it.
  PhiProfileService& profiles() { return *profile_service_; }
  using PendingProfile = PhiProfileService::PendingProfile;
  const std::deque<PendingProfile>& pending_profiles() const {
    return profile_service_->pending();
  }
  // Whether a Space, an agent Space or a shadow window still uses
  // `profile_id` — such a profile is not deletable.
  bool ProfileInUse(const std::string& profile_id) const {
    return AnySpaceUsesProfile(profile_id);
  }
  // The agents' dedicated, agent-only profile (the Mac's
  // ensureAgentProfile lookup), or empty when it does not exist yet; and
  // whether its creation is already on its way.
  std::string FindAgentProfile();
  bool AgentProfileCreationPending() const;
  // Files a CreateProfile and asks the framework for it.
  void RequestProfile(PendingProfile pending) {
    profile_service_->RequestProfile(std::move(pending));
  }
  // The display name the framework reports for `profile_id`, or empty.
  std::string ProfileDisplayName(const std::string& profile_id) const {
    return profile_service_->ProfileDisplayName(profile_id);
  }
  // Asks the framework for a browser (PhiFramework::RequestBrowser) and files
  // `pending` under the token it returns, so OnBrowserWindowCreated can
  // finish the job when the window arrives — `kind`, the profile and the
  // deadline are stamped here. Invalid when the framework refused; then
  // nothing was filed and a waiting reply (pending.pending_reply_id) is
  // already answered create_failed.
  RequestToken RequestCreation(phi_framework::WindowKind kind,
                               const std::string& profile_id,
                               bool incognito,
                               BrowserId source_window,
                               PendingCreation pending);
  // The browser a wire `windowId` means: a slot number resolves to the
  // browser that slot is SHOWING (the Space's browser, never the slot's
  // original), anything else names a browser itself (an agent window, a
  // Space browser the caller learned from spaces.list).
  BrowserId ResolveBrowser(int64_t slot_or_browser) const;
  BrowserId ResolveBrowser(SlotId slot) const;
  // The session id of `browser`'s active tab (what the extensions API calls
  // a tab id), or invalid — from the model.
  TabId ActiveTabId(BrowserId browser) const;
  // The slot's controller; an invalid slot (the wire's 0 / no windowId)
  // falls back to the first USER window — the verb convention for "the
  // window". Null when none exists.
  PhiShellWindow* ControllerForSlot(SlotId slot);
  // The browser hosting `space_id`'s tabs (possibly hidden behind a sibling
  // Space), or invalid when the Space has no open window.
  BrowserId BrowserForSpace(const std::string& space_id) const;
  // The USER window the user is looking at: the foreground shell when it is
  // one of ours, else (another application in front) the user window
  // highest in the z-order, the one used last. Null without windows.
  PhiShellWindow* FocusedUserController();
  // The shell a new Settings window centres on: FocusedUserController's.
  HWND SettingsAnchor();
  // Surfaces `space_id` in `slot` (invalid: the first user window),
  // requesting its browser in the Space's profile when the slot has none —
  // the spaces.switch body, shared with the skill's spaces.activate.
  // `cold` reports the request path; `pending` that the browser is still
  // to arrive (a request never attaches before it returns). `reopen_urls`
  // are opened in the new browser once it attaches (a re-profiled Space's
  // tabs).
  bool SwitchSlotToSpace(SlotId slot, const std::string& space_id,
                         bool* pending, bool* cold,
                         const std::vector<std::string>* reopen_urls = nullptr);
  // Gives user Space `space_id`, which has NO window, one — the Mac's
  // SpaceManager.openWindow behind spaces.openTab on a windowless Space.
  // `activate`: the user's focused window switches to it (a fresh window of
  // its own when the user has none open). Otherwise a window of its own is
  // opened BEHIND the foreground window, never activated, so a background
  // open never moves the user's focus — this client has no hidden sibling
  // a slot could hold the Space in, as the Mac's does. `url` (a New Tab
  // URL is satisfied by the window's own seed tab) opens once it is up.
  // ALWAYS answers `reply_id`: {ok, windowId, windowOpened:true} once the
  // browser is up, else unknown_space / create_failed / create_timeout.
  // The agent notification card queue (notification.show); null before
  // the control server starts.
  PhiNotificationCards* notification_cards() {
    return notification_cards_.get();
  }
  // Runs `open`, an open the user aimed at a Space, once no windowless session
  // restore is pending: at once when there is nothing to restore, else after
  // the restore in flight or the one this starts — the Mac's
  // runAfterWindowlessRestore. A held open runs past this gate, so it never
  // starts a second restore.
  void RunAfterWindowlessRestore(const char* entry, std::function<void()> open);
  void OpenUserSpaceWindow(const std::string& space_id,
                           const std::string& url,
                           bool activate,
                           int reply_id);
  // The browser-request half of SwitchSlotToSpace, for a Space `creation`
  // names that its slot (`creation.slot`, invalid = a shell of its own)
  // does not host yet: rides a request already in flight, rebuilds a
  // parked lazy-restore window, or asks for a fresh browser. A waiting
  // reply in `creation` is answered whatever happens.
  bool RequestSpaceBrowser(PendingCreation creation, bool* pending);
  // Opens a shell on the default Space when a restore left no user window.
  void OpenDefaultShellIfNoUserWindow(const char* reason);
  // Publishes the Space list (with each Space's open browser id) into the
  // framework for the page context menu's "Open Link in Space" submenu,
  // and the routing table with it. COALESCED: the push runs once on the
  // next posted turn however many callers ask in this one (§3.4).
  void PushSpaceMenu() override;
  void RebuildSpacePalettes();
  // The (profile, space) a slot's pinned/bookmark rows belong to.
  bool OwnerForSlot(SlotId slot, std::string* profile_id,
                    std::string* space_id) const;
  // The active tab's favicon as base64 BGRA, for storing on a pinned/bookmark
  // row. A pinned tab has no live tab to ask later.
  std::string CaptureFavicon(SlotId slot, int* width, int* height);
  // The same for the active tab of `browser` — the slot's own, or a Peek's
  // (whose page Bookmark This Tab stores while the peek is presented).
  std::string CaptureFavicon(BrowserId browser, int* width, int* height);
  // The url the slot is showing right now (the model's nav state).
  std::string LiveUrl(SlotId slot) const;
  // The panes of `tab_a`'s live split other than `tab_a` and `tab_b`, in
  // pane order: empty for a pair, or when the two are not in one split.
  std::vector<TabId> LaterSplitPanes(BrowserId browser,
                                     TabId tab_a,
                                     TabId tab_b) const;
  void StoreSplitInternal(SlotId slot, TabId tab_a, TabId tab_b,
                          bool as_bookmark, int insert_index,
                          bool bind_bookmark);
  // The pin scope's truth is the tab store (its rows re-own themselves on a
  // change); the preferences carry a write-through mirror so the two files
  // never disagree — called after every tab-store change and load.
  void MirrorPinScope();
  // --- Coalesced saves -----------------------------------------------------
  // Every client store the coordinator writes. A mutation marks its domain
  // dirty (ScheduleSave); ONE timer writes every dirty domain ~250 ms later,
  // so a burst of edits (a rename typed letter by letter, three pins from
  // one split) costs one disk round-trip per file instead of one per
  // keystroke — every write here is synchronous on the UI thread. The tab
  // store keeps its own atomic writer (docs/architecture-review.md §3.4).
  enum class StoreDomain : uint32_t {
    kSettings,  // preferences_: layout, theme, prefs, shortcuts, reader...
    kSpaces,    // space_manager_: the Space list, default role, URL rules
    kRestore,   // session_restore_: remembered windows, parked, last-active
    kConsent,   // consent_: agent "always" grants, credential grants/audit
  };
  void ScheduleSave(StoreDomain domain);
  // Writes `domain` (and whatever else is dirty) now, for a change the very
  // next verb reads back through the store rather than the model: a new
  // Space has no store row, so no bookmark root, until its save lands.
  void SaveNow(StoreDomain domain);
  // The bit set of dirty StoreDomains (1u << domain) — what agentSpace.ping
  // reports as pendingSaves.
  uint32_t dirty_stores() const { return dirty_stores_; }
  // The credential service (docs/architecture-review.md §3.4) and the four
  // seams the verb ladder reaches it through — one-line forwarders, so the
  // ladder is unchanged.
  PhiCredentialService& credential_service() { return credentials_; }
  const PhiVaultHelper& vault_helper() const {
    return credentials_.vault_helper();
  }
  const PhiCredentialVault& credentials() const {
    return credentials_.credentials();
  }
  std::string HelperStatus() { return credentials_.HelperStatus(); }
  bool ResolveCredentialItem(const std::string& domain,
                             const std::string& id,
                             const std::string& search,
                             const std::string& username,
                             base::DictValue* item,
                             base::DictValue* out) {
    return credentials_.ResolveCredentialItem(domain, id, search, username,
                                              item, out);
  }
  bool PromptCredentialApproval(const std::wstring& detail,
                                model::CredentialAccessKind kind,
                                const std::string& grant_key,
                                bool once_only,
                                PhiCredentialService::Decision* decision) {
    return credentials_.PromptCredentialApproval(detail, kind, grant_key,
                                                 once_only, decision);
  }
  void AppendCredentialAudit(const std::string& scope,
                             model::CredentialAccessKind kind,
                             const char* decision) {
    credentials_.AppendCredentialAudit(scope, kind, decision);
  }
  // The Auth0 session, for the feedback harness verb's signedIn report.
  const PhiAuth& auth() const { return account_.auth(); }
  // Chromium's Phi sync: what its sync service asks the client, and the
  // nudges back (docs/user-data-parity.md S2).
  PhiChromiumSync& chromium_sync() { return chromium_sync_; }
  // The signed-in account's sync key layer (S3); null signed out, in Guest
  // Mode, or before the session is known.
  PhiSyncKeyService* sync_keys() { return sync_keys_.get(); }
  // The account / feedback service (docs/architecture-review.md §3.4).
  PhiAccountAndFeedback& account() { return account_; }
  // Harness only (agentSpace.feedback.setAccount): a stand-in account for a
  // box with no Auth0 session; empty clears. Ignored while a real session
  // is signed in.
  void SetTestFeedbackAccount(const std::string& user_id,
                              const std::string& email) {
    account_.SetTestFeedbackAccount(user_id, email);
    // The stand-in also stands in for the new-tab route's sign-in.
    for (PhiShellWindow* controller : registry_.Controllers()) {
      controller->NoteSignInChanged();
    }
  }
  // One phi_analytics event as it crossed the framework boundary. The client
  // has no analytics pipeline yet, so the browser's events are kept here —
  // bounded, newest last — and read back over the control socket. Without
  // this the component's sink stayed unattached on Windows and every event
  // it produced (the launch-state snapshots, renderer health) fell out of its
  // 64-entry pre-attach queue and was discarded.
  struct AnalyticsEvent {
    std::string module;
    std::string name;
    std::string properties_json;
  };
  const std::deque<AnalyticsEvent>& analytics_events() const {
    return analytics_events_;
  }
  // The last lazy-restore receipt, verbatim (the lazyRestore.* harness
  // verbs read it and clear it before a replay).
  const std::string& last_restore_receipt() const {
    return session_restore_->last_receipt();
  }
  void ClearLastRestoreReceipt() { session_restore_->ClearLastReceipt(); }
  // ABI 13 (PhiFrameworkDelegate::OnGhostWindowRebuildFailed): a deferred
  // ghost rebuild did not happen. Settles the held park record and the
  // switch waiting on the window.
  void OnGhostWindowRebuildFailed(const char* profile_basename,
                                  int32_t window_id,
                                  phi_framework::GhostRebuildFailure reason);
  // The lazy-restore service (docs/architecture-review.md §3.4).
  PhiSessionRestore& session_restore() { return *session_restore_; }

 private:
  static constexpr size_t kAnalyticsRingSize = 256;
  std::deque<AnalyticsEvent> analytics_events_;

  // The model's value types under the names this file has always used
  // (docs/architecture-review.md §3.4: one definition, in phi_app_model.h).
  using Space = model::Space;
  // Agent credential approval (C2). `kind` names the ROUTE the secret takes
  // — kFill: Phi types it into the page; kReveal: it is handed to the agent
  // — for the audit line and the prompt wording ONLY. For grant purposes
  // the two are the same exposure: the agent holds a CDP session on the
  // page it asked Phi to fill and can read the field back, so a fill is a
  // reveal with extra steps (docs/architecture-review.md §4 item 2).
  using CredentialAccessKind = model::CredentialAccessKind;

  // --- Lifecycle -----------------------------------------------------------
  AppPhase phase_ = AppPhase::kBooting;
  // Every shell was asked to close at once (QuitApp): their windows
  // are going away as a quit, not one closed by hand, so their secondary
  // restore rows stay (RetireClosingBrowser).
  bool closing_all_windows_ = false;
  // RunAfterWindowlessRestore: a restore this process started with no user
  // window up is in flight, or settled with its fallback shell still on its
  // way, and these opens wait for it (a fallback shell they raced would stand
  // beside the Space they open).
  bool windowless_restore_in_flight_ = false;
  bool awaiting_restore_fallback_ = false;
  // The blank startup browser waiting for its Space's parked window
  // (kAdoptParkedTimer); invalid when none.
  BrowserId adopt_parked_for_;
  int adopt_parked_tries_ = 0;
  void ScheduleAdoptParkedWindow(BrowserId blank);
  void TryAdoptParkedWindow();
  // registry_.Remove, except that a controller whose own menu, prompt or
  // picker loop is on the stack (PhiModalDepthFor its window > 0) is not
  // destroyed under it: since the loops run Chromium's tasks
  // (PhiModalScope), a page's window.close() can retire its browser from
  // inside the shell's ⋯ menu. The slot and its bindings go at once; the
  // controller is parked and freed once the loop has unwound.
  void RemoveSlot(SlotId slot);
  // The same for a Kiosk window (its own menus run loops too). False when
  // `browser` hosts no Kiosk.
  bool RemoveKioskSafely(BrowserId browser);
  void ReleaseParkedControllers();
  std::vector<PhiWindowRegistry::Slot> parked_controllers_;
  std::vector<PhiWindowRegistry::KioskPtr> parked_kiosks_;
  std::vector<std::function<void()>> opens_waiting_for_restore_;
  void ReleaseOpensWaitingForRestore(const char* exit);
  // The part of OpenUserSpaceWindow that runs once any restore is over.
  void OpenUserSpaceWindowPastRestoreGate(const std::string& space_id,
                                          const std::string& url,
                                          bool activate,
                                          int reply_id);
  // Moves to `next`, logging the move at INFO with `reason` (one word). A
  // move backwards is refused with a WARNING and the phase kept: the phases
  // are promises the rest of the coordinator relies on, and a promise once
  // made is not taken back. Same-phase calls are silent no-ops. Returns
  // whether the phase changed.
  bool Transition(AppPhase next, const char* reason);
  // The kSettled work, reached from BOTH restore paths — the reopen
  // receipt (OnSessionRestoreSettled), the cold start's fallback timer, or,
  // when neither will fire, the first user shell's first OnWindowChanged:
  // drops the parked windows no Space claims, rescues a session left with
  // no user window, then folds kSettled onto kRunning. A later settlement
  // (a reopen while running) does the work without moving the phase.
  void SettleRestore(const char* reason);
  // The process's last browser is gone and nothing is on its way: Chromium
  // is exiting through its own path (no WM_ENDSESSION comes), so this is
  // the last chance to flush. Enters kClosing and runs FlushForShutdown.
  void MaybeEnterClosing();
  // The OnBrowserWindowClosing body proper (per-kind bookkeeping), split
  // out so MaybeEnterClosing runs after every exit of it.
  void RetireClosingBrowser(BrowserId browser);
  // Everything that must reach disk before the session ends: pending
  // coalesced saves, the telemetry spool and the feedback outbox worker.
  // Idempotent: WM_QUERYENDSESSION and WM_ENDSESSION both call it.
  void FlushForShutdown();
  // The updater's installer is running and needs the app gone
  // (WM_PHI_QUIT_FOR_UPDATE): every shell and Kiosk closes through its
  // normal path, the onboarding window too, and Chromium exits with the
  // last Browser. Nothing when the app is already closing.
  void QuitForUpdate();
  // Exit (the ⋯ menu's Exit, Ctrl+Shift+Q, PHI-2317) and the updater's
  // quit: the whole app goes, as the Mac's Quit does, and every user
  // window's Space is noted so the next cold start (with Restore last
  // session on) brings each window back, not only the one closed last.
  void QuitApp(const char* reason);
  // The quit's windows are still up kQuitAbandonMs later (a page's
  // beforeunload "Stay"): the quit was abandoned, so closes by hand count
  // again and the landing set is taken back.
  void OnQuitAbandonTimer();

  // --- The application model and its stores --------------------------------
  // The four persisted domains (docs/architecture-review.md §3.4 store
  // mapping) all belong to their services now — settings to preferences_,
  // Spaces (+ rules) to space_manager_/url_router_, restore to
  // session_restore_ — except the consent file, whose two halves have two
  // owners: the credential grants and audit are credentials_' and the agent
  // "always" paths are the control plane's, so the model and its PhiStore
  // stay here, above both. The tab store keeps its own rows and writer.
  model::PhiConsentModel consent_;      // PhiConsent.json (sealed)
  PhiStore<model::PhiConsentModel> consent_store_;
  // Binds and loads the four stores (a missing file imports the pre-phase-3
  // files it replaces; a corrupt one is quarantined and defaults stand),
  // then applies what the loaded settings drive outside the services: the
  // reader style, the Space palettes, telemetry consent.
  void LoadStores(const std::wstring& user_data_dir);

  // --- The services' seams --------------------------------------------------
  // PhiPreferences::Observer: fans a preference change out to the windows
  // (palette, layout, repaint), the framework mirrors (restore, peek,
  // language), telemetry, and the settings window.
  void OnPreferencesChanged(PhiPreferences::PreferenceChange what) override;
  // PhiSpaceManager::Observer: repaints, re-applies palettes, refreshes the
  // settings window and re-pushes the wire's Space list.
  void OnSpacesChanged(PhiSpaceManager::SpacesChange what) override;
  // PhiSpaceManager::Host: the slot retreat/respawn and the data a Space
  // owns outside the list (rows, rules, ghosts).
  void SurfaceSpaceInSlot(SlotId slot,
                          const std::string& space_id,
                          const std::vector<std::string>* reopen_urls) override;
  void ForgetSpaceData(const std::string& space_id) override;
  void RehomeSpaceData(const std::string& space_id,
                       const std::string& profile_id) override;
  // PhiUrlRouter::Host: a cold Space's browser, the coalesced pushes, and
  // the posted turn the ask prompt runs on.
  void RequestSpaceBrowser(const std::string& profile_id,
                           PendingCreation pending) override;
  std::string ResolveIncognitoRouteSpace() override;
  void SchedulePushRoutingTable() override;
  void SchedulePushSpaceMenu() override;
  void PostAskSpace() override;
  // The settings window's subscription (PhiSettingsHost): what changed
  // behind the host — the services' notifications relayed, plus the
  // domains no service owns yet (account, profiles, stored rows).
  std::vector<PhiSettingsObserver*> settings_observers_;
  void NotifySettingsObservers(PhiSettingsChange what);
  // The coalesced framework pushes (PushSpaceMenu / the router's table):
  // the bits due, flushed once by WM_PHI_PUSH_SPACES on the next turn.
  enum PushBits : uint32_t { kPushMenu = 1u << 0, kPushRouting = 1u << 1 };
  uint32_t pending_pushes_ = 0;
  void SchedulePush(uint32_t bits);
  void FlushSpacePushes();

  // --- Coalesced saves (the domains and ScheduleSave are public, above) -----
  // Writes every dirty domain now and disarms the timer. The shutdown path,
  // the timer and SaveNow are its only callers.
  void FlushDirtyStores();
  // The bit set of dirty StoreDomains (1u << domain).
  uint32_t dirty_stores_ = 0;
  // Which domain a StoreDomain bit is, for the flush loop.
  static constexpr uint32_t StoreBit(StoreDomain domain) {
    return 1u << static_cast<uint32_t>(domain);
  }
  // Keeps a pinned pair's live tags canonical. The pair is two rows and its
  // cell is named by whichever sorts first, so a swap (or, later, a synced
  // reorder) moves the cell's name: each bound tab is retagged by the row it
  // shows — `<primary>` for pane A, `<primary>#b` for pane B.
  void CanonicalizePinTags(BrowserId window_id);
  // Swaps in the url-favicon service's larger icon when it beats the row's
  // stored 16px capture.
  void UpgradeFavicon(SlotId slot,
                      const std::string& url,
                      PhiStoredRowView* view) const;
  static LRESULT CALLBACK MsgWndProc(HWND hwnd,
                                     UINT msg,
                                     WPARAM wparam,
                                     LPARAM lparam);
  // The session-end window's proc (session_hwnd_).
  static LRESULT CALLBACK SessionWndProc(HWND hwnd,
                                         UINT msg,
                                         WPARAM wparam,
                                         LPARAM lparam);

  // The framework command interface (a singleton in chrome.dll); non-owning,
  // across a module boundary, so not a raw_ptr.
  RAW_PTR_EXCLUSION phi_framework::PhiFramework* framework_ = nullptr;
  // The control plane (see dispatcher()). Declared BEFORE the socket it is
  // the delegate of, so it outlives the server's teardown.
  std::unique_ptr<PhiControlDispatcher> dispatcher_;
  // The unified control/CDP socket.
  PhiControlServer control_server_;
  // Agent notification cards (notification.show); built with the control
  // server, decisions go back over it to the asking agent only.
  std::unique_ptr<PhiNotificationCards> notification_cards_;
  // Message-only window on the UI thread: the coordinator's timers, the
  // auth worker's completion and the deferred reader-panel messages. (The
  // control verbs marshal to the dispatcher's own window.)
  HWND msg_hwnd_ = nullptr;
  // Chromium's usage-statistics consent, watched so a change made on
  // phi://settings/people reaches analyticsEnabled live (PHI-2394).
  std::unique_ptr<PhiMetricsConsentWatch> metrics_consent_watch_;
  bool adopting_stored_metrics_consent_ = false;
  // A hidden TOP-LEVEL window (never shown, no owner, off the taskbar) for
  // WM_QUERYENDSESSION / WM_ENDSESSION: those are sent to top-level windows
  // only, never to a message-only one like msg_hwnd_.
  HWND session_hwnd_ = nullptr;
  // WM_ENDSESSION(TRUE) handed on to the Chromium browser frames Phi hosts as
  // child windows, which Windows never sends it to (GitHub issue 42).
  static void ForwardEndSessionToChromium(WPARAM wparam, LPARAM lparam);
  // Thread-scoped mouse hook: a click anywhere in a shell OUTSIDE its open
  // Peek card dismisses the card (the Mac's click-outside monitor). Clicks
  // reach the browser child's own HWNDs, never the shell, so a hook is the
  // only place that sees them first.
  HHOOK mouse_hook_ = nullptr;
  static LRESULT CALLBACK MouseHookProc(int code, WPARAM wparam, LPARAM lparam);
  // The shell window owning the focus HWND, or null (focus is elsewhere).
  HWND ShellForFocus() const;
  // PhiKeyboardAccelerators::Host: the focused shell and the one key the
  // accelerators hand back to the app (Esc over a Peek card).
  HWND FocusedShellHwnd() const override;
  BrowserId FocusedPeekBrowser(HWND shell) const override;
  bool PageTakesKeys(HWND shell) const override;
  bool DismissPeeksForShell(HWND shell) override;

  // The client's one copy of framework window state (docs/architecture-
  // review.md §3.3 "client side"): every controller reads it through a
  // const pointer, so it is declared BEFORE the registry that owns them and
  // outlives them. Fed by OnWindowChanged; pulled (Refresh) for a browser
  // adopted before its first push and after a mutation whose result is
  // needed on the spot.
  PhiWindowModel window_model_;
  // The launch snapshot's sync fields, mirrored by the key service.
  sync::PhiSyncLaunchMetrics sync_launch_metrics_;
  // Content blocking (the Mac's ContentBlockingSettings, every profile):
  // the framework's ABI 9 calls, the settings pane's state and the launch
  // snapshot's mirror. Gets the framework in OnFrameworkReady.
  PhiContentBlocking content_blocking_;
  // Clear All Tabs: each browser's cleanup history (Undo / Redo).
  std::map<int64_t, PhiClearTabsHistory> clear_tabs_;
  // The id of the browser fullscreen exit hint toast last shown (one window
  // is in browser fullscreen at a time in practice).
  std::string fullscreen_hint_toast_id_;
  uint64_t cleared_tabs_serial_ = 0;
  uint64_t latest_confirmed_close_serial_ = 0;
  // Each user window's Undo history, by slot (PHI-2360).
  std::map<int64_t, PhiWindowUndo> window_undo_;
  struct SplitGroupOrigin {
    TabId moved;
    std::string destination_group;
    PhiUndoDelta restore;
  };
  std::map<std::pair<int64_t, std::string>, SplitGroupOrigin> split_group_origins_;
  // Close pane requests waiting for the tab to leave its split.
  struct StoredPaneClose {
    std::string split_id;
    std::string tag;
  };
  std::map<int64_t, std::map<int, StoredPaneClose>> stored_pane_closes_;
  // Per close batch (serial): the pages already archived and the Archived
  // Tabs entries written for them, which an Undo of the batch deletes.
  struct ClosedArchive {
    std::set<int> done;
    std::vector<std::string> ids;
  };
  std::map<uint64_t, ClosedArchive> closed_archives_;
  // Reopen Closed Tab ran: each window's tabs before it, how many reopens
  // still await their tab, and until when a new tab is taken for one.
  struct ReopenWatch {
    // The most recent close when the first reopen ran.
    uint64_t serial = 0;
    std::map<int64_t, std::set<int>> before;
    int pending = 0;
    uint64_t deadline = 0;
  };
  std::optional<ReopenWatch> reopen_watch_;
  // Tabs gone since the last confirmed batch removal that no batch held:
  // closed, or moved to a window whose snapshot has not come yet. One that
  // shows up elsewhere was moved and leaves the set; while any is left the
  // most recent close is unknown too.
  std::set<int> unbatched_gone_;
  // The shell slots, the browser -> slot map, the kiosks and the creations
  // in flight (docs/architecture-review.md §3.4). Every "which window"
  // question goes through here.
  PhiWindowRegistry registry_;
  // Peek and Reader View panels, the Mirage bridge and the two deferred
  // panel hops (docs/architecture-review.md §3.4). Declared after the
  // window model it reads; the framework arrives through Init.
  PhiSurfaceCoordinator surface_coordinator_{window_model_, *this};
  // Folio's native half (docs/folio-port.md): the save RPC, the extension's
  // file broker and the toasts. Mirage messages reach it before the
  // surface coordinator's.
  PhiFolio folio_{this};
  // Site previews (phi_site_preview_store.h): the process's one store.
  std::unique_ptr<PhiSitePreviewStore> site_preview_store_;
  // PhiSitePreviewStoreDelegate:
  bool SitePreviewBroadcast(const std::string& type,
                            const std::string& payload) override;
  bool SitePreviewAnyWindowOnScreen() const override;
  void SitePreviewChanged() override;
  // `sitePreview.*` replies from Mirage; true when `type` was one.
  bool HandleSitePreviewMessage(const std::string& request_id,
                                const std::string& sender,
                                const std::string& type,
                                const std::string& payload);
  // `bridge.chunk` (Mirage src/common/app-message.ts): a payload too large
  // for one message arrives as base64 slices; the last one dispatches the
  // original type with the whole payload under its own request id.
  void HandleBridgeChunk(const std::string& request_id,
                         const std::string& sender,
                         const std::string& payload);
  struct ChunkedMessage {
    std::string type;
    std::string sender;
    int total = 0;
    int received = 0;
    std::vector<std::string> parts;
    ULONGLONG started = 0;
  };
  std::map<std::string, ChunkedMessage> chunked_messages_;
  // PhiFolio::Host:
  void RespondToExtension(const std::string& request_id,
                          const std::string& json) override;
  bool BroadcastToExtensions(const std::string& type,
                             const std::string& payload_json) override;
  std::optional<PhiFolio::TabInfo> FolioFindTab(int tab_id) const override;
  int64_t FolioActiveWindow() const override;
  std::string FolioProfileOfWindow(int64_t window_id) const override;
  std::vector<int64_t> FolioWindowPerProfile() const override;
  HWND FolioShellForWindow(int64_t window_id) const override;
  bool CanClearAllTabs(BrowserId browser) const override;
  void ClearAllTabs(BrowserId browser) override;
  bool CanUndoClearTabs(BrowserId browser) const override;
  bool CanRedoClearTabs(BrowserId browser) const override;
  void UndoClearTabs(BrowserId browser) override;
  void RedoClearTabs(BrowserId browser) override;
  void NoteReopenClosedTab(bool starting) override;
  void CloseTabsUndoable(BrowserId browser,
                         const std::vector<TabId>& tabs) override;
  void RecordOpenedTab(BrowserId browser, TabId tab) override;
  // Records `tabs` as one selection-close step (registered at once for a
  // Redo) and closes them in one batch.
  bool StartCloseTabs(BrowserId browser,
                      const std::vector<TabId>& tabs,
                      PhiUndoEntry* replay = nullptr);
  std::pair<int, int> ClearTabsHistoryDepth(BrowserId browser) const override;
  std::wstring UndoMenuLabel(BrowserId browser, bool redo) const override;
  std::vector<std::string> UndoHistoryActions(BrowserId browser,
                                              bool redo) const override;
  // --- The window Undo history (phi_coordinator_undo.cc, PHI-2360) -------
  void BeginUndoGesture(int64_t slot,
                        const char* action,
                        const std::vector<std::string>& extra_spaces) override;
  void EndUndoGesture(int64_t slot) override;
  // The slot hosting `browser` (any of its Space browsers), or invalid.
  SlotId SlotOfBrowser(BrowserId browser) const;
  // Whether gestures in `slot` record: a user window showing a regular
  // Space (an Incognito Space records tab closes only, as on the Mac).
  bool UndoRecordsIn(SlotId slot) const;
  bool CanRunUndo(SlotId slot, bool redo) const;
  void RunUndo(SlotId slot, bool redo);
  // Rows of `spaces` and the strips of `browsers`, read now.
  PhiUndoState CaptureUndoState(const std::set<std::string>& spaces,
                                const std::set<int64_t>& browsers);
  // Drives the delta's rows and tabs to its after side (`forward`, a Redo)
  // or its before side (an Undo). False when nothing it names is left.
  bool ApplyUndoDelta(const PhiUndoDelta& delta,
                      bool forward,
                      PhiUndoIds& ids);
  std::string CreateSidebarSplit(SlotId slot,
                                 BrowserId browser,
                                 TabId primary,
                                 TabId secondary,
                                 const std::string& layout);
  bool BreakSidebarSplit(SlotId slot,
                         BrowserId browser,
                         const std::string& split_id);
  bool ReplayCrossGroupSplit(SlotId slot,
                             BrowserId browser,
                             PhiUndoEntry::CrossGroupSplit& split,
                             const PhiUndoIds& ids,
                             bool redo);
  bool UndoCloseEntry(PhiUndoEntry& entry, PhiUndoIds& ids);
  bool RedoCloseEntry(PhiUndoEntry& entry, PhiUndoIds& ids);
  // An Open Tab step's Undo: closes the tab while it still shows the page
  // it settled on; false (the step drops) when it is gone or was used.
  bool UndoOpenEntry(PhiUndoEntry& entry, PhiUndoIds& ids);
  // Notes the page each recorded Open Tab settled on, once it stops loading.
  void NoteOpenedTabs(const phi_framework::WindowSnapshot& snapshot);
  // Adds or transfers a history step after the batch's first removal.
  void RecordCloseEntry(BrowserId browser, const PhiClearedTabsBatch& batch);
  // A new step was recorded in `slot`: its Redo steps go.
  void DropRedo(SlotId slot);
  // A user deletion of `space_id`, read before it goes: the step's record,
  // or nullopt for a Space Undo does not bring back (Incognito, agent).
  std::optional<PhiUndoEntry> CaptureSpaceDeletion(const std::string& space_id);
  // Files it on the front window's history, in the Space it shows now.
  void RecordSpaceDeletion(PhiUndoEntry entry);
  bool UndoSpaceDeletion(SlotId slot, PhiUndoEntry& entry, PhiUndoIds& ids);
  bool RedoSpaceDeletion(PhiUndoEntry& entry);
  bool StartClearTabs(BrowserId browser, PhiUndoEntry* replay = nullptr);
  void BeginCloseBatch(BrowserId browser,
                       PhiClearedTabsBatch batch,
                       PhiUndoEntry* replay);
  bool ClearTabsRestoring(BrowserId browser) const;
  bool ClearTabsAgentHeld(BrowserId browser) const;
  // Returns the restored tabs' new ids.
  std::vector<int> RestoreClearedTabs(BrowserId browser,
                                     const PhiClearedTabsBatch& batch,
                                     PhiUndoIds& aliases);
  void NoteClearedTabs(const phi_framework::WindowSnapshot& snapshot);
  // Archives a close batch's newly confirmed pages when the window's
  // profile has Auto Archive on (GitHub issue 33).
  void ArchiveClosedPages(BrowserId browser, const PhiClearedTabsBatch& batch);
  // While reopen_watch_ holds: a new tab in `snapshot` showing a page that
  // the most recent close archived takes that entry out of the archive.
  void ForgetReopenedArchives(const phi_framework::WindowSnapshot& snapshot);
  // Before storing the snapshot, matches actual removals to close requests.
  // Returns true if this snapshot has a removal that can race with Reopen.
  bool NoteCloseRemovals(const phi_framework::WindowSnapshot& snapshot);
  std::vector<TabId> StoredPanesToDetach(
      const phi_framework::WindowSnapshot& snapshot);
  void FolioShowToast(int64_t window_id,
                      const std::wstring& title,
                      const std::wstring& message,
                      int duration_ms,
                      const std::wstring& action_label,
                      std::function<void()> action) override;
  void FolioOpenTab(const std::string& url) override;
  bool FolioWindowIsOffTheRecord(int64_t window_id) const override;
  PhiPreferences& FolioPreferences() override;
  // getWindowTheme's answer for the page that asked (OnExtensionMessage).
  void AnswerWindowTheme(const std::string& request_id,
                         const std::string& payload_json);
  // PhiSurfaceCoordinator::Host (WindowShowingTab is public, above):
  SlotId SlotForBrowser(BrowserId browser) const override;
  void PersistReaderStyle(const model::ReaderStyle& style) override;
  bool PendingReplyShape(int request_id,
                         bool* document,
                         bool* include_html) override;
  void CompleteReaderReply(int request_id, std::string json) override;
  void PostReaderExpand(BrowserId panel) override;
  void PostReaderRetire(BrowserId panel) override;
  void PostSurfaceTurn() override;
  // The services (docs/architecture-review.md §3.4). The preferences need
  // nothing but their dirty callback and exist from construction (the
  // popup chrome takes a pointer to their palette in the constructor); the
  // Space manager and the router hold the framework, the registry and the
  // window model by reference, so they are built in OnFrameworkReady once
  // the framework is known — after the members they reference, and
  // declared after them so they are destroyed first.
  PhiPreferences preferences_{[this] { ScheduleSave(StoreDomain::kSettings); }};
  PhiFirstTimeActions first_time_actions_;
  // The running browser-data import (StartBrowserImport): its request, the
  // source being imported (sources[next - 1]) and what failed so far. The
  // framework completes one source at a time; RunNextImport starts the
  // next, FinishImportRun lands the bookmarks once the last is in.
  struct ImportRun {
    PhiImportRequest request;
    size_t next = 0;
    std::optional<PhiImportSource> awaiting;
    std::vector<PhiImportSource> failed;
    std::string error_code;
    uint64_t started_tick = 0;
    bool chromium_bookmarks = false;  // Some source stages bookmarks.
    // Inside a StartBrowserImport / StartFileImport call: a refusal the
    // framework reports synchronously lands in `early_result` instead of
    // re-entering RunNextImport.
    bool dispatching = false;
    std::optional<bool> early_result;
    bool accepted = false;  // The framework took at least one source.
    // Sources whose cookies were asked for but left out: the browser was
    // running and its cookie store locked (PHI-2466).
    std::vector<PhiImportSource> cookies_skipped;
  };
  std::optional<ImportRun> import_run_;
  void RunNextImport();
  void NoteImportSourceDone(PhiImportSource source, bool success);
  void FinishImportRun();
  const data_core::BrowserStore* CoreProfileStore() const override { return &core_ui_.store(); }
  data_core::ProfileWork* CoreProfileWork() override { return core_ui_.profiles(); }
  // The account owner will bind/publish/retire this on the UI thread once
  // every persistent UI lane has been converted. Shipping gate stays closed.
  data_core::UiSession core_ui_;
  data_core::TabReader core_tabs_{core_ui_};
  bool StartPreparedCoreAccount(data_core::BrowserHost::Upgrade upgrade);
  void RetireCoreAccount();
  void TryCoreRemount();
  uint64_t core_generation_ = 0;
  uint64_t core_reconcile_generation_ = 0;
  std::string core_remount_target_;
  bool core_remount_busy_ = false;
  data_core::UpgradeValidation core_validation_;
  std::shared_ptr<data_core::UiMailbox> core_mailbox_;
  std::vector<std::pair<uint64_t,std::function<void()>>> core_retry_tasks_;
  std::unique_ptr<data_core::SessionBinding> core_binding_;
  std::shared_ptr<data_core::RetirementBarrier> core_retirement_barrier_ =
      std::make_shared<data_core::RetirementBarrier>();
  std::vector<std::thread> core_retirements_;
  bool core_unlock_started_=false;
  bool core_local_loaded_=false;
  data_core::host::SyncStatus core_sync_status_=data_core::host::SyncStatus::kUnspecified;
  std::optional<data_core::host::SyncReport> core_sync_report_;
  std::shared_ptr<int> core_owner_alive_=std::make_shared<int>(0);
  struct CoreNativePending {
    std::string account;
    data_core::host::Effect effect;
    std::shared_ptr<void> writer_fence;
    std::function<void(data_core::host::EffectCompletion)> done;
  };
  uint64_t next_core_native_request_ = 0;
  std::map<uint64_t, CoreNativePending> core_native_pending_;
  std::unique_ptr<PhiSpaceManager> space_manager_;
  std::unique_ptr<PhiUrlRouter> url_router_;
  // The menu-bar accelerators (lane 1 §1.2 cluster 17): the WH_KEYBOARD
  // hook, the fixed table and the Alt-solo state, over the preferences'
  // rebindable chords. Built in OnFrameworkReady, on the UI thread the hook
  // is scoped to.
  std::unique_ptr<PhiKeyboardAccelerators> accelerators_;
  // The Auth0 session, the feedback outbox and the Send Feedback window
  // (lane 1 §1.2 cluster 15). Needs nothing but its host, so it exists from
  // construction; Init (OnFrameworkReady) hands it the framework and the
  // user data dir.
  PhiAccountAndFeedback account_{*this};
  // The onboarding gate (see Access): resolved once the stores and the
  // session are loaded, before any window is announced.
  Access access_ = Access::kLoginRequired;
  // A Sign out in this run marked the session discard (the Mac's ADR 0012):
  // the windows it hid are emptied, and the mark consumed, before browser
  // access returns.
  bool sign_out_discard_pending_ = false;
  // Closes every tab the held user windows carry and whatever surface hangs
  // off them, then consumes the framework's mark.
  void DiscardSignedOutSession();
  std::unique_ptr<PhiOnboardingWindow> onboarding_;
  // The shadow browser the onboarding window embeds the hosted login in.
  BrowserId onboarding_browser_;
  bool onboarding_browser_pending_ = false;
  // Resolves access at startup (session + phase, guest choice, skip).
  void ResolveInitialAccess();
  // Access moved to guest / signed in: held shells show, onboarding goes.
  void GrantAccess(Access access);
  // A sign-out re-arms the gate: shells hide, onboarding shows at Login.
  void RequireLogin();
  void OpenOnboarding(PhiOnboardingWindow::Page page);
  void CloseOnboarding();
  void RequestOnboardingBrowser();
  // After every auth change: a sign-in from Guest Mode routes through the
  // account's onboarding phase; the onboarding window advances.
  void DeferGuestWriterHandoff(const std::string& subject);
  void ReconcileAccessAfterAuth();

  // PhiAccountAndFeedback::Host:
  void OpenUrlInFirstUserSlot(const std::string& url) override;
  void OpenHostedLogin(const std::string& url) override;
  void NoteAccountChanged() override;
  std::string SyncSummaryPhaseName() const override;
  // The shared store-tab/split bodies behind the menu (append, bookmark
  // unbound) and drag (placed + bound) entry points.
  // One cell from live tab(s), by STABLE id: a single (tab_b 0) or a split
  // (both panes), as a pin or a bookmark under `parent_guid`, at
  // `insert_index` among its siblings (INT_MAX = end), bound when `bind`.
  // Returns the new guid, empty on refusal.
  std::string StoreTabsById(SlotId slot,
                            TabId tab_a,
                            TabId tab_b,
                            bool as_bookmark,
                            const std::string& parent_guid,
                            int insert_index,
                            bool bind);
  // A live tab bound by tag to a stored row: which browser holds it, its
  // id, and whether it is the row's pane B.
  struct BoundTab {
    BrowserId browser;
    TabId tab;
    int pane = 0;  // 0 = pane A … 3 = the fourth pane.
  };
  // Every live tab (any browser the model knows) bound to the row `guid`.
  std::vector<BoundTab> TabsBoundTo(const std::string& guid) const;
  // The Move transition table (SidebarMove).
  bool ApplyMove(SlotId slot, const SidebarMove& move, const SidebarTree& tree);
  // A sidebar drop's tab move: before `anchor` (0 = the end), joining
  // `group` when it is set. A join is re-anchored where the framework can
  // resolve it (PHI-2179).
  bool MoveTabForDrop(BrowserId browser,
                      int tab,
                      int anchor,
                      const char* group);
  // Opens a closed cell's pane(s) as live tab(s) bound to it; returns pane
  // A, invalid on refusal.
  TabId OpenCell(BrowserId browser, const std::string& guid);
  // SetTabTagById + a model pull, so the row rebuild this gesture posts
  // already sees the tag (see the definition for why the push is not enough).
  void TagTab(BrowserId browser, int tab_id, const char* tag);
  // Rewrites every pane of the split cell `guid` in place (two to four, in
  // slot order); the cell keeps its guid.
  bool RewriteStoredSplit(const std::string& guid,
                          const std::vector<PhiRow::ExtraPane>& panes);
  // Former host verbs, now internal to Apply and the agent dialect.
  bool ConvertStoredRow(SlotId slot,
                        const std::string& guid,
                        bool to_bookmark,
                        const std::string& parent_guid,
                        int index);
  // Whether `guid` lies anywhere under the folder `folder`.
  bool FolderHolds(const std::string& folder, const std::string& guid) const;
  // Copies `row` (a folder with everything under it, or one bookmark) into
  // `space_id` under `parent` ("" = the root); returns the copy's guid.
  std::string CloneBookmarkSubtree(const PhiRow& row,
                                   const std::string& profile_id,
                                   const std::string& space_id,
                                   const std::string& parent);
  bool MoveStoredRowToSpace(const std::string& guid,
                            const std::string& space_id,
                            bool clone) override;  // Also the Library's.
  // The one creation flow behind RequestCreateSpaceWithOptions (activates
  // the new Space in `slot`) and RequestCreateSpaceInBackground (does not).
  bool QueueCoreSpaceWithOptions(int64_t slot,const PhiNewSpaceSpec& spec,bool activate);
  std::string CreateSpaceWithOptions(int64_t slot,
                                     const PhiNewSpaceSpec& spec,
                                     const char* surface,
                                     bool activate);
  // A slot whose window shows `space_id`, for the favicon service's
  // per-profile lookup; any user slot when none does.
  SlotId SlotShowingSpace(const std::string& space_id) const;
  void RequestTabToSpace(SlotId slot,
                         TabId tab,
                         const std::string& space_id,
                         bool move);
  // A multi-selection's tabs, in list order, to `space_id` (the Mac's
  // SpaceManager.moveTabs / cloneTabs): the source browser is read once, so
  // the window switching Spaces after the first tab does not redirect the
  // rest, and the tabs arrive in the order they had.
  void RequestTabsToSpace(SlotId slot,
                          const std::vector<TabId>& tabs,
                          const std::string& space_id,
                          bool move);
  // RequestTabToSpace's transfer, from an explicit source browser.
  void TransferTabToSpace(PhiShellWindow* source,
                          BrowserId source_browser,
                          TabId tab,
                          const std::string& space_id,
                          bool move);

  // Lazy Space restore (docs/architecture-review.md §3.4): the ghosts, the
  // cold-start plan, the receipts and the last-active Space, over
  // PhiRestore.json. Holds the framework by reference, so it is built in
  // OnFrameworkReady.
  std::unique_ptr<PhiSessionRestore> session_restore_;
  // PhiSessionRestore::Host:
  std::string ActiveSpaceOfLiveWindow() const override;
  bool HasSpace(const std::string& space_id) const override;
  void ArmColdStartFallback(unsigned delay_ms) override;
  void DisarmColdStartFallback() override;
  void NoteRestorePlanned(const char* reason) override;
  void NoteRestoring() override;
  bool RestoreSettled() const override;
  void OnRestoreSettled(const char* reason) override;
  bool CollectRestoreGroups(
      std::vector<PhiSessionRestore::LiveGroup>* out) override;
  // Rebuilds the restore record's window groups from the live windows
  // (PHI-2444; a no-op while the record is frozen).
  void RefreshRestoreRecord();
  // --- Links from other applications (PHI-2362) ------------------------------
  bool ExternalOpenReady() const;
  void DrainExternalUrls();
  // One link: the Mac's forwardOpenURLsToChromium decision with the URL
  // rules (`use_rules`), else straight into the key window.
  void OpenExternalUrl(const std::string& url, bool use_rules);
  void OpenExternalInSpace(const std::string& space_id, const std::string& url);
  void OpenExternalInKiosk(const std::string& url,
                           const std::string& identity_space_id);
  // The Space the next Kiosk the client asks for should prefer (PHI-2362):
  // OpenUrlInKiosk announces its window through OnBrowserWindowCreated,
  // which takes it. Valid until `kiosk_preferred_space_deadline_`
  // (GetTickCount64 ms), so a Kiosk opened later by anything else never
  // inherits it.
  std::string kiosk_preferred_space_;
  uint64_t kiosk_preferred_space_deadline_ = 0;
  void OpenExternalUnmatched(const std::string& url);
  // The window a Space's external link goes to (the Mac's
  // openExternalURLsPastRestoreGate): one showing the Space (the key window
  // first), else one holding it behind another Space, else the key window;
  // null with no user window.
  PhiShellWindow* ExternalLinkWindowFor(const std::string& space_id);
  std::vector<std::string> pending_external_urls_;
  int external_open_attempts_ = 0;
  // SetWindowClose for a slot's browsers with the slot's parked ghosts;
  // an empty `close_id` takes a record back (PHI-2388).
  void SendWindowCloseRecord(const std::string& close_id,
                             const std::vector<int64_t>& window_ids,
                             int64_t front_window_id);
  // Which Space the cold start should rebuild eagerly: the one that was
  // active when the last run ended.
  std::string LastActiveSpaceId() const;
  // Message-window (msg_hwnd_) timer ids. (Id 1 was the profile-creation
  // poll; OnProfileCreated made it redundant.)
  // Agent-space / shadow-window keep-alive sweep (the Mac's 10 s tick) —
  // also sweeps the creations in flight (registry_ and profile_service_).
  static constexpr UINT_PTR kAgentSpaceSweepTimer = 2;
  static constexpr UINT kAgentSpaceSweepIntervalMs = 10 * 1000;
  // The operating mask's idle/takeover sweep.
  static constexpr UINT_PTR kAgentDriveSweepTimer = 3;
  // (Id 4 was the deferred-verb drain; it is the dispatcher's own timer on
  // its own window now.)
  // The one coalesced-save timer (ScheduleSave / FlushDirtyStores). Armed
  // when the first domain goes dirty, never re-armed by later marks, so a
  // steady stream of edits still lands on disk every kSaveDelayMs.
  static constexpr UINT_PTR kSyncWriterRetryTimer = 20;
  static constexpr UINT_PTR kCoreCommandRetryTimer = 21;
  static constexpr UINT_PTR kCoreRemountTimer = 22;
  static constexpr UINT_PTR kSaveTimer = 5;
  static constexpr UINT kSaveDelayMs = 250;
  // Cold start armed an eager set: if no user window is up once the replay
  // settles, open a default shell (lane 4 §6 item 6). Armed for the replay
  // to have its say, re-armed shorter once the park list has landed.
  static constexpr UINT_PTR kColdStartFallbackTimer = 6;
  static constexpr UINT_PTR kWindowlessRestoreTimer = 7;
  // Chromium's own blank window, hosted on a Space whose window from the
  // last run is still parked: that window is materialized into the slot in
  // its place (TryAdoptParkedWindow). Tried a beat after hosting, and again
  // while the framework refuses for now (a replay of that profile running).
  static constexpr UINT_PTR kAdoptParkedTimer = 8;
  // Frees controllers RemoveSlot parked once their nested loops are gone.
  static constexpr UINT_PTR kParkedControllersTimer = 9;
  static constexpr UINT kParkedControllersRetryMs = 50;
  // QuitApp's abandon check (OnQuitAbandonTimer).
  static constexpr UINT_PTR kQuitAbandonTimer = 10;
  static constexpr UINT kQuitAbandonMs = 10 * 1000;
  // The Arc migration's continuations (PostArcMigrationStep), run from the
  // message loop rather than inside the framework callback that produced
  // them; and the deadline for the window it opens per profile.
  static constexpr UINT_PTR kArcMigrationStepTimer = 11;
  static constexpr UINT_PTR kArcMigrationWindowTimer = 12;
  // Links opened from other applications waiting for the app to be ready
  // (PHI-2362, the Mac's coldOpenURLForwardDelay): retried every 0.5 s,
  // 8 times (about 4 s), then opened without waiting any longer.
  static constexpr UINT_PTR kExternalOpenTimer = 13;
  static constexpr UINT kExternalOpenRetryMs = 500;
  static constexpr int kExternalOpenMaxAttempts = 8;
  static constexpr UINT kArcMigrationWindowTimeoutMs = 30 * 1000;
  // The wait for a new profile to reach Local State before the migration
  // writes anything bound to it (polled; Chromium commits it lazily).
  static constexpr UINT_PTR kArcMigrationPersistTimer = 14;
  static constexpr UINT kArcMigrationPersistPollMs = 250;
  static constexpr int kArcMigrationPersistTries = 240;  // A minute.
  // Posted by PhiArcJournalWriter's thread once a journal write landed
  // (WM_APP + 1 to + 18 are phi_coordinator.cc's).
  static constexpr UINT kArcJournalSavedMessage = WM_APP + 19;
  // The same results, polled while journal writes are outstanding: a notice
  // the writer could not post does not leave the run waiting for good.
  static constexpr UINT_PTR kArcJournalPollTimer = 15;
  static constexpr UINT kArcJournalPollMs = 1000;
  // The deadline for the migration's history probe (QueryHistory answers
  // once, but nothing else would end the wait), and the wait after a run
  // before its last imported history is recorded as on disk (PHI-2465).
  static constexpr UINT_PTR kArcHistoryProbeTimer = 16;
  static constexpr UINT kArcHistoryProbeTimeoutMs = 10 * 1000;
  static constexpr UINT_PTR kArcHistorySettleTimer = 17;
  // PHI-2501: the restore offer waits for the launch's windows to settle
  // (re-armed by each skipped profile), and the blank windows close a beat
  // after the restore it ran settles.
  static constexpr UINT_PTR kCrashOfferTimer = 18;
  static constexpr UINT kCrashOfferDelayMs = 2500;
  static constexpr UINT_PTR kCrashRestoreDoneTimer = 19;
  static constexpr UINT kCrashRestoreDoneDelayMs = 1000;
  static constexpr UINT kAdoptParkedDelayMs = 250;
  static constexpr int kAdoptParkedTries = 20;
  // How long opens wait for a windowless session restore before they go ahead
  // on their ordinary path.
  static constexpr unsigned kWindowlessRestoreWatchdogMs = 15 * 1000;
  // How long a RequestBrowser / CreateProfile request may stay unanswered
  // before the sweep presumes it lost and fails any waiting reply with
  // create_timeout. The framework has no failure callback for either.
  static constexpr uint64_t kCreateTimeoutMs =
      PhiProfileService::kCreateTimeoutMs;
  // Arms the sweep while anything needs sweeping (agent Spaces, shadow
  // windows, creations in flight) and stops it once nothing does.
  void UpdateSweepTimer() override;
  // Notes the Space the user is in (the restore service's last-active
  // Space, what LastActiveSpaceId() answers before any window is live) —
  // on every switch; written by the coalesced restore save.
  void NoteActiveSpace(const std::string& space_id);
  // The global framework mirrors (peek switches, display language) are
  // pushed once, on the first OnProfileLoaded; later loads push only the
  // per-profile restore choice.
  bool global_mirrors_pushed_ = false;
  // The JSON error a waiter gets when its creation never arrived (the
  // dispatcher's deferred-reply slot, answered by the sweep).
  static constexpr char kCreateTimeoutReply[] =
      "{\"ok\":false,\"error\":\"create_timeout\"}";
  // ... and when the request could not be made at all.
  static constexpr char kCreateFailedReply[] =
      "{\"ok\":false,\"error\":\"create_failed\"}";
  // Hands the display language to the framework, which owns Chromium's own
  // locale (context menus, error pages, Accept-Language). The client catalog
  // and Chromium keep separate copies of the choice, so this runs both when
  // it changes and once at startup, where it reconciles a preference file
  // that was edited while the browser was not running.
  void PushDisplayLanguageToChromium();
  // The signed-in (or Guest) account's local data (docs/user-data-parity.md):
  // its LocalStore — Spaces, URL rules, pinned tabs, bookmarks, profiles,
  // the pin scope — and its account defaults, both under
  // <UserData>\Phi\users\<account>. Declared before tab_store_, which
  // reads the store.
  store::LocalStore local_store_;
  std::unique_ptr<PhiTabArchive> tab_archive_;
  PhiAccountDefaults account_defaults_;
  // The account whose data is open (kGuestAccountId for Guest Mode and the
  // pre-login placeholder), and the user-data-dir it lives under.
  std::string data_account_;
  std::wstring user_data_dir_;
  // PHI-2501, the skipped post-crash restore: the profiles the framework
  // named, whether the offer was made (once per run), the profile it
  // restores first, the blank startup windows it keeps (closed once the
  // restore brings windows back), and whether that restore is running.
  std::set<std::string> crash_skipped_profiles_;
  bool crash_offer_made_ = false;
  bool crash_restore_in_flight_ = false;
  std::string crash_startup_profile_;
  std::vector<BrowserId> crash_blank_windows_;
  void OfferSkippedCrashRestore();
  void RestoreSkippedCrashSession();
  void FinishSkippedCrashRestore();
  // The window is a blank startup window: only new-tab pages, or nothing.
  bool IsBlankStartupWindow(BrowserId browser) const;
  // What RememberStartupProfile last wrote ("" = nothing yet this run).
  std::string startup_profile_written_;
  bool orphan_profile_cleanup_ran_ = false;
  // Opens `account_id`'s store and defaults (creating its directory), and
  // points the Space manager, the router and the restore service at them.
  // With `reconcile_windows`, windows showing a Space the account does not
  // have retreat to its default Space (an account switch at runtime).
  void OpenDataAccount(const std::string& account_id, bool reconcile_windows);
  // The data account the current session and access choice resolve to; a
  // different one than is open is switched to.
  void SyncDataAccountToAccess();
  // Copies every Chromium profile's display name onto its ProfileModel row.
  void MirrorProfileNames();
  // Tells Chromium sync who the account is now: signed in (the session's
  // subject), or signed out (no session, or Guest Mode — the Mac answers {}
  // for a guest).
  void SyncChromiumAccount();
  PhiChromiumSync chromium_sync_;
  // Builds, keeps or retires the key layer for the account now signed in
  // (the Mac's buildSyncKeyControllerIfNeeded / invalidateSyncKeyController)
  // and starts its silent unlock when it is new.
  void UpdateSyncKeyService();
  // The key layer's snapshot moved: hand Chromium the exposed keys.
  void OnSyncKeysChanged();
  // The user's Chromium profiles as the key layer pairs them.
  std::vector<keys::LocalProfile> SyncLocalProfiles();
  std::unique_ptr<PhiSyncKeyService> sync_keys_;
  // True while Phi native sync lands bookmarks / pins into local_store_.
  bool owned_sync_applying_ = false;
  // Clears the row tag of every open tab whose stored row is gone.
  void UnbindTabsOfMissingRows();
  // Signing in from Guest Mode (docs/user-data-parity.md S6, the Mac's
  // GuestDataMigration): BeginGuestMigration closes the Guest store and
  // moves its data into `target` before the target opens;
  // FinishGuestMigration, after it opened, rebinds open tabs to the
  // imported rows and removes the Guest directory.
  void BeginGuestMigration(const std::string& target);
  void FinishGuestMigration(const std::string& target);
  // The imported rows' ids by their Guest ids (the receipt's modelGUIDs)
  // while a migration is between Begin and Finish; empty otherwise.
  std::map<std::string, std::string> guest_rebind_;
  // A Space-only transfer has no tab IDs. Its receipt still completes the handoff.
  std::string guest_committed_account_;
  bool guest_cleanup_pending_ = false;
  std::string guest_transfer_notice_subject_;
  // Sync's automatic profile creations waiting for their basename, by the
  // display name requested.
  std::map<std::string, std::vector<std::function<void(const std::string&)>>>
      sync_profile_creations_;
  // The profile ids the key layer last resolved against; a change re-runs
  // the silent unlock + resolve (the Mac's $profiles subscription).
  std::set<std::string> sync_profile_ids_;
  // Pinned tabs and bookmarks as cells, over local_store_.
  PhiTabStore tab_store_;
  // The OnBrowserWindowCreated branches. Each adopts `hwnd` for `browser`.
  // A requested kind whose pending record names a slot that is gone, and a
  // peek/reader whose opener is gone, fall back to HostUserShell.
  void HostUserShell(BrowserId browser, HWND hwnd, bool incognito,
                     const std::string& first_space = std::string());
  // The Space a new user window of `profile_id` opens on when the default
  // Space is bound to ANOTHER profile ("" = the default Space, as before).
  std::string SpaceForUserBrowser(const std::string& profile_id) const;
  // Records the default Space's profile for the next launch's startup
  // browser (phi_startup_profile.h); a no-op when it is unchanged.
  void RememberStartupProfile();
  // GitHub #36 (PHI-2419): drops client data bound to profile ids that are
  // not in Chromium's profile list — left behind when Phi exited before an
  // older framework wrote Local State, so the next new profile would reuse
  // the id and inherit them. Once per launch, after the stores load and
  // before anything can create a profile. Skipped when the list is empty or
  // unreadable; Default is never touched. In an account with native sync
  // state, Spaces and pins are kept (deleting them would publish the
  // deletion to every device); only local-only data goes. Skipped as a
  // whole when Local State looks reset (an orphan was listed at an earlier
  // launch, PhiKnownProfiles.json).
  void CleanUpOrphanedProfileData();
  bool AttachRequestedSpaceBrowser(BrowserId browser,
                                   HWND hwnd,
                                   const PendingCreation& pending);
  // A requested Space browser with no slot to join — none was asked for
  // (the default-shell rescue, OpenUserSpaceWindow) or the slot closed
  // meanwhile: a regular shell whose first Space it is (the Mac mints a
  // slot). `pending.background` keeps it behind the foreground window.
  void HostRequestedSpaceShell(BrowserId browser,
                               HWND hwnd,
                               const PendingCreation& pending);
  // A kSpace browser whose request expired before it came, carrying URLs
  // to open: hosted as a shell of its own (its Space if it still exists in
  // the browser's profile, else where a user window of the profile lands)
  // with those URLs, instead of being closed with them.
  void HostLateSpaceBrowser(BrowserId browser,
                            HWND hwnd,
                            const phi_framework::WindowCreation& creation,
                            PendingCreation late);
  // What every requested Space browser gets once it is hosted: the URLs
  // that waited for it (bypassing URL routing) and its waiting reply.
  void FinishRequestedSpaceBrowser(BrowserId browser,
                                   const PendingCreation& pending);
  void HostAgentWindow(BrowserId browser,
                       HWND hwnd,
                       bool incognito,
                       const PendingCreation& pending);
  // A window restore rebuilt under its previous-session id: hosted on the
  // Space that remembers it — joining a slot, or a shell of its own when
  // none can take it (never as the default Space, release review B6).
  // `profile_id` is the window's own profile ("" = unknown). False when no
  // Space claims it: the caller hosts it as a user window.
  bool AttachRestoredGhost(BrowserId browser,
                           HWND hwnd,
                           BrowserId restored_from,
                           const std::string& profile_id);
  // PHI-2287 (mac ADR 0013): a window Undo Close re-created from an entry
  // stamped with its Space (creation.restored_space_id). It opens on that
  // Space; a member of a Window that closed as a whole goes into the slot
  // the set's first arriving member opened, the front one shown and the
  // rest behind it; a member whose Space was deleted, is an agent Space or
  // moved to another profile since is closed recording nothing. False when
  // the caller should host it as before (a lone entry with no Space to go
  // back to).
  bool AdoptUndoClosedWindow(BrowserId browser,
                             HWND hwnd,
                             const phi_framework::WindowCreation& creation);
  bool HostSurfacePanel(const phi_framework::WindowCreation& creation);
  // A tear-off's drop point, waiting for the new window it asked for (the
  // Mac's pendingTearOffWindowPlacement): the next shell opens around it.
  // `tear_off_drop_at_` is the tick it was noted at; 0 = none pending.
  POINT tear_off_drop_{};
  ULONGLONG tear_off_drop_at_ = 0;
  // Chromium profiles (docs/architecture-review.md §3.4): the async
  // creation with tokens, rename/delete, the listing reads, the engines
  // and the download directory. Holds the framework by reference, so it is
  // built in OnFrameworkReady.
  std::unique_ptr<PhiProfileService> profile_service_;
  // PhiProfileService::Host:
  void CompleteProfileReply(int reply_id, std::string json) override;
  void FillSpaceFormProfile(SlotId slot,
                            const std::string& profile_id) override;
  void SyncPairingProfileCreated(const std::string& display_name,
                                 const std::string& profile_id) override;
  void ArcMigrationProfileCreated(const std::string& display_name,
                                  const std::string& profile_id) override;
  // PhiArcMigration::Host (phi_coordinator_arc_migration.cc):
  void ArcMigrationRequestProfile(const std::string& display_name) override;
  std::vector<std::pair<std::string, std::string>> ArcMigrationProfiles()
      override;
  bool ArcMigrationCreateSpace(const std::string& space_id,
                               const std::string& name,
                               const std::string& profile_id,
                               const std::string& icon,
                               const std::string& theme_id) override;
  bool ArcMigrationHasSpace(const std::string& space_id,
                            const std::string& profile_id) override;
  std::set<std::string> ArcMigrationAllProfileIds() override;
  bool ArcMigrationProfileHasData(const std::string& profile_id) override;
  std::vector<std::string> ArcMigrationSpacesOf(
      const std::string& profile_id) override;
  bool ArcMigrationSaveJournal(const PhiArcJournal& journal,
                               uint64_t seq) override;
  // The journal writes that landed, handed to the run (on
  // kArcJournalSavedMessage).
  void TakeArcJournalResults();
  // Builds arc_journal_writer_ on first use; false without a message window.
  bool EnsureArcJournalWriter();
  bool ArcMigrationProfilePersisted(const std::string& profile_id) override;
  void ArcMigrationAwaitPersisted(const std::string& profile_id) override;
  void PollArcMigrationPersisted();
  PhiTabStore& ArcMigrationTabStore() override { return tab_store_; }
  void ArcMigrationOpenWindow(const std::string& profile_id,
                              const std::string& space_id) override;
  void ArcMigrationImportData(int64_t window_id,
                              const std::string& profile_id,
                              const std::string& space_id,
                              const std::string& source_directory,
                              bool with_history,
                              bool with_rest) override;
  void ArcMigrationProbeHistory(const std::string& profile_id,
                                double before) override;
  void OnArcHistoryProbeTimeout();
  // Records the history of the Arc profiles a finished run imported last as
  // on disk, once Phi stayed up kPhiArcHistorySettleSeconds (PHI-2465).
  void SettleArcMigrationHistory();
  void ArcMigrationSettleWindow(int64_t window_id) override;
  void ArcMigrationProgress(const PhiArcMigration::Progress& progress) override;
  void ArcMigrationFinished(PhiArcMigration::Report report) override;
  void ShowArcMigrationReport(const PhiArcMigration::Report& report);
  // PhiMigrationWindow::Host (phi_coordinator_arc_migration.cc): Start in
  // the preview window.
  PhiMigrationStartResult StartArcMigration(PhiArcMigrationSelection selection,
                                            PhiMigrationSnapshot shown,
                                            HWND owner,
                                            HWND invoker) override;
  // The browser window "Migrate from Arc…" was invoked from, when it is a
  // regular (not incognito) window showing a regular Space; else null.
  PhiShellWindow* ArcMigrationInvoker(HWND shell) const;
  // Everything Start depends on, read again; kStarted means "go on".
  // The cheap part of the above: framework, account, invoker, nothing
  // running. kStarted means "go on".
  PhiMigrationStartResult RecheckArcMigrationState(const std::string& account_id,
                                                   HWND invoker);
  // Every Phi profile name in use (the plan never reuses one).
  std::vector<std::string> ArcMigrationTakenNames();
  PhiMigrationStartResult RevalidateArcMigration(const std::string& account_id,
                                                 HWND invoker,
                                                 PhiMigrationSnapshot* fresh);
  // A Space window the migration asked for arrived (FinishRequestedSpaceBrowser)
  // and an import it started ended (FinishImportRun).
  void NoteArcMigrationWindow(BrowserId browser, const std::string& space_id);
  void NoteArcMigrationImportDone(bool success,
                                  bool started,
                                  bool cookies_skipped);
  // Runs `step` on a later turn of the message loop, in order.
  void PostArcMigrationStep(std::function<void()> step);
  void RunArcMigrationSteps();
  void OnArcMigrationWindowTimeout();
  // The per-account record of finished migrations (the Mac's
  // addMigratedBrowserSource), and the check a new run warns on.
  std::wstring ArcMigrationMarkerPath();
  std::wstring ArcMigrationMarkerPath(const std::string& account);
  // The journal beside the marker (phi_arc_migration_journal.h).
  std::wstring ArcMigrationJournalPath();
  // The Arc Spaces of `sidebar` an earlier migration on this account
  // already brought over (`full_plan` = every Space ticked).
  std::set<std::string> ArcMigratedSpaceIds(
      const PhiArcSidebar& sidebar,
      const PhiArcMigrationPlan& full_plan);
  void RecordArcMigration(const PhiArcMigration::Report& report);
  // The run (built on first use) and its posted continuations.
  std::unique_ptr<PhiArcMigration> arc_migration_;
  // The running migration's history choice (PhiArcMigrationSelection's).
  int arc_migration_history_limit_ = kPhiDefaultHistoryImportLimit;
  // The user chose "Migrate Without Cookies" while Arc was running
  // (PHI-2466): the run's imports leave cookies out.
  bool arc_migration_without_cookies_ = false;
  std::string arc_migration_report_account_;
  // The account the running (or last) migration started on.
  std::string arc_migration_account_;
  // The profile ArcMigrationAwaitPersisted waits on, and the polls left.
  std::string arc_migration_persist_profile_;
  int arc_migration_persist_tries_ = 0;
  base::DictValue arc_migration_report_;
  std::vector<std::function<void()>> arc_migration_steps_;
  // Writes the journal off the UI thread; built on the first save.
  std::unique_ptr<PhiArcJournalWriter> arc_journal_writer_;
  // The history probe in flight (its replies before a newer one are stale).
  uint64_t arc_history_probe_ = 0;
  // Report::history_unsettled of the last run, and its account.
  std::vector<std::string> arc_history_unsettled_;
  std::string arc_history_unsettled_account_;
  void OpenSpaceOnNewProfile(SlotId slot,
                             const std::string& profile_id) override;
  void NoteProfilesChanged() override;
  bool AnySpaceUsesProfile(const std::string& profile_id) const override;
  void OpenAgentWindowOnProfile(PendingProfile request,
                                const std::string& profile_id) override;
  bool IsAgentProfile(const std::string& profile_id,
                      const std::string& display_name) const override;
  void MarkAgentOnlyProfile(const std::string& profile_id,
                            bool dedicated) override;

  // --- Agent Spaces, shadow windows and the operating mask ----------------
  // (docs/architecture-review.md §3.4, lane 1 §1.2 clusters 12 and 18.)
  PhiAgentSpaceManager agent_manager_{*this};
  // PhiAgentSpaceManager::Host:
  PhiShellWindow* ControllerForAgentWindow(BrowserId window_id) override;
  PhiShellWindow* ControllerForSlot(int64_t slot) override;
  PhiShellWindow* SlotHostingAgentTask(const std::string& task_id) override;
  void RebindAgentBrowser(BrowserId browser, int64_t slot) override;
  void ShowAgentHandoffPrompt(const std::string& task_id,
                              const std::string& message) override;
  void DismissAgentHandoffPrompt(const std::string& task_id) override;
  void AgentRunStateChanged() override;
  // View ▸ Agent Autoview's rule (the Mac's autoViewReevaluate): stay put
  // while the watched task is running or the user holds it; otherwise
  // surface the lowest-numbered running, agent-owned task. Runs on the
  // posted turn after every run-state edge, never inside one.
  void AutoViewReevaluate();
  PhiShellWindow* FirstUserController();
  void InvalidateUserSlots() override;
  void InvalidateAll() override;
  void BroadcastControlEvent(const std::string& type,
                             const std::string& payload_json) override;
  void CompleteAgentReply(int reply_id, std::string json) override;
  // Keep-alive sweep (kAgentSpaceSweepTimer): completes and closes expired
  // spaces and shadows, and fails the creations that never arrived.
  void SweepAgentSpaces();

  // --- Credentials (the skill's agent password surface) --------------------
  // The vault providers, the grants, the audit and the approval prompt
  // (lane 1 §1.2 cluster 5). Writes the consent file's credential half;
  // declared after consent_ (above), which it holds by reference.
  PhiCredentialService credentials_{
      consent_, *this, [this] { ScheduleSave(StoreDomain::kConsent); }};
  // PhiCredentialService::Host:
  HWND CredentialPromptOwner() override;
  void NoteCredentialConsentChanged() override;

  // The framework delegate (docs/architecture-review.md §3.4): record or
  // forward, nothing else. Declared LAST so it is destroyed first — the
  // framework can no longer reach a half-torn-down coordinator through it.
  PhiFrameworkDispatcher framework_dispatcher_{*this};
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_COORDINATOR_H_
