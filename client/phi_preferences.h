// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_PREFERENCES_H_
#define PHIBROWSER_WIN_CLIENT_PHI_PREFERENCES_H_

#include <windows.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_account_storage.h"
#include "client/phi_data_core_ui_session.h"
#include "client/phi_animator.h"
#include "client/phi_app_model.h"
#include "client/phi_prompt.h"
#include "client/phi_settings_types.h"
#include "client/phi_store.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"

namespace phi_client {

// The client's preferences service (docs/architecture-review.md §3.4, the
// PhiPreferences row): layout, theme, the general prefs, shortcuts, restore,
// peek, language and the developer gates — one model::PhiSettings, one
// PhiPreferences.json, and the palette derived from the theme.
//
// It is the ChromePrefsHost of §3.5: what a shell reads for its layout,
// palette and bookmark-bar flags is answered here directly.
//
// RULES. Every setter is idempotent (an unchanged value is a no-op), marks
// the store dirty through the callback taken at construction (the
// coordinator's ScheduleSave, so coalescing stays in one place) and then
// tells the observers WHICH domain moved. The service pushes nothing
// itself: the windows, the framework mirrors (restore, peek, language) and
// telemetry are the coordinator's observer, and the settings window's
// repaint rides the same notification — the 36 static
// PhiSettingsWindow::Refresh() calls the setters used to make are gone.
class PhiPreferences : public ChromePrefsHost {
 public:
  // Which preference domain a notification is about. One value per
  // fan-out the coordinator used to hand-write after each setter.
  enum class PreferenceChange {
    kAccess,         // Guest choice / onboarding phase (the gate re-reads).
    kLayoutMode,     // Every slot re-lays out (ApplyLayoutMode).
    kSidebarWidth,   // Every slot re-fits its content.
    kTheme,          // Theme id or appearance: the palette was re-resolved.
    kSaturation,     // The slider: the palette was re-resolved.
    kNewTab,
    kFullUrl,        // The address fields repaint.
    kPreviews,
    kOpenIndicators,  // The sidebar's open-tab dots: every sidebar repaints.
    kDimUnloaded,     // The reclaimed-tab dimming: every sidebar repaints.
    kTabClosing,      // Both tab-closing switches: read at the click or menu.
    kLinkGroups,      // Group tabs opened from links: read at each new tab.
    kNewTabsAtTop,    // New tab placement: every sidebar moves its New Tab row.
    kKeepPinnedLoaded,  // Every sidebar pushes its pinned tabs' state again.
    kSitePreviews,    // Content aware tab preview: the store and the sidebars.
    kBottomBar,       // A bottom-bar button came or went: every slot re-fits.
    kSpaceSwitcher,   // The Space switcher moved: every slot re-fits.
    kBookmarkRoot,    // A Space's bookmark root: every sidebar rebuilds.
    kTextSize,  // The chrome's text size: fonts and row heights re-fit.
    kSidebarTransparency,  // The acrylic slider: every slot re-applies it.
    kPeek,           // The peek switches: the framework mirror is due.
    kPeekPanelSize,  // Open Peek panels re-fit to the new width.
    kKiosk,          // The Ctrl+Alt-click switch: the framework mirror is due.
    kRestore,        // The per-profile framework mirror is due.
    kBookmarkBar,    // Either bar flag: every slot re-fits its content.
    kLanguage,       // The preference: Chromium's locale mirror is due.
    kLocaleStrings,  // The ACTIVE catalog changed: rebuild every string.
    kShortcuts,      // The override table (the hook reads chords live).
    kDeveloper,
    kAgentControl,    // The master agent switch (Developer ▸ Agent control).
    kAgentAutoView,   // View ▸ Agent Autoview: the coordinator re-evaluates.
    kAgentUserSpaces,
    kAnalytics,      // The telemetry consent.
    kPinScope,       // The write-through mirror of the tab store's scope.
    kSyncedMisc,     // A synced value with no Windows consumer yet changed.
    kFolio,          // Folio's folder or auto-save opt-in (re-arm Mirage).
    kMiniPlayer,     // The Mini Player switch or mode: the framework mirror
                     // and every sidebar's card are due.
    kAnimation,      // Appearance ▸ Animation effects (read at each animation).
  };
  class Observer {
   public:
    virtual void OnPreferencesChanged(PreferenceChange what) = 0;

