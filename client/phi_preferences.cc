// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_preferences.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/rand_util.h"
#include "base/strings/utf_string_conversions.h"
#include "client/phi_file_io.h"
#include "client/phi_folio.h"
#include "client/phi_i18n.h"
#include "client/phi_text_size.h"
#include "client/phi_animator.h"
#include "client/phi_app_menu.h"

namespace phi_client {

namespace {

// The customisable shortcuts (the Mac Shortcuts pane's editable rows), in the
// pane's display order. `name` is the stable prefs key (what
// CustomShortcuts.json stores, so it never changes); `group` the pane's
// ASCII group id (phi_settings_types.h kPhiShortcutGroups); `label_key` the
// Mac's title key, resolved when the rows are built so translations join by
// key; the chord the default the ⋯ menu advertises. `alias` a hidden second
// default chord (the Mac's Chromium aliases): it answers while the row keeps
// its default and goes dead once the row is rebound or unbound. Everything
// NOT in this table (Quit, F5, the app menu's F10 / Alt+F / Alt+E, F6,
// Ctrl+1..9 Spaces) stays fixed — only ⌘Q does on Mac.
struct RebindableShortcut {
  const char* name;
  const char* group;
  const char* label_key;
  UINT command;
  PhiShortcutChord def;
  PhiShortcutChord alias = {};
};
constexpr RebindableShortcut kRebindableShortcuts[] = {
    {"openSettings", "App", "settings.shortcuts.command.openSettings",
     kCmdPreferences, {VK_OEM_COMMA, true, false, false}},
    {"newTab", "File", "settings.shortcuts.command.newTab", kCmdNewTab,
     {'T', true, false, false}},
    {"newWindow", "File", "settings.shortcuts.command.newWindow",
     kCmdNewWindow, {'N', true, false, false}},
    {"newIncognitoWindow", "File",
     "settings.shortcuts.command.newIncognitoWindow", kCmdNewIncognitoWindow,
     {'N', true, true, false}},
    // The Mac's ⌃⇧N has no free twin here (Ctrl+Shift+N is the incognito
    // window); Ctrl+Alt follows the reader's Ctrl+Alt+R.
    {"newIncognitoSpace", "File", "app.fileMenu.createNewIncognitoSpace",
     kCmdNewIncognitoSpace, {'N', true, false, true}},
    {"reopenClosedTab", "File", "settings.shortcuts.command.reopenClosedTab",
     kCmdReopenClosedTab, {'T', true, true, false}},
    {"openFile", "File", "settings.shortcuts.command.openFile", kCmdOpenFile,
     {'O', true, false, false}},
    // The Mac's ⇧⌘1 / ⇧⌘2 (7e731204): File ▸ Capture Full Page / Capture
    // Area… (docs/page-screenshots.md).
    {"captureFullPage", "File", "app.fileMenu.copyFullPageScreenshot",
     kCmdCaptureFullPage, {'1', true, true, false}},
    {"captureArea", "File", "app.fileMenu.capturePageArea", kCmdCaptureArea,
     {'2', true, true, false}},
    // The Mac's ⌘⌥S, as Reader's ⌘⌥R became Ctrl+Alt+R.
    {"saveToFolio", "File", "settings.shortcuts.command.saveToFolio",
     kCmdSaveToFolio, {'S', true, false, true}},
    {"openLocation", "File", "settings.shortcuts.command.focusAddressBar",
     kCmdOpenLocation, {'L', true, false, false}},
    // The Mac's Tab group: Show Tab Switcher (⌃⇥ / ⌃⇧⇥ there too), Split
    // with New Tab, Select Next / Previous Tab (⌘⇧] / ⌘⇧[, Ctrl here).
    {"tabSwitcher", "Tab", "settings.shortcuts.command.showTabSwitcher",
     kCmdTabSwitcherForward, {VK_TAB, true, false, false}},
    {"tabSwitcherReverse", "Tab",
     "settings.shortcuts.command.showTabSwitcherReverse",
     kCmdTabSwitcherBackward, {VK_TAB, true, true, false}},
    // The Mac's Ctrl+Shift+= is zoom-in on this platform (accelerator_table.cc).
    {"splitWithNewTab", "Tab", "settings.shortcuts.command.splitWithNewTab",
     kCmdSplitWithNewTab, {VK_OEM_5, true, true, false}},
    // Ctrl+PageDown / Ctrl+PageUp, Chromium's own next / previous tab here,
    // ride along as the Mac's hidden aliases of the same commands.
    {"selectNextTab", "Tab", "settings.shortcuts.command.selectNextTab",
     kCmdNextTab, {VK_OEM_6, true, true, false},
     {VK_NEXT, true, false, false}},
    {"selectPreviousTab", "Tab", "settings.shortcuts.command.selectPreviousTab",
     kCmdPreviousTab, {VK_OEM_4, true, true, false},
     {VK_PRIOR, true, false, false}},
    {"closeTab", "File", "settings.shortcuts.command.closeTab", kCmdCloseTab,
     {'W', true, false, false}},
    {"clearAllTabs", "File", "tabs.clearAll.title", kCmdClearAllTabs,
     {'K', true, true, false}},
    {"closeWindow", "File", "settings.shortcuts.command.closeWindow",
     kCmdCloseWindow, {'W', true, true, false}},
    {"print", "File", "settings.shortcuts.command.printPage", kCmdPrint,
     {'P', true, false, false}},
    {"copyUrl", "Edit", "settings.shortcuts.command.copyURL", kCmdCopyUrl,
     {'C', true, true, false}},
    {"find", "Edit", "settings.shortcuts.command.findOnPage", kCmdFind,
     {'F', true, false, false}},
    {"reload", "View", "settings.shortcuts.command.reloadPage", kCmdReload,
     {'R', true, false, false}},
    {"forceReload", "View", "settings.shortcuts.command.forceReload",
     kCmdForceReload, {'R', true, true, false}},
    // Ctrl+0 / Ctrl++ / Ctrl+-; the numeric keypad's zoom twins stay fixed
    // in the hook's table.
    {"actualSize", "View", "settings.shortcuts.command.resetZoom",
     kCmdActualSize, {'0', true, false, false}},
    {"zoomIn", "View", "settings.shortcuts.command.zoomIn", kCmdZoomIn,
     {VK_OEM_PLUS, true, false, false}},
    {"zoomOut", "View", "settings.shortcuts.command.zoomOut", kCmdZoomOut,
     {VK_OEM_MINUS, true, false, false}},
    {"viewSource", "View", "settings.shortcuts.command.viewPageSource",
     kCmdViewSource, {'U', true, false, false}},
    {"devTools", "View", "settings.shortcuts.command.openDeveloperTools",
     kCmdDevTools, {'I', true, true, false}},
    {"jsConsole", "View", "settings.shortcuts.command.openDeveloperConsole",
     kCmdJsConsole, {'J', true, true, false}},
    {"toggleSidebar", "View", "settings.shortcuts.command.toggleSidebarLayouts",
     kCmdToggleSidebar, {'S', true, false, false}},
    // Ctrl+Alt+R, the Mac's Cmd-Opt-R: Safari's reader chord (Cmd-Shift-R)
    // is Chromium's hard reload on both platforms.
    {"toggleReader", "View", "settings.shortcuts.command.toggleReaderView",
     kCmdToggleReader, {'R', true, false, true}},
    // SPIKE (2026-11-30): the Mac's Toggle Chatbar (Cmd-Shift-S) opens the
    // Sidecar chat pane beside the active tab.
    {"toggleChatbar", "View", "app.viewMenu.toggleChatbar", kCmdToggleChatbar,
     {'S', true, true, false}},
    {"toggleBookmarkBar", "View",
     "settings.shortcuts.command.toggleBookmarkBarLayouts", kCmdAlwaysShowBookmarkBar,
     {'B', true, true, false}},
    // The history chords Chrome reserves: Alt+Home / Left / Right.
    {"home", "History", "settings.shortcuts.command.goHome", kCmdHome,
     {VK_HOME, false, false, true}},
    {"back", "History", "settings.shortcuts.command.goBack", kCmdBack,
     {VK_LEFT, false, false, true}},
    {"forward", "History", "settings.shortcuts.command.goForward",
     kCmdForward, {VK_RIGHT, false, false, true}},
    {"showFullHistory", "History", "settings.shortcuts.command.showHistory",
     kCmdShowFullHistory, {'H', true, false, false}},
    // Chromium's IDC_SHOW_BOOKMARK_MANAGER chord on Windows; the ⋯ and
    // profile menus advertise it (PHI-2098).
    {"bookmarkManager", "Bookmarks",
     "settings.shortcuts.command.bookmarkManager", kCmdBookmarkManager,
     {'O', true, true, false}},
    {"bookmarkThisTab", "Bookmarks", "settings.shortcuts.command.bookmarkTab",
     kCmdBookmarkThisTab, {'D', true, false, false}},
    {"bookmarkAllTabs", "Bookmarks",
     "settings.shortcuts.command.bookmarkAllTabs", kCmdBookmarkAllTabs,
     {'D', true, true, false}},
    {"downloads", "Window", "settings.shortcuts.command.showDownloads",
     kCmdDownloads, {'J', true, false, false}},
    {"searchTabs", "Window", "settings.shortcuts.command.searchTabs",
     kCmdSearchTabs, {'A', true, true, false}},
    // The Library has no chord on Mac (its profile-menu row); the Windows
    // ledger gave it the ⋯ row plus a Ctrl chord. Ctrl+L is the address
    // field, so Ctrl+Shift+L.
    {"library", "View", "library.navigation.title", kCmdLibrary,
     {'L', true, true, false}},
    {"nextSpace", "Spaces", "settings.shortcuts.command.selectNextSpace",
     kCmdNextSpace, {VK_RIGHT, true, false, true}},
    {"previousSpace", "Spaces",
     "settings.shortcuts.command.selectPreviousSpace", kCmdPreviousSpace,
     {VK_LEFT, true, false, true}},
};

}  // namespace

PhiPreferences::PhiPreferences(DirtyCallback dirty)
    : palette_(PhiResolvePalette(PhiThemeById(settings_.theme_id),
                                 static_cast<PhiAppearance>(
                                     settings_.appearance),
                                 settings_.saturation)),
      dirty_(std::move(dirty)) {}

PhiPreferences::~PhiPreferences() = default;

void PhiPreferences::AddObserver(Observer* observer) {
  observers_.push_back(observer);
}

void PhiPreferences::RemoveObserver(Observer* observer) {
  std::erase(observers_, observer);
}

bool PhiPreferences::CoreRouted() const {
  return core_ && core_->store().route()!=data_core::BrowserStore::Route::kLegacy;
}
void PhiPreferences::BindCore(data_core::UiSession* session) {
  core_=session;
  if(CoreRouted())CoreViewChanged();else ResolvePalette();
}
const model::PhiSettings& PhiPreferences::settings() const {
  if(!CoreRouted())return settings_;
  core_projection_=settings_;
  core_projection_.layout_mode=core_values_.layout_mode;
  core_projection_.suppress_close_incognito_space_warning=core_values_.suppress_close_incognito_space_warning;
  core_projection_.auto_picture_in_picture_mode=core_values_.auto_picture_in_picture_mode;
  core_projection_.selection_tint_enabled=core_values_.selection_tint_enabled;
  core_projection_.always_show_bookmark_bar=core_values_.always_show_bookmark_bar;
  core_projection_.bookmark_bar_on_new_tab=core_values_.bookmark_bar_on_new_tab;
  core_projection_.theme_id=core_values_.theme_id;
  core_projection_.appearance=core_values_.appearance;
  core_projection_.new_tab_behavior=core_values_.new_tab_behavior;
  core_projection_.always_show_full_url=core_values_.always_show_full_url;
  core_projection_.new_tabs_at_top=core_values_.new_tabs_at_top;
  return core_projection_;
}
bool PhiPreferences::RouteSetting(data_core::host::SettingKey key,
    std::variant<std::monostate,bool,std::string,int64_t> value) {
  if(!CoreRouted())return false;
  data_core::host::EditSetting edit;edit.key=key;edit.value=std::move(value);
  std::string operation(16,'\0');base::RandBytes(operation.data(),operation.size());
  core_->EditSetting(std::move(operation),std::move(edit),[](auto){});
  // Even stale/refused work must not fall through to the old writer.
  return true;
}
void PhiPreferences::CoreViewChanged() {
  if(!CoreRouted())return;
  const auto before=core_values_;
  auto snapshot=core_->store().snapshot();
  if(!snapshot || snapshot->generation!=core_generation_ || snapshot->account!=core_account_){
    core_values_=model::PhiSettings{};
    core_generation_=snapshot ? snapshot->generation : 0;
    core_account_=snapshot ? snapshot->account : std::string();
  }
  using K=data_core::host::SettingKey;
  if(auto view=core_->Settings())for(const auto& row:view->settings){
    const auto* boolean=std::get_if<bool>(&row.value);
    const auto* text=std::get_if<std::string>(&row.value);
    const auto* integer=std::get_if<int64_t>(&row.value);
    switch(row.key){
      case K::kOpenNewTabPageOnCmdT:if(boolean)core_values_.new_tab_behavior=*boolean ? model::NewTabBehavior::kNewTabPage : model::NewTabBehavior::kOmnibox;break;
      case K::kAlwaysShowUrlPath:if(boolean)core_values_.always_show_full_url=*boolean;break;
      case K::kAlwaysShowBookmarkBar:if(boolean)core_values_.always_show_bookmark_bar=*boolean;break;
      case K::kShowBookmarkBarOnNewTabPage:if(boolean)core_values_.bookmark_bar_on_new_tab=*boolean;break;
      case K::kSuppressCloseIncognitoSpaceWarning:if(boolean)core_values_.suppress_close_incognito_space_warning=*boolean;break;
      case K::kSelectionTint:if(boolean)core_values_.selection_tint_enabled=*boolean;break;
      case K::kNewTabsAtTop:if(boolean)core_values_.new_tabs_at_top=*boolean;break;
      case K::kLayoutMode:if(text)PhiLayoutModeFromName(*text,&core_values_.layout_mode);break;
      case K::kAutoPictureInPictureMode:if(text && (*text=="off" || *text=="normal" || *text=="parked"))core_values_.auto_picture_in_picture_mode=*text;break;
      case K::kAppearance:if(integer && *integer>=0 && *integer<=2)core_values_.appearance=static_cast<model::Appearance>(*integer);break;
      case K::kTheme:if(text){auto id=*text=="default" ? std::string("pure") : *text;if(PhiThemeById(id).id==id)core_values_.theme_id=id;}break;
      default:break; // Unknown or unsupported values keep the last shown value.
    }
  }
  ResolvePalette();
  if(before.layout_mode!=core_values_.layout_mode)Notify(PreferenceChange::kLayoutMode);
  if(before.suppress_close_incognito_space_warning!=core_values_.suppress_close_incognito_space_warning || before.auto_picture_in_picture_mode!=core_values_.auto_picture_in_picture_mode || before.selection_tint_enabled!=core_values_.selection_tint_enabled)Notify(PreferenceChange::kSyncedMisc);
  if(before.always_show_bookmark_bar!=core_values_.always_show_bookmark_bar || before.bookmark_bar_on_new_tab!=core_values_.bookmark_bar_on_new_tab)Notify(PreferenceChange::kBookmarkBar);
  if(before.theme_id!=core_values_.theme_id || before.appearance!=core_values_.appearance)Notify(PreferenceChange::kTheme);
  if(before.new_tab_behavior!=core_values_.new_tab_behavior)Notify(PreferenceChange::kNewTab);
  if(before.always_show_full_url!=core_values_.always_show_full_url)Notify(PreferenceChange::kFullUrl);
  if(before.new_tabs_at_top!=core_values_.new_tabs_at_top)Notify(PreferenceChange::kNewTabsAtTop);
}

void PhiPreferences::Load(const std::wstring& user_data_dir) {
  user_data_dir_ = user_data_dir;
  store_.Init(user_data_dir);
  // The load leaves the model usable: decoded, imported from the
  // pre-phase-3 files on a first run over an old profile, or defaults over
  // a quarantined file (the truth-owner rules are in phi_app_model.h).
  store_.Load(&settings_);
  PhiSetAnimationMode(AnimationEffects());
  // The language first and before any chrome is built, so the first window
  // comes up in the chosen language rather than flashing English; an empty
  // preference follows the system.
  PhiSetLanguage(settings_.language);
  text_size::Set(settings_.interface_text_size);
  // The palette depends on the theme AND the saturation, so it is resolved
  // once both are known.
  ResolvePalette();
}

void PhiPreferences::Save() {
  store_.Save(settings_);
}

void PhiPreferences::BindAccount(PhiAccountDefaults* defaults) {
  account_ = defaults;
  const model::PhiSettings fresh;
  // The sidebar width: the account's, clamped, or the default.
  int width = fresh.sidebar_width;
  if (account_) {
    width = static_cast<int>(
        account_->GetDouble(kDefaultsSidebarWidth, fresh.sidebar_width));
  }
  width = std::max(kSidebarWidthMin, std::min(width, kSidebarWidthMax));
  // The shortcut overrides: <account>\CustomShortcuts.json — the Mac's file
  // and place. The chords are Windows virtual keys keyed by the rebind
  // name (a Mac key code means nothing here; shortcuts are not synced).
  std::map<std::string, model::ShortcutChord> overrides;
  shortcuts_save_blocked_ = false;
  if (account_ && !account_->dir().empty()) {
    std::string bytes;
    const PhiReadStatus read =
        PhiReadFile(account_->dir() + L"\\CustomShortcuts.json", &bytes);
    if (read == PhiReadStatus::kError) {
      // Locked: the defaults stand in, and the user's file is never
      // replaced this session.
      shortcuts_save_blocked_ = true;
      LOG(ERROR) << "[PhiClient] shortcuts could not be read; saves off";
    }
    if (read == PhiReadStatus::kOk) {
      std::optional<base::Value> list =
          base::JSONReader::Read(bytes, base::JSON_PARSE_RFC);
      if (list && list->is_list()) {
        for (const base::Value& entry : list->GetList()) {
          const base::DictValue* d = entry.GetIfDict();
          const std::string* name = d ? d->FindString("name") : nullptr;
          if (!name) {
            continue;
          }
          overrides[*name] = {
              static_cast<unsigned>(d->FindInt("vk").value_or(0)),
              d->FindBool("ctrl").value_or(false),
              d->FindBool("shift").value_or(false),
              d->FindBool("alt").value_or(false)};
        }
      }
    }
  }
  if (width != settings_.sidebar_width) {
    settings_.sidebar_width = width;
    Notify(PreferenceChange::kSidebarWidth);
  }
  if (overrides != settings_.shortcut_overrides) {
    settings_.shortcut_overrides = std::move(overrides);
    Notify(PreferenceChange::kShortcuts);
  }
}

void PhiPreferences::SaveShortcuts() const {
  if (!account_ || account_->dir().empty() || shortcuts_save_blocked_) {
    return;
  }
  base::ListValue list;
  for (const auto& [name, chord] : settings_.shortcut_overrides) {
    base::DictValue entry;
    entry.Set("name", name);
    entry.Set("vk", static_cast<int>(chord.vk));
    entry.Set("ctrl", chord.ctrl);
    entry.Set("shift", chord.shift);
    entry.Set("alt", chord.alt);
    list.Append(std::move(entry));
  }
  std::string json;
  base::JSONWriter::Write(list, &json);
  if (!PhiWriteFileAtomic(account_->dir() + L"\\CustomShortcuts.json",
                          json)) {
    LOG(ERROR) << "[PhiClient] shortcuts: write failed";
  }
}

// --- ChromePrefsHost --------------------------------------------------------

PhiLayoutMode PhiPreferences::LayoutMode() const {
  return settings().layout_mode;
}

bool PhiPreferences::SuppressCloseIncognitoSpaceWarning() const {
  return settings().suppress_close_incognito_space_warning;
}

void PhiPreferences::SetSuppressCloseIncognitoSpaceWarning(bool suppress) {
  if (RouteSetting(data_core::host::SettingKey::kSuppressCloseIncognitoSpaceWarning, suppress)) return;
  if (settings_.suppress_close_incognito_space_warning == suppress) {
    return;
  }
  settings_.suppress_close_incognito_space_warning = suppress;
  MarkDirty();
  Notify(PreferenceChange::kSyncedMisc);
}

void PhiPreferences::SetSuppressBrowserFullscreenExitHint(bool suppress) {
  if (settings_.suppress_browser_fullscreen_exit_hint == suppress) {
    return;
  }
  settings_.suppress_browser_fullscreen_exit_hint = suppress;
  MarkDirty();  // Local: nothing else to refresh, and not a synced change.
}

void PhiPreferences::SetAutoPictureInPictureMode(const std::string& mode) {
  if (RouteSetting(data_core::host::SettingKey::kAutoPictureInPictureMode, mode)) return;
  if ((mode != "off" && mode != "normal" && mode != "parked") ||
      settings_.auto_picture_in_picture_mode == mode) {
    return;
  }
  settings_.auto_picture_in_picture_mode = mode;
  MarkDirty();
  Notify(PreferenceChange::kSyncedMisc);
}

void PhiPreferences::SetMiniPlayer(bool enabled, const std::string& mode) {
  if (mode != "dynamic" && mode != "alwaysExpanded" && mode != "alwaysCompact") {
    return;
  }
  if (settings_.mini_player_enabled == enabled &&
      settings_.mini_player_mode == mode) {
    return;
  }
  settings_.mini_player_enabled = enabled;
  settings_.mini_player_mode = mode;
  MarkDirty();
  Notify(PreferenceChange::kMiniPlayer);
}

void PhiPreferences::SetSelectionTintEnabled(bool enabled) {
  if (RouteSetting(data_core::host::SettingKey::kSelectionTint, enabled)) return;
  if (settings_.selection_tint_enabled == enabled) {
    return;
  }
  settings_.selection_tint_enabled = enabled;
  MarkDirty();
  Notify(PreferenceChange::kSyncedMisc);
}

void PhiPreferences::RequestLayoutMode(PhiLayoutMode mode) {
  if (RouteSetting(data_core::host::SettingKey::kLayoutMode, std::string(PhiLayoutModeName(mode)))) return;
  if (settings_.layout_mode == mode) {
    return;
  }
  settings_.layout_mode = mode;
  MarkDirty();
  Notify(PreferenceChange::kLayoutMode);
}

bool PhiPreferences::ShowTabPreviews() const {
  return settings_.show_tab_previews;
}

bool PhiPreferences::ShowOpenTabIndicators() const {
  return settings_.show_open_tab_indicators;
}

bool PhiPreferences::DoubleClickToCloseTabs() const {
  return settings_.double_click_to_close_tabs;
}

bool PhiPreferences::KeepPinnedTabsLoaded() const {
  return settings_.keep_pinned_tabs_loaded;
}

bool PhiPreferences::BottomBarShows(PhiBottomButton button) const {
  switch (button) {
    case PhiBottomButton::kProfile:
      return settings_.bottom_bar_profile;
    case PhiBottomButton::kDownloads:
      return settings_.bottom_bar_downloads;
    case PhiBottomButton::kFeedback:
      return settings_.bottom_bar_feedback;
    case PhiBottomButton::kChat:
      return settings_.bottom_bar_chat;
    case PhiBottomButton::kTopBarChat:
      return settings_.top_bar_chat;
    case PhiBottomButton::kArchive:
      return settings_.bottom_bar_archive;
    case PhiBottomButton::kHeaderSidebar: return settings_.header_sidebar;
    case PhiBottomButton::kHeaderSearch: return settings_.header_search;
    case PhiBottomButton::kHeaderBack: return settings_.header_back;
    case PhiBottomButton::kHeaderForward: return settings_.header_forward;
    case PhiBottomButton::kHeaderReload: return settings_.header_reload;
  }
  return true;
}

std::string PhiPreferences::BottomBarOrder() const {
  return settings_.bottom_bar_order;
}

bool PhiPreferences::TabSwitcherIncludesAllSpaces() const {
  return settings_.tab_switcher_all_spaces;
}

bool PhiPreferences::GroupTabsOpenedFromLinks() const {
  return settings_.group_tabs_opened_from_links;
}

bool PhiPreferences::NewTabsAtTop() const {
  return settings().new_tabs_at_top;
}

bool PhiPreferences::DirectionalTabClosing() const {
  return settings_.directional_tab_closing;
}

bool PhiPreferences::DimUnloadedTabIcons() const {
  return settings_.dim_unloaded_tab_icons;
}

int PhiPreferences::SidebarTransparency() const {
  return settings_.sidebar_transparency;
}

bool PhiPreferences::TranslucentFrame() const {
  return settings_.translucent_frame;
}

bool PhiPreferences::PageMargin() const {
  return settings_.page_margin;
}

bool PhiPreferences::SpaceSwitcherAtBottom() const {
  return settings_.space_switcher_bottom;
}

bool PhiPreferences::MicaMaterial() const {
  return settings_.window_material == "mica";
}

bool PhiPreferences::NewTabOpensOmnibox() const {
  return settings().new_tab_behavior == model::NewTabBehavior::kOmnibox;
}

int PhiPreferences::SidebarWidth() const {
  return settings_.sidebar_width;
}

void PhiPreferences::RequestSidebarWidth(int dip) {
  const int clamped =
      std::max(kSidebarWidthMin, std::min(dip, kSidebarWidthMax));
  if (clamped == settings_.sidebar_width) {
    return;
  }
  settings_.sidebar_width = clamped;
  if (account_) {
    account_->SetDouble(kDefaultsSidebarWidth, clamped);
  }
  Notify(PreferenceChange::kSidebarWidth);
}

int PhiPreferences::SidecarPaneWidth() const {
  if (settings_.sidecar_pane_width <= 0) {
    return kSidecarPaneWidthDefault;
  }
  return std::max(kSidecarPaneWidthMin,
                  std::min(settings_.sidecar_pane_width,
                           kSidecarPaneWidthMax));
}

void PhiPreferences::RequestSidecarPaneWidth(int dip) {
  const int clamped =
      std::max(kSidecarPaneWidthMin, std::min(dip, kSidecarPaneWidthMax));
  if (clamped == settings_.sidecar_pane_width) {
    return;
  }
  settings_.sidecar_pane_width = clamped;
  // Each window reads it at its next layout (PhiShellWindow::ComputeLayout);
  // the one being dragged already shows it: no Notify.
  MarkDirty();
}

namespace {

bool SameEdges(const int (&edges)[4], const RECT& rect) {
  return edges[0] == rect.left && edges[1] == rect.top &&
         edges[2] == rect.right && edges[3] == rect.bottom;
}

}  // namespace

bool PhiPreferences::ShellFrameForContent(const RECT& content,
                                          RECT* shell) const {
  for (const model::PhiShellFrame& frame : settings_.shell_frames) {
    if (SameEdges(frame.content, content)) {
      *shell = {frame.shell[0], frame.shell[1], frame.shell[2],
                frame.shell[3]};
      return true;
    }
  }
  return false;
}

void PhiPreferences::RememberShellFrame(const RECT& previous,
                                        const RECT& content,
                                        const RECT& shell) {
  if (content.right <= content.left || content.bottom <= content.top ||
      shell.right <= shell.left || shell.bottom <= shell.top) {
    return;
  }
  std::vector<model::PhiShellFrame>& frames = settings_.shell_frames;
  if (!frames.empty() && SameEdges(frames.front().content, content) &&
      SameEdges(frames.front().shell, shell)) {
    return;  // Unchanged: most layouts and every repeat land here.
  }
  // One record per window: this window's last one goes, and so does any
  // other window's with the same card rect (the newer one wins).
  std::erase_if(frames, [&](const model::PhiShellFrame& frame) {
    return SameEdges(frame.content, previous) ||
           SameEdges(frame.content, content);
  });
  frames.insert(frames.begin(),
                model::PhiShellFrame{
                    {content.left, content.top, content.right, content.bottom},
                    {shell.left, shell.top, shell.right, shell.bottom}});
  if (frames.size() > model::PhiSettings::kMaxShellFrames) {
    frames.resize(model::PhiSettings::kMaxShellFrames);
  }
  MarkDirty();  // Read only at the next window's creation: no Notify.
}

bool PhiPreferences::SettingsWindowSize(int* width, int* height) const {
  if (settings_.settings_window_width <= 0 ||
      settings_.settings_window_height <= 0) {
    return false;
  }
  *width = settings_.settings_window_width;
  *height = settings_.settings_window_height;
  return true;
}

void PhiPreferences::RequestSettingsWindowSize(int width, int height) {
  if (width <= 0 || height <= 0 ||
      (width == settings_.settings_window_width &&
       height == settings_.settings_window_height)) {
    return;
  }
  settings_.settings_window_width = width;
  settings_.settings_window_height = height;
  MarkDirty();  // Nobody else reads it live: no Notify.
}

const PhiPalette& PhiPreferences::Palette() const {
  return palette_;
}

bool PhiPreferences::AlwaysShowBookmarkBar() const {
  return settings().always_show_bookmark_bar;
}

void PhiPreferences::SetAlwaysShowBookmarkBar(bool enabled) {
  if (RouteSetting(data_core::host::SettingKey::kAlwaysShowBookmarkBar, enabled)) return;
  if (enabled == settings_.always_show_bookmark_bar) {
    return;
  }
  settings_.always_show_bookmark_bar = enabled;
  MarkDirty();
  Notify(PreferenceChange::kBookmarkBar);
}

bool PhiPreferences::BookmarkBarOnNewTab() const {
  return settings().bookmark_bar_on_new_tab;
}

void PhiPreferences::SetBookmarkBarOnNewTab(bool enabled) {
  if (RouteSetting(data_core::host::SettingKey::kShowBookmarkBarOnNewTabPage, enabled)) return;
  if (enabled == settings_.bookmark_bar_on_new_tab) {
    return;
  }
  settings_.bookmark_bar_on_new_tab = enabled;
  MarkDirty();
  Notify(PreferenceChange::kBookmarkBar);
}

std::string PhiPreferences::ThemeId() const {
  return settings().theme_id;
}

PhiAppearance PhiPreferences::Appearance() const {
  // Same enumerators in the same order (phi_app_model.h): the model's twin
  // exists only to keep that header off windows.h.
  return static_cast<PhiAppearance>(settings().appearance);
}

int PhiPreferences::Saturation() const {
  return settings_.saturation;
}

// --- Theme ------------------------------------------------------------------

void PhiPreferences::SetThemeId(const std::string& id) {
  if (RouteSetting(data_core::host::SettingKey::kTheme, id=="pure" ? std::string("default") : id)) return;
  const std::string normalised = PhiThemeById(id).id;
  if (normalised == settings_.theme_id) {
    return;
  }
  settings_.theme_id = normalised;
  ResolvePalette();
  MarkDirty();
  Notify(PreferenceChange::kTheme);
}

void PhiPreferences::RequestAppearance(PhiAppearance appearance) {
  SetAppearance(appearance);
}

void PhiPreferences::SetAppearance(PhiAppearance appearance) {
  if (RouteSetting(data_core::host::SettingKey::kAppearance, int64_t(appearance))) return;
  if (appearance == Appearance()) {
    return;
  }
  settings_.appearance = static_cast<model::Appearance>(appearance);
  ResolvePalette();
  MarkDirty();
  Notify(PreferenceChange::kTheme);
}

void PhiPreferences::SetSaturation(int value) {
  value = value < 0 ? 0 : (value > 100 ? 100 : value);
  if (value == settings_.saturation) {
    return;
  }
  settings_.saturation = value;
  ResolvePalette();
  MarkDirty();
  Notify(PreferenceChange::kSaturation);
}

void PhiPreferences::ResolvePalette() {
  palette_ = PhiResolvePalette(PhiThemeById(settings().theme_id), Appearance(),
                               settings_.saturation);
}

// --- General ----------------------------------------------------------------

void PhiPreferences::SetNewTabBehavior(model::NewTabBehavior behavior) {
  if (RouteSetting(data_core::host::SettingKey::kOpenNewTabPageOnCmdT, behavior==model::NewTabBehavior::kNewTabPage)) return;
  if (behavior == settings_.new_tab_behavior) {
    return;
  }
  settings_.new_tab_behavior = behavior;
  MarkDirty();
  Notify(PreferenceChange::kNewTab);
}

bool PhiPreferences::AlwaysShowFullUrl() const {
  return settings().always_show_full_url;
}

void PhiPreferences::SetAlwaysShowFullUrl(bool enabled) {
  if (RouteSetting(data_core::host::SettingKey::kAlwaysShowUrlPath, enabled)) return;
  if (enabled == settings_.always_show_full_url) {
    return;
  }
  settings_.always_show_full_url = enabled;
  MarkDirty();
  Notify(PreferenceChange::kFullUrl);
}

void PhiPreferences::SetShowTabPreviews(bool enabled) {
  if (enabled == settings_.show_tab_previews) {
    return;
  }
  settings_.show_tab_previews = enabled;
  MarkDirty();
  Notify(PreferenceChange::kPreviews);
}

void PhiPreferences::SetShowOpenTabIndicators(bool enabled) {
  if (enabled == settings_.show_open_tab_indicators) {
    return;
  }
  settings_.show_open_tab_indicators = enabled;
  MarkDirty();
  Notify(PreferenceChange::kOpenIndicators);
}

void PhiPreferences::SetTabSwitcherIncludesAllSpaces(bool enabled) {
  if (enabled == settings_.tab_switcher_all_spaces) {
    return;
  }
  settings_.tab_switcher_all_spaces = enabled;
  MarkDirty();
  Notify(PreferenceChange::kTabClosing);
}

void PhiPreferences::SetKeepPinnedTabsLoaded(bool enabled) {
  if (enabled == settings_.keep_pinned_tabs_loaded) {
    return;
  }
  settings_.keep_pinned_tabs_loaded = enabled;
  MarkDirty();
  Notify(PreferenceChange::kKeepPinnedLoaded);
}

void PhiPreferences::SetSitePreviewSettings(
    const PhiSitePreviewSettings& settings) {
  if (settings == settings_.site_preview) {
    return;
  }
  settings_.site_preview = settings;
  MarkDirty();
  Notify(PreferenceChange::kSitePreviews);
}

void PhiPreferences::SetBottomBarShows(PhiBottomButton button, bool shown) {
  bool* value = button == PhiBottomButton::kProfile
                    ? &settings_.bottom_bar_profile
                : button == PhiBottomButton::kDownloads
                    ? &settings_.bottom_bar_downloads
                : button == PhiBottomButton::kChat
                    ? &settings_.bottom_bar_chat
                : button == PhiBottomButton::kTopBarChat
                    ? &settings_.top_bar_chat
                : button == PhiBottomButton::kArchive
                    ? &settings_.bottom_bar_archive
                : button == PhiBottomButton::kHeaderSidebar
                    ? &settings_.header_sidebar
                : button == PhiBottomButton::kHeaderSearch
                    ? &settings_.header_search
                : button == PhiBottomButton::kHeaderBack
                    ? &settings_.header_back
                : button == PhiBottomButton::kHeaderForward
                    ? &settings_.header_forward
                : button == PhiBottomButton::kHeaderReload
                    ? &settings_.header_reload
                    : &settings_.bottom_bar_feedback;
  if (*value == shown) {
    return;
  }
  *value = shown;
  MarkDirty();
  Notify(PreferenceChange::kBottomBar);
}

int PhiPreferences::InterfaceTextSize() const {
  return settings_.interface_text_size;
}

void PhiPreferences::SetInterfaceTextSize(int size) {
  size = std::clamp(size, text_size::kMin, text_size::kMax);
  if (size == settings_.interface_text_size) {
    return;
  }
  settings_.interface_text_size = size;
  text_size::Set(size);
  MarkDirty();
  Notify(PreferenceChange::kTextSize);
}

void PhiPreferences::SetBottomBarOrder(const std::string& order) {
  if (order == settings_.bottom_bar_order) {
    return;
  }
  settings_.bottom_bar_order = order;
  MarkDirty();
  Notify(PreferenceChange::kBottomBar);
}

void PhiPreferences::SetDoubleClickToCloseTabs(bool enabled) {
  if (enabled == settings_.double_click_to_close_tabs) {
    return;
  }
  settings_.double_click_to_close_tabs = enabled;
  MarkDirty();
  Notify(PreferenceChange::kTabClosing);
}

void PhiPreferences::SetGroupTabsOpenedFromLinks(bool enabled) {
  if (enabled == settings_.group_tabs_opened_from_links) {
    return;
  }
  settings_.group_tabs_opened_from_links = enabled;
  MarkDirty();
  Notify(PreferenceChange::kLinkGroups);
}

void PhiPreferences::SetNewTabsAtTop(bool enabled) {
  if (RouteSetting(data_core::host::SettingKey::kNewTabsAtTop, enabled)) return;
  if (enabled == settings_.new_tabs_at_top) {
    return;
  }
  settings_.new_tabs_at_top = enabled;
  MarkDirty();
  Notify(PreferenceChange::kNewTabsAtTop);
}

void PhiPreferences::SetDirectionalTabClosing(bool enabled) {
  if (enabled == settings_.directional_tab_closing) {
    return;
  }
  settings_.directional_tab_closing = enabled;
  MarkDirty();
  Notify(PreferenceChange::kTabClosing);
}

bool PhiPreferences::BookmarkRootCollapsed(const std::string& space_id) const {
  return settings_.collapsed_bookmark_root_spaces.count(space_id) > 0;
}

void PhiPreferences::SetBookmarkRootCollapsed(const std::string& space_id,
                                              bool collapsed) {
  std::set<std::string>& ids = settings_.collapsed_bookmark_root_spaces;
  const bool changed =
      collapsed ? ids.insert(space_id).second : ids.erase(space_id) > 0;
  if (!changed) {
    return;
  }
  MarkDirty();
  Notify(PreferenceChange::kBookmarkRoot);
}

void PhiPreferences::SetDimUnloadedTabIcons(bool enabled) {
  if (enabled == settings_.dim_unloaded_tab_icons) {
    return;
  }
  settings_.dim_unloaded_tab_icons = enabled;
  MarkDirty();
  Notify(PreferenceChange::kDimUnloaded);
}

void PhiPreferences::SetSidebarTransparency(int percent) {
  percent = std::clamp(percent, 0, 100);
  if (percent == settings_.sidebar_transparency) {
    return;
  }
  settings_.sidebar_transparency = percent;
  MarkDirty();
  Notify(PreferenceChange::kSidebarTransparency);
}

void PhiPreferences::SetTranslucentFrame(bool enabled) {
  if (enabled == settings_.translucent_frame) {
    return;
  }
  settings_.translucent_frame = enabled;
  MarkDirty();
  // The same re-apply as the slider: every window resets its backdrop.
  Notify(PreferenceChange::kSidebarTransparency);
}

void PhiPreferences::SetPageMargin(bool enabled) {
  if (enabled == settings_.page_margin) {
    return;
  }
  settings_.page_margin = enabled;
  MarkDirty();
  // The backdrop's re-apply also lays every window out again.
  Notify(PreferenceChange::kSidebarTransparency);
}

void PhiPreferences::SetSpaceSwitcherAtBottom(bool bottom) {
  if (bottom == settings_.space_switcher_bottom) {
    return;
  }
  settings_.space_switcher_bottom = bottom;
  MarkDirty();
  Notify(PreferenceChange::kSpaceSwitcher);
}

PhiAnimationMode PhiPreferences::AnimationEffects() const {
  return settings_.animation_effects == "on"    ? PhiAnimationMode::kOn
         : settings_.animation_effects == "off" ? PhiAnimationMode::kOff
                                                : PhiAnimationMode::kSystem;
}

void PhiPreferences::SetAnimationEffects(PhiAnimationMode mode) {
  const std::string value = mode == PhiAnimationMode::kOn    ? "on"
                            : mode == PhiAnimationMode::kOff ? "off"
                                                             : "system";
  if (value == settings_.animation_effects) {
    return;
  }
  settings_.animation_effects = value;
  PhiSetAnimationMode(mode);
  MarkDirty();
  Notify(PreferenceChange::kAnimation);
}

void PhiPreferences::SetMicaMaterial(bool mica) {
  const std::string material = mica ? "mica" : "acrylic";
  if (material == settings_.window_material) {
    return;
  }
  settings_.window_material = material;
  MarkDirty();
  Notify(PreferenceChange::kSidebarTransparency);
}

void PhiPreferences::SetPeekViewEnabled(bool enabled) {
  if (enabled == settings_.peek_view_enabled) {
    return;
  }
  settings_.peek_view_enabled = enabled;
  MarkDirty();
  Notify(PreferenceChange::kPeek);
}

void PhiPreferences::SetAutoPeekViewEnabled(bool enabled) {
  if (enabled == settings_.auto_peek_view_enabled) {
    return;
  }
  settings_.auto_peek_view_enabled = enabled;
  MarkDirty();
  Notify(PreferenceChange::kPeek);
}

void PhiPreferences::SetAutoPeekSameSiteLinks(bool enabled) {
  if (enabled == settings_.auto_peek_same_site_links) {
    return;
  }
  settings_.auto_peek_same_site_links = enabled;
  MarkDirty();
  Notify(PreferenceChange::kPeek);
}

void PhiPreferences::SetPeekPanelSize(const std::string& size) {
  if ((size != "large" && size != "medium" && size != "small") ||
      size == settings_.peek_panel_size) {
    return;
  }
  settings_.peek_panel_size = size;
  MarkDirty();
  Notify(PreferenceChange::kPeekPanelSize);
}

void PhiPreferences::SetOpenKioskOnCtrlAltClick(bool enabled) {
  if (enabled == settings_.open_kiosk_on_ctrl_alt_click) {
    return;
  }
  settings_.open_kiosk_on_ctrl_alt_click = enabled;
  MarkDirty();
  Notify(PreferenceChange::kKiosk);
}

void PhiPreferences::SetOpenExternalLinksInKiosk(bool enabled) {
  if (enabled == settings_.open_external_links_in_kiosk) {
    return;
  }
  settings_.open_external_links_in_kiosk = enabled;
  MarkDirty();
  Notify(PreferenceChange::kKiosk);
}

void PhiPreferences::SetKioskAutoArchiveInterval(int minutes,
                                                 int64_t now_ms) {
  if (minutes == settings_.kiosk_auto_archive_interval) {
    return;
  }
  if (minutes == 0) {
    settings_.kiosk_auto_archive_enabled_at = 0;
  } else if (settings_.kiosk_auto_archive_interval == 0) {
    settings_.kiosk_auto_archive_enabled_at = now_ms;
  }
  settings_.kiosk_auto_archive_interval = minutes;
  MarkDirty();
  Notify(PreferenceChange::kKiosk);
}

std::string PhiPreferences::FolioGlobalFolder() const {
  return settings_.folio_folder.empty() ? PhiFolioDefaultFolder()
                                        : settings_.folio_folder;
}

void PhiPreferences::SetFolioGlobalFolder(const std::string& path) {
  const std::string stored =
      path == PhiFolioDefaultFolder() ? std::string() : path;
  if (stored == settings_.folio_folder) {
    return;
  }
  settings_.folio_folder = stored;
  MarkDirty();
  Notify(PreferenceChange::kFolio);
}

std::string PhiPreferences::FolioFolderOverride(
    const std::string& profile_id) const {
  const auto it = settings_.folio_profile_folders.find(profile_id);
  return it == settings_.folio_profile_folders.end() ? std::string()
                                                     : it->second;
}

void PhiPreferences::SetFolioFolderOverride(const std::string& profile_id,
                                            const std::string& path) {
  if (profile_id.empty() || FolioFolderOverride(profile_id) == path) {
    return;
  }
  if (path.empty()) {
    settings_.folio_profile_folders.erase(profile_id);
  } else {
    settings_.folio_profile_folders[profile_id] = path;
  }
  MarkDirty();
  Notify(PreferenceChange::kFolio);
}

std::string PhiPreferences::FolioFolderForProfile(
    const std::string& profile_id) const {
  const std::string override_path = FolioFolderOverride(profile_id);
  return override_path.empty() ? FolioGlobalFolder() : override_path;
}

void PhiPreferences::SetFolioAutoSaveOnSiteActions(bool enabled) {
  if (enabled == settings_.folio_auto_save_on_site_actions) {
    return;
  }
  settings_.folio_auto_save_on_site_actions = enabled;
  MarkDirty();
  Notify(PreferenceChange::kFolio);
}

void PhiPreferences::SetRestoreLastSession(bool enabled) {
  if (enabled == settings_.restore_last_session) {
    return;
  }
  settings_.restore_last_session = enabled;
  MarkDirty();
  Notify(PreferenceChange::kRestore);
}

void PhiPreferences::SetDeveloperMode(bool enabled) {
  if (settings_.developer_mode == enabled) {
    return;
  }
  settings_.developer_mode = enabled;
  MarkDirty();
  Notify(PreferenceChange::kDeveloper);
}

void PhiPreferences::SetGuestModeEnabled(bool enabled) {
  if (settings_.guest_mode_enabled == enabled) {
    return;
  }
  settings_.guest_mode_enabled = enabled;
  MarkDirty();
  Notify(PreferenceChange::kAccess);
}

// The Mac's per-account loginPhase, in THAT account's defaults — through
// the bound instance when it is the open account (a second writer would be
// overwritten by the bound one's next save), else read or written directly.
int PhiPreferences::OnboardingPhase(const std::string& sub) const {
  if (sub.empty() || user_data_dir_.empty()) {
    return 0;
  }
  const std::wstring dir = PhiAccountDirPath(user_data_dir_, sub);
  if (account_ && account_->dir() == dir) {
    return account_->GetInt(kDefaultsLoginPhase, 0);
  }
  PhiAccountDefaults defaults;
  defaults.Load(dir);
  return defaults.GetInt(kDefaultsLoginPhase, 0);
}

void PhiPreferences::SetOnboardingPhase(const std::string& sub, int phase) {
  if (sub.empty() || OnboardingPhase(sub) == phase) {
    return;
  }
  const std::wstring dir = PhiAccountDirPath(user_data_dir_, sub);
  if (account_ && account_->dir() == dir) {
    account_->SetInt(kDefaultsLoginPhase, phase);
  } else {
    PhiAccountDefaults defaults;
    defaults.Load(PhiEnsureAccountDir(user_data_dir_, sub));
    defaults.SetInt(kDefaultsLoginPhase, phase);
  }
  // The Mac's app-level phiLoginPhase follows the account's.
  settings_.login_phase = phase;
  MarkDirty();
  Notify(PreferenceChange::kAccess);
}

// The Mac's profileCardStyle, in the account's defaults like loginPhase.
std::map<std::string, std::string> PhiPreferences::ProfileCardStyle(
    const std::string& sub) const {
  if (sub.empty() || user_data_dir_.empty()) {
    return {};
  }
  const std::wstring dir = PhiAccountDirPath(user_data_dir_, sub);
  if (account_ && account_->dir() == dir) {
    return account_->GetStringMap(kDefaultsProfileCardStyle);
  }
  PhiAccountDefaults defaults;
  defaults.Load(dir);
  return defaults.GetStringMap(kDefaultsProfileCardStyle);
}

bool PhiPreferences::SetProfileCardStyle(
    const std::string& sub, const std::map<std::string, std::string>& style) {
  if (sub.empty() || user_data_dir_.empty()) {
    return false;
  }
  const std::wstring dir = PhiAccountDirPath(user_data_dir_, sub);
  if (account_ && account_->dir() == dir) {
    account_->SetStringMap(kDefaultsProfileCardStyle, style);
  } else {
    PhiAccountDefaults defaults;
    defaults.Load(PhiEnsureAccountDir(user_data_dir_, sub));
    defaults.SetStringMap(kDefaultsProfileCardStyle, style);
  }
  return true;
}

void PhiPreferences::SetAllowAgentControl(bool enabled) {
  // The Settings window, or the connection prompt's Allow — never a verb
  // (see agentSpace.settings.set), so an agent cannot admit itself.
  if (settings_.allow_agent_control == enabled) {
    return;
  }
  settings_.allow_agent_control = enabled;
  LOG(INFO) << "[PhiAgent] agent control "
            << (enabled ? "enabled" : "disabled");
  MarkDirty();
  Notify(PreferenceChange::kAgentControl);
}

bool PhiPreferences::AllowAgentControl() const {
  return settings_.allow_agent_control;
}

bool PhiPreferences::AgentAutoView() const {
  return settings_.agent_auto_view;
}

void PhiPreferences::RequestAgentAutoView(bool enabled) {
  SetAgentAutoView(enabled);
}

void PhiPreferences::SetAgentAutoView(bool enabled) {
  if (settings_.agent_auto_view == enabled) {
    return;
  }
  settings_.agent_auto_view = enabled;
  MarkDirty();
  Notify(PreferenceChange::kAgentAutoView);
}

void PhiPreferences::SetAllowAgentUserSpaces(bool enabled) {
  // Only the Settings window reaches here — never a verb (see
  // agentSpace.settings.set), so a connected agent cannot widen its own
  // reach.
  if (settings_.allow_agent_user_spaces == enabled) {
    return;
  }
  settings_.allow_agent_user_spaces = enabled;
  LOG(INFO) << "[PhiAgent] agent access to user Spaces "
            << (enabled ? "enabled" : "disabled");
  MarkDirty();
  Notify(PreferenceChange::kAgentUserSpaces);
}

bool PhiPreferences::AgentProfileAllowed(
    const std::string& profile_id) const {
  const auto& blocked = settings_.disallowed_agent_profile_ids;
  return std::find(blocked.begin(), blocked.end(), profile_id) ==
         blocked.end();
}

void PhiPreferences::SetAgentProfileAllowed(const std::string& profile_id,
                                            bool allowed) {
  // Settings-window only, like the two gates above: an agent that could
  // clear its own refusal would make the switch decorative.
  if (profile_id.empty() || AgentProfileAllowed(profile_id) == allowed) {
    return;
  }
  std::vector<std::string>& blocked = settings_.disallowed_agent_profile_ids;
  if (allowed) {
    std::erase(blocked, profile_id);
  } else {
    blocked.push_back(profile_id);
  }
  LOG(INFO) << "[PhiAgent] agent Spaces in profile " << profile_id << " "
            << (allowed ? "allowed" : "refused");
  MarkDirty();
  Notify(PreferenceChange::kAgentUserSpaces);
}

bool PhiPreferences::IsAgentProfile(const std::string& profile_id,
                                    const std::string& display_name) const {
  if (display_name == kAgentProfileName) {
    return true;
  }
  if (profile_id.empty()) {
    return false;
  }
  const auto& ids = settings_.agent_only_profile_ids;
  return profile_id == settings_.agent_profile_id ||
         std::find(ids.begin(), ids.end(), profile_id) != ids.end();
}

void PhiPreferences::MarkAgentOnlyProfile(const std::string& profile_id,
                                          bool dedicated) {
  if (profile_id.empty()) {
    return;
  }
  std::vector<std::string>& ids = settings_.agent_only_profile_ids;
  bool changed = false;
  if (std::find(ids.begin(), ids.end(), profile_id) == ids.end()) {
    ids.push_back(profile_id);
    changed = true;
  }
  if (dedicated && settings_.agent_profile_id != profile_id) {
    settings_.agent_profile_id = profile_id;
    changed = true;
  }
  if (changed) {
    LOG(INFO) << "[PhiAgent] profile " << profile_id << " is agent-only"
              << (dedicated ? " (the dedicated agent profile)" : "");
    MarkDirty();
  }
}

void PhiPreferences::ForgetAgentOnlyProfile(const std::string& profile_id) {
  bool changed = std::erase(settings_.agent_only_profile_ids, profile_id) > 0;
  if (!profile_id.empty() && settings_.agent_profile_id == profile_id) {
    settings_.agent_profile_id.clear();
    changed = true;
  }
  if (changed) {
    MarkDirty();
  }
}

void PhiPreferences::SetAnalyticsEnabled(bool enabled) {
  if (enabled == settings_.analytics_enabled) {
    return;
  }
  settings_.analytics_enabled = enabled;
  MarkDirty();
  Notify(PreferenceChange::kAnalytics);
}

// --- Language ---------------------------------------------------------------

std::string PhiPreferences::LanguagePreference() const {
  return PhiLanguagePreference();
}

void PhiPreferences::SetLanguage(const std::string& tag) {
  const bool active_changed = PhiSetLanguage(tag);
  // The catalog's normalised preference is what the file carries.
  settings_.language = PhiLanguagePreference();
  MarkDirty();
  Notify(PreferenceChange::kLanguage);
  // Every piece of chrome caches the strings it was built with, so the whole
  // UI is rebuilt — only when the ACTIVE locale moved: picking Japanese on a
  // Japanese machine changes the preference without changing a single
  // string.
  if (active_changed) {
    Notify(PreferenceChange::kLocaleStrings);
  }
}

// --- Shortcuts --------------------------------------------------------------

std::vector<PhiShortcutRow> PhiPreferences::ShortcutRows() const {
  // The group order and the fixed, informational rows are the PANE's shape
  // and live in phi_settings_types.h; this service supplies only what it
  // owns — each group's rebindable rows, with their EFFECTIVE chords — plus
  // the catalog lookup that header cannot make itself.
  const auto label = [](const char* key) {
    return base::WideToUTF8(PhiStr(key));
  };
  return PhiBuildShortcutRows(
      [&](std::string_view group, std::vector<PhiShortcutRow>* out) {
        for (const RebindableShortcut& def : kRebindableShortcuts) {
          if (group != def.group) {
            continue;
          }
          out->push_back(
              {std::string(group), label(def.label_key),
               base::WideToUTF8(PhiFormatChord(EffectiveChord(def.name))),
               def.name,
               settings_.shortcut_overrides.count(def.name) != 0});
        }
      },
      label);
}

void PhiPreferences::RebindShortcut(const std::string& name,
                                    UINT vk,
                                    bool ctrl,
                                    bool shift,
                                    bool alt) {
  const RebindableShortcut* target = nullptr;
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    if (name == def.name) {
      target = &def;
      break;
    }
  }
  if (!target) {
    return;
  }
  // vk 0 is the UNBOUND chord (the recorder's Delete): a stored override
  // with no key, so the row stays inert across restarts; no modifier rides
  // it.
  const PhiShortcutChord chord =
      vk ? PhiShortcutChord{vk, ctrl, shift, alt} : PhiShortcutChord{};
  // Steal the chord from whichever rebindable currently answers to it — the
  // stolen shortcut goes UNBOUND (vk 0) until given a new chord or restored.
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    if (chord.vk && name != def.name && EffectiveChord(def.name) == chord) {
      settings_.shortcut_overrides[def.name] = {};
    }
  }
  // Rebinding back to the default is a restore, not an override.
  if (chord == target->def) {
    settings_.shortcut_overrides.erase(name);
  } else {
    settings_.shortcut_overrides[name] = {chord.vk, chord.ctrl, chord.shift,
                                          chord.alt};
  }
  SaveShortcuts();
  Notify(PreferenceChange::kShortcuts);
}