   protected:
    virtual ~Observer() = default;
  };

  // A mutation writes nothing itself: it calls `dirty`, and the owner folds
  // the write into its coalesced-save timer (then calls Save()).
  using DirtyCallback = std::function<void()>;
  explicit PhiPreferences(DirtyCallback dirty);
  ~PhiPreferences() override;

  PhiPreferences(const PhiPreferences&) = delete;
  PhiPreferences& operator=(const PhiPreferences&) = delete;

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  // --- The store ----------------------------------------------------------
  // Binds the store to `user_data_dir` and loads it (a missing file imports
  // the pre-phase-3 files, a corrupt one is quarantined and defaults stand),
  // then applies what the loaded values drive here: the client catalog's
  // language and the palette. No observer hears a load.
  void Load(const std::wstring& user_data_dir);
  // Binds the ACCOUNT-SCOPED values to the open account (the Mac keeps them
  // in the account's defaults and beside its store): the sidebar width
  // (lastKnownSidebarWidth) and the shortcut overrides
  // (<account>\CustomShortcuts.json). Observers hear what changed. Null
  // unbinds (the account-scoped values fall back to their defaults).
  void BindAccount(PhiAccountDefaults* defaults);
  // Writes the model. The owner's flush is the only caller.
  void Save();
  // The whole model, read-only. Every field the coordinator or the verb
  // ladder reads comes from here; every write goes through a setter.
  const model::PhiSettings& settings() const;
  // UI-sequence binding. Core-owned values are projected, never saved into
  // the legacy model; local-only preferences retain their existing store.
  void BindCore(data_core::UiSession* session);
  void CoreViewChanged();

  // --- ChromePrefsHost ------------------------------------------------------
  PhiLayoutMode LayoutMode() const override;
  void RequestLayoutMode(PhiLayoutMode mode) override;
  bool ShowTabPreviews() const override;
  bool ShowOpenTabIndicators() const override;
  bool DimUnloadedTabIcons() const override;
  bool DoubleClickToCloseTabs() const override;
  bool KeepPinnedTabsLoaded() const override;
  bool BottomBarShows(PhiBottomButton button) const override;
  void SetBottomBarShows(PhiBottomButton button, bool shown) override;
  std::string BottomBarOrder() const override;
  void SetBottomBarOrder(const std::string& order) override;
  int InterfaceTextSize() const;
  void SetInterfaceTextSize(int size);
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
  // Appearance ▸ "Animation effects": follow the system, on, off.
  PhiAnimationMode AnimationEffects() const;
  bool NewTabOpensOmnibox() const override;
  int SidebarWidth() const override;
  void RequestSidebarWidth(int dip) override;
  int SidecarPaneWidth() const override;
  void RequestSidecarPaneWidth(int dip) override;
  bool ShellFrameForContent(const RECT& content, RECT* shell) const override;
  void RememberShellFrame(const RECT& previous,
                          const RECT& content,
                          const RECT& shell) override;
  // The Settings window's remembered client size (dip); false when it
  // was never resized, so the window opens at its default.
  bool SettingsWindowSize(int* width, int* height) const;
  void RequestSettingsWindowSize(int width, int height);
  const PhiPalette& Palette() const override;
  bool AlwaysShowBookmarkBar() const override;
  void SetAlwaysShowBookmarkBar(bool enabled) override;
  bool BookmarkBarOnNewTab() const override;
  void SetBookmarkBarOnNewTab(bool enabled) override;
  std::string ThemeId() const override;
  PhiAppearance Appearance() const override;
  void RequestAppearance(PhiAppearance appearance) override;
  int Saturation() const override;
  std::optional<std::wstring> RebindableChordLabel(UINT command) const override;

  // --- Theme ---------------------------------------------------------------
  // An unknown id normalises to the default theme (PhiThemeById).
  void SetThemeId(const std::string& id);
  void SetAppearance(PhiAppearance appearance);
  void SetSaturation(int value);  // Clamped to 0..100.
  // The app-wide palette, resolved from the theme id, the appearance and
  // the saturation — derived, never persisted. Its address is stable for
  // the life of the service (the popup chrome keeps a pointer to it).
  const PhiPalette& palette() const { return palette_; }
  // Re-resolves palette() in place after a live OS light/dark or contrast
  // switch; nothing is saved and no observer is told.
  void RefreshPalette() { ResolvePalette(); }

  // --- General -------------------------------------------------------------
  model::NewTabBehavior new_tab_behavior() const {
    return settings().new_tab_behavior;
  }
  void SetNewTabBehavior(model::NewTabBehavior behavior);
  bool AlwaysShowFullUrl() const override;
  void SetAlwaysShowFullUrl(bool enabled) override;
  // Synced from the Mac (Phi native sync's settings). The warning switch
  // gates the close-Incognito-Space confirmation; the rest are stored for
  // the Mac, no Windows surface reads them yet.
  bool SuppressCloseIncognitoSpaceWarning() const override;
  void SetSuppressCloseIncognitoSpaceWarning(bool suppress) override;
  // The browser fullscreen exit hint's "Don't show again" (local, not synced).
  bool SuppressBrowserFullscreenExitHint() const {
    return settings_.suppress_browser_fullscreen_exit_hint;
  }
  void SetSuppressBrowserFullscreenExitHint(bool suppress);
  const std::string& AutoPictureInPictureMode() const {
    return settings().auto_picture_in_picture_mode;
  }
  // "off" / "normal" / "parked"; anything else is refused.
  void SetAutoPictureInPictureMode(const std::string& mode);
  // The sidebar Mini Player: on/off, and "dynamic" / "alwaysExpanded" /
  // "alwaysCompact" (anything else is refused).
  bool MiniPlayerEnabled() const { return settings_.mini_player_enabled; }
  const std::string& MiniPlayerMode() const {
    return settings_.mini_player_mode;
  }
  void SetMiniPlayer(bool enabled, const std::string& mode);
  bool SelectionTintEnabled() const { return settings().selection_tint_enabled; }
  void SetSelectionTintEnabled(bool enabled);
  void SetShowTabPreviews(bool enabled);
  void SetShowOpenTabIndicators(bool enabled);
  void SetDimUnloadedTabIcons(bool enabled);
  void SetDoubleClickToCloseTabs(bool enabled);
  void SetKeepPinnedTabsLoaded(bool enabled);
  const PhiSitePreviewSettings& SitePreviewSettings() const {
    return settings_.site_preview;
  }
  void SetSitePreviewSettings(const PhiSitePreviewSettings& settings);
  void SetTabSwitcherIncludesAllSpaces(bool enabled);
  void SetDirectionalTabClosing(bool enabled);
  void SetGroupTabsOpenedFromLinks(bool enabled);
  void SetNewTabsAtTop(bool enabled);
  void SetSidebarTransparency(int percent);
  void SetTranslucentFrame(bool enabled);
  void SetPageMargin(bool enabled);
  void SetSpaceSwitcherAtBottom(bool bottom);
  void SetMicaMaterial(bool mica);
  void SetAnimationEffects(PhiAnimationMode mode);
  bool PeekViewEnabled() const { return settings_.peek_view_enabled; }
  void SetPeekViewEnabled(bool enabled);
  bool AutoPeekViewEnabled() const { return settings_.auto_peek_view_enabled; }
  void SetAutoPeekViewEnabled(bool enabled);
  bool AutoPeekSameSiteLinks() const {
    return settings_.auto_peek_same_site_links;
  }
  void SetAutoPeekSameSiteLinks(bool enabled);
  const std::string& PeekPanelSize() const {
    return settings_.peek_panel_size;
  }
  void SetPeekPanelSize(const std::string& size);
  bool OpenKioskOnCtrlAltClick() const {
    return settings_.open_kiosk_on_ctrl_alt_click;
  }
  void SetOpenKioskOnCtrlAltClick(bool enabled);
  bool OpenExternalLinksInKiosk() const {
    return settings_.open_external_links_in_kiosk;
  }
  void SetOpenExternalLinksInKiosk(bool enabled);
  // Navigations ▸ Kiosk ▸ auto archive (PHI-2287): minutes, 0 = Off.
  // Turning it on stamps the enable time `now_ms`; Off clears it.
  int KioskAutoArchiveInterval() const {
    return settings_.kiosk_auto_archive_interval;
  }
  int64_t KioskAutoArchiveEnabledAt() const {
    return settings_.kiosk_auto_archive_enabled_at;
  }
  void SetKioskAutoArchiveInterval(int minutes, int64_t now_ms);
  // Folio (docs/folio-port.md), the Mac's PhiPreferences.SaveForLater.
  // The global folder, never empty: Documents\PhiFolio when unset.
  std::string FolioGlobalFolder() const;
  // Empty or the default path stores "unset", as on Mac.
  void SetFolioGlobalFolder(const std::string& path);
  // The profile's own override, or empty when it follows the global folder.
  std::string FolioFolderOverride(const std::string& profile_id) const;
  // Empty clears the override.
  void SetFolioFolderOverride(const std::string& profile_id,
                              const std::string& path);
  // The folder a save from `profile_id` writes into.
  std::string FolioFolderForProfile(const std::string& profile_id) const;
  bool FolioAutoSaveOnSiteActions() const {
    return settings_.folio_auto_save_on_site_actions;
  }
  void SetFolioAutoSaveOnSiteActions(bool enabled);
  bool RestoreLastSession() const { return settings_.restore_last_session; }
  void SetRestoreLastSession(bool enabled);
  bool DeveloperMode() const { return settings_.developer_mode; }
  void SetDeveloperMode(bool enabled);
  // --- Browser access (the onboarding gate, docs/login-port.md §8) ------
  bool GuestModeEnabled() const { return settings_.guest_mode_enabled; }
  void SetGuestModeEnabled(bool enabled);
  // The account's onboarding phase (0 = unknown / brand new).
  int OnboardingPhase(const std::string& sub) const;
  void SetOnboardingPhase(const std::string& sub, int phase);
  // The account's membership-card style (the Mac's profileCardStyle in the
  // account's defaults): {"palette", "texture", "ornament"} raw values;
  // empty when the account never chose one. False when `sub` is empty.
  std::map<std::string, std::string> ProfileCardStyle(const std::string& sub) const;
  bool SetProfileCardStyle(const std::string& sub,
                           const std::map<std::string, std::string>& style);
  // Where the store lives (the Chromium user data directory); empty before
  // Load. Caches that belong to the profile rather than an account go here.
  const std::wstring& user_data_dir() const { return user_data_dir_; }
  bool SkipOnboarding() const { return settings_.skip_onboarding; }
  bool AllowAgentControl() const override;
  void SetAllowAgentControl(bool enabled);
  bool AgentAutoView() const override;
  void SetAgentAutoView(bool enabled);
  void RequestAgentAutoView(bool enabled) override;
  bool AllowAgentUserSpaces() const {
    return settings_.allow_agent_user_spaces;
  }
  void SetAllowAgentUserSpaces(bool enabled);
  // May an agent bind a new agent Space to `profile_id`? Stored as the
  // refusals, so a profile made later starts allowed (the Mac's set).
  bool AgentProfileAllowed(const std::string& profile_id) const;
  void SetAgentProfileAllowed(const std::string& profile_id, bool allowed);
  // Agent-only profiles (the Mac's PHI-2264): profiles that belong to
  // agents, hidden from every user-facing profile list and never synced.
  // The dedicated agent profile is created under kAgentProfileName (a name
  // a user would not pick, so matching it never hides a user's profile).
  static constexpr char kAgentProfileName[] = "Phi Agent (reserved)";
  // THE test for "does this profile belong to agents": the reserved name,
  // or a recorded agent-only id.
  bool IsAgentProfile(const std::string& profile_id,
                      const std::string& display_name) const;
  // The dedicated agent profile's id, empty until it is first created.
  const std::string& AgentProfileId() const {
    return settings_.agent_profile_id;
  }
  // Records `profile_id` as agent-only; `dedicated` also makes it THE agent
  // profile. Forget drops the mark once the profile is deleted.
  void MarkAgentOnlyProfile(const std::string& profile_id, bool dedicated);
  void ForgetAgentOnlyProfile(const std::string& profile_id);
  bool AnalyticsEnabled() const { return settings_.analytics_enabled; }
  void SetAnalyticsEnabled(bool enabled);