void PhiPreferences::RestoreShortcut(const std::string& name) {
  if (settings_.shortcut_overrides.erase(name) == 0) {
    return;
  }
  SaveShortcuts();
  Notify(PreferenceChange::kShortcuts);
}

void PhiPreferences::RestoreAllShortcuts() {
  if (settings_.shortcut_overrides.empty()) {
    return;
  }
  settings_.shortcut_overrides.clear();
  SaveShortcuts();
  Notify(PreferenceChange::kShortcuts);
}

bool PhiPreferences::AnyShortcutCustomized() const {
  return !settings_.shortcut_overrides.empty();
}

PhiShortcutChord PhiPreferences::EffectiveChord(const std::string& name) const {
  auto it = settings_.shortcut_overrides.find(name);
  if (it != settings_.shortcut_overrides.end()) {
    const model::ShortcutChord& chord = it->second;
    return {chord.vk, chord.ctrl, chord.shift, chord.alt};
  }
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    if (name == def.name) {
      return def.def;
    }
  }
  return {};
}

UINT PhiPreferences::MatchRebindableChord(UINT vk,
                                          bool ctrl,
                                          bool shift,
                                          bool alt) const {
  const PhiShortcutChord pressed{vk, ctrl, shift, alt};
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    const PhiShortcutChord chord = EffectiveChord(def.name);
    if (chord.vk && chord == pressed) {
      return def.command;
    }
  }
  // A row's own chord, any row's, wins over another row's hidden alias.
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    if (def.alias.vk && def.alias == pressed &&
        EffectiveChord(def.name) == def.def) {
      return def.command;
    }
  }
  return 0;
}