  // --- Language ------------------------------------------------------------
  // The stored preference (the catalog's normalised form); empty follows
  // the operating system.
  std::string LanguagePreference() const;
  // Applies `tag` to the client catalog and stores the normalised
  // preference. NOT idempotent: the preference is saved and kLanguage sent
  // either way (the picker shows the preference, which may change without
  // a single string changing — Japanese on a Japanese machine);
  // kLocaleStrings follows only when the ACTIVE catalog moved.
  void SetLanguage(const std::string& tag);

  // --- Shortcuts (the Mac Shortcuts pane's customising) --------------------
  // The pane's rows in display order (PhiShortcutRow: group, label, the
  // EFFECTIVE chord, the stable rebind name and whether it is overridden).
  // A row with an empty name is fixed and informational.
  std::vector<PhiShortcutRow> ShortcutRows() const;
  // Rebinds the named rebindable shortcut to the chord's raw parts; a chord
  // already held by another rebindable shortcut is STOLEN (that one goes
  // unbound), as the Mac pane does. Rebinding back to the default is a
  // restore, not an override; vk 0 UNBINDS the shortcut (the recorder's
  // Delete), stored so the row stays inert across restarts.
  void RebindShortcut(const std::string& name,
                      UINT vk,
                      bool ctrl,
                      bool shift,
                      bool alt);
  // Erases one shortcut's override (the pane's per-row Reset); a no-op for
  // a row at its default.
  void RestoreShortcut(const std::string& name);
  void RestoreAllShortcuts();
  bool AnyShortcutCustomized() const;
  // The chord a rebindable shortcut currently answers to: its override when
  // one exists, its default otherwise.
  PhiShortcutChord EffectiveChord(const std::string& name) const;
  // The command bound to this chord among the REBINDABLE shortcuts, or 0.
  // Checked by the keyboard hook before the fixed table, so a custom chord
  // wins.
  UINT MatchRebindableChord(UINT vk,
                            bool ctrl,
                            bool shift,
                            bool alt) const override;
  // True when this chord is some rebindable shortcut's DEFAULT but not what
  // that shortcut answers to now (rebound, or unbound). The hook swallows
  // such a chord: the Mac replaces Chromium's key equivalent, so a moved
  // default is dead there, and the hosted browser's own accelerator must
  // not revive it here.
  bool IsDisplacedDefaultChord(UINT vk, bool ctrl, bool shift, bool alt) const;

  // --- Mirrors of state owned elsewhere ------------------------------------
  // The reader's live style is PhiReaderBridge's; the model carries a copy
  // so the store writes it. Marks dirty; no observer hears it.
  void SetReaderStyle(const model::ReaderStyle& style);
  // The pin scope's truth is the tab store (its rows re-own themselves on a
  // change); this is the write-through mirror so the two files never
  // disagree — called after every tab-store change and load. Marks dirty
  // and sends kPinScope only when the mirror actually moved.
  void SetPinScopeMirror(PhiPinScope scope);

 private:
  bool CoreRouted() const;
  bool RouteSetting(data_core::host::SettingKey key,
                    std::variant<std::monostate,bool,std::string,int64_t> value);
  RAW_PTR_EXCLUSION data_core::UiSession* core_ = nullptr;
  model::PhiSettings core_values_;
  mutable model::PhiSettings core_projection_;
  uint64_t core_generation_ = 0;
  std::string core_account_;
  // Recomputes `palette_` from the theme id, appearance and saturation.
  void ResolvePalette();
  void MarkDirty();
  void Notify(PreferenceChange what);

  // Writes the bound account's CustomShortcuts.json.
  void SaveShortcuts() const;
  // The bound account's CustomShortcuts.json was there but unreadable.
  bool shortcuts_save_blocked_ = false;

  model::PhiSettings settings_;  // PhiPreferences.json (+ the bound account's)
  PhiStore<model::PhiSettings> store_;
  std::wstring user_data_dir_;
  // The open account's defaults (the coordinator's); null before the first
  // bind.
  RAW_PTR_EXCLUSION PhiAccountDefaults* account_ = nullptr;
  PhiPalette palette_;
  DirtyCallback dirty_;
  std::vector<Observer*> observers_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_PREFERENCES_H_