bool PhiPreferences::IsDisplacedDefaultChord(UINT vk,
                                             bool ctrl,
                                             bool shift,
                                             bool alt) const {
  const PhiShortcutChord pressed{vk, ctrl, shift, alt};
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    if (def.def == pressed && EffectiveChord(def.name) != pressed) {
      return true;
    }
    if (def.alias.vk && def.alias == pressed &&
        EffectiveChord(def.name) != def.def) {
      return true;
    }
    // Chromium binds Ctrl+Shift+= beside Ctrl+= for zoom in (the shifted
    // key is the "+" the label names); the twin goes dead with its row.
    if (def.def.vk == VK_OEM_PLUS && !def.def.shift) {
      PhiShortcutChord twin = def.def;
      twin.shift = true;
      if (pressed == twin && EffectiveChord(def.name) != def.def) {
        return true;
      }
    }
  }
  return false;
}

std::optional<std::wstring> PhiPreferences::RebindableChordLabel(
    UINT command) const {
  for (const RebindableShortcut& def : kRebindableShortcuts) {
    if (def.command == command) {
      const PhiShortcutChord chord = EffectiveChord(def.name);
      return chord.vk ? PhiFormatChord(chord) : std::wstring();
    }
  }
  return std::nullopt;
}

// --- Mirrors ----------------------------------------------------------------

void PhiPreferences::SetReaderStyle(const model::ReaderStyle& style) {
  settings_.reader = style;
  MarkDirty();
}

void PhiPreferences::SetPinScopeMirror(PhiPinScope scope) {
  if (CoreRouted()) return; // Owned by coordinated core pin-scope work.
  if (settings_.pin_scope == scope) {
    return;
  }
  settings_.pin_scope = scope;
  MarkDirty();
  Notify(PreferenceChange::kPinScope);
}

void PhiPreferences::MarkDirty() {
  if (dirty_) {
    dirty_();
  }
}

void PhiPreferences::Notify(PreferenceChange what) {
  // Over a copy: an observer may unsubscribe (or open a window that
  // subscribes) from inside the callback.
  const std::vector<Observer*> observers = observers_;
  for (Observer* observer : observers) {
    observer->OnPreferencesChanged(what);
  }
}

}  // namespace phi_client
