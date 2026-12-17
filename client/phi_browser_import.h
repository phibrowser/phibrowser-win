// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_BROWSER_IMPORT_H_
#define PHIBROWSER_WIN_CLIENT_PHI_BROWSER_IMPORT_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

// The model half of "Import from Another Browser…" — the Mac's
// BrowserDataImporter, ImportDataType and ArcDataParserTool
// (Sources/UserInterface/Onboarding/Importer). The window
// (phi_import_window.h) is the view; the coordinator runs the import.
//
// Windows' sources are the Chromium family the Mac reads plus the two
// Chromium browsers Windows users have instead of Safari and Dia: Chrome,
// Microsoft Edge, Brave and Arc for Windows, each read by the fork's
// ImporterProxy, then a user-picked file. Arc's bookmarks are its Space's
// pinned tree from StorableSidebar.json, parsed here as the Mac parses it;
// every other source's bookmarks are staged in the window profile's
// CHROMIUM bookmark model and copied into the client store afterwards.

namespace phi_client {

class PhiTabStore;

// The import window's rows, in display order.
enum class PhiImportSource { kChrome, kEdge, kBrave, kArc, kFile };

inline constexpr PhiImportSource kPhiImportSources[] = {
    PhiImportSource::kChrome, PhiImportSource::kEdge, PhiImportSource::kBrave,
    PhiImportSource::kArc, PhiImportSource::kFile};

// The framework's / analytics' name: "chrome", "edge", "brave", "arc",
// "file".
const char* PhiImportSourceKey(PhiImportSource source);
std::optional<PhiImportSource> PhiImportSourceFromKey(std::string_view key);
// The browser's name in status lines ("Chrome", "Edge", …; a product name,
// not localized — the Mac's browserName(for:)).
const wchar_t* PhiImportSourceName(PhiImportSource source);
bool PhiImportSourceIsChromium(PhiImportSource source);

// The Mac's ImportDataType.
enum class PhiImportDataType { kBookmarks, kHistory, kCookies, kExtensions };
// The Chromium bridge's word ("favorites", "history", "cookies",
// "extensions").
const char* PhiImportDataTypeWire(PhiImportDataType type);
// The analytics' normalised word ("bookmarks", …).
const char* PhiImportDataTypeAnalytics(PhiImportDataType type);
// The toggle label's string key.
const char* PhiImportDataTypeLabelKey(PhiImportDataType type);
// The toggles a source's row offers; the file row has none (it is a
// picker, and Chromium decides what the file holds).
std::vector<PhiImportDataType> PhiImportAvailableTypes(PhiImportSource source);

// How much browsing history an import brings over (PHI-2374): the most
// recent N rows, or 0 for all of them. The choices offer these, in order;
// 2,000 is the default (what the importer always took before).
inline constexpr int kPhiHistoryImportLimits[] = {2000, 10000, 0};
inline constexpr int kPhiDefaultHistoryImportLimit = 2000;
// True for one of kPhiHistoryImportLimits.
bool PhiHistoryImportLimitValid(int limit);
// The choice's label string key.
const char* PhiHistoryImportLimitLabelKey(int limit);
// The harness' word: "2000", "10000", "all".
std::string PhiHistoryImportLimitToken(int limit);
// The harness' word back; nullopt when it is none of them.
std::optional<int> PhiHistoryImportLimitFromToken(std::string_view token);
// The framework's data_types entry that caps the history import
// ("history_limit=N"); empty for all, which is the framework's default.
std::string PhiHistoryImportLimitWire(int limit);

// One profile of a Chromium-family install, from its Local State.
struct PhiChromiumProfile {
  std::string directory;  // "Default", "Profile 1"
  std::string name;       // The display name; the directory when empty.
  std::string email;      // The signed-in account, when there is one.
};
// profile.profiles_order with each entry's info_cache name and user_name
// (the Mac's loadChromiumProfiles). Empty for unreadable JSON.
std::vector<PhiChromiumProfile> PhiParseChromiumProfiles(
    std::string_view local_state_json);

// A bookmark tree the client lands (the Mac's ArcDataParserTool.Bookmark).
struct PhiImportBookmark {
  std::string title;
  std::string url;  // Empty for a folder.
  bool folder = false;
  // A split entry: the second page and Phi's layout word ("vertical" /
  // "horizontal"; empty = the default).
  std::string secondary_url;
  std::string secondary_title;
  std::string layout;
  std::vector<PhiImportBookmark> children;
  // Arc's item id (a split entry: the split's own id), so a migration can
  // find what it already landed. Empty for a Chromium import.
  std::string source_id;
};

// One Arc Space: its title, the Chromium profile directory its data lives
// in (nullopt when Arc's record is unreadable — then only its bookmarks
// may be imported, never Default's data) and its pinned tree.
struct PhiArcSpace {
  std::string id;
  std::string title;
  std::optional<std::string> profile_directory;
  PhiImportBookmark root;
  // customInfo, which only the migration (phi_arc_migration.h) reads; each
  // is empty when the Space has none or a shape this parser does not know.
  // The icon is the emoji's text, else Arc's named icon ("flash", "star");
  // the colour is the window theme's "#rrggbb".
  std::string icon_emoji;
  std::string icon_name;
  std::string color_hex;
};
// One Arc profile's Favorites (Arc's top-app row) in source order: plain
// pages and two-page splits, never folders. `profile_directory` is nullopt
// when the marker naming the profile is missing or unreadable.
struct PhiArcFavorites {
  std::optional<std::string> profile_directory;
  std::vector<PhiImportBookmark> entries;
};
// Everything the migration reads from StorableSidebar.json.
struct PhiArcSidebar {
  std::vector<PhiArcSpace> spaces;  // Arc's sidebar order.
  std::vector<PhiArcFavorites> favorites;
};
// StorableSidebar.json → the Spaces in Arc's sidebar order (the Mac's
// ArcDataParserTool.parse, without the Favorites and theme the Migration
// wizard reads). Reads the Mac's file and Arc for Windows' (which keeps its
// synced copy under firebaseSyncState.syncData). `untitled` names a Space
// with no title. Nullopt when the file has no sidebar.containers.
std::optional<std::vector<PhiArcSpace>> PhiParseArcSidebar(
    std::string_view json,
    const std::string& untitled);
// PhiParseArcSidebar plus each profile's Favorites (the Mac's
// ArcDataParserTool.parse in full). A Favorites row this parser cannot
// read costs the Favorites, never the Spaces.
std::optional<PhiArcSidebar> PhiParseArcSidebarFull(
    std::string_view json,
    const std::string& untitled);
// The bookmarks (not folders) in a tree, the root included.
int PhiCountImportBookmarks(const PhiImportBookmark& node);

// --- This machine -----------------------------------------------------------

// The source's Chromium user-data folder (holding Local State), or empty
// when the browser is not installed; always empty for kFile. Mirrors the
// folders the fork's importers read.
std::wstring PhiImportUserDataDir(PhiImportSource source);
// Arc's StorableSidebar.json, beside its User Data.
std::wstring PhiArcSidebarPath();
// Whether Arc for Windows is installed AND has written its sidebar: what
// "Migrate from Arc…" needs to be offered at all (the Mac greys its
// migration item when no source is found). Cheap: a folder match and one
// attribute read, nothing parsed.
bool PhiArcSidebarAvailable();
std::vector<PhiChromiumProfile> PhiLoadChromiumProfiles(PhiImportSource source);
// Whether the source seals its cookies with an app-bound key
// (os_crypt.app_bound_encrypted_key in its Local State: Chrome 127+, current
// Edge). Only the browser's own elevation service can unwrap that key, so
// its cookies cannot be imported and the row offers no Cookies toggle.
bool PhiImportUsesAppBoundKey(PhiImportSource source);
// Whether the cookie store of `source`'s profile `profile_directory`
// ("Default" when empty) is there but cannot be opened for reading. A
// running Chromium browser (Arc, Chrome, Edge, Brave) holds its
// Network\Cookies without sharing, and the framework's importer then drops
// cookies from the run without reporting it (ChromiumImporterCanImport's
// PathIsReadable probe; PHI-2466). Opens the file the same way, so true
// means "cookies would be skipped right now". False when there is no store.
bool PhiImportCookiesLocked(PhiImportSource source,
                            const std::string& profile_directory);
// PhiImportAvailableTypes for this machine's install of `source`.
std::vector<PhiImportDataType> PhiImportOfferedTypes(PhiImportSource source);
// Arc's Spaces sorted by title, as the Mac's picker lists them. Empty (and
// a WARNING saying why) when the sidebar is missing, unreadable, not Arc's
// shape or lists no Space.
std::vector<PhiArcSpace> PhiLoadArcSpaces(const std::string& untitled);
// Whether an Arc for Windows package folder is there at all, with or
// without a User Data folder in it.
bool PhiArcPackageInstalled();
// The whole sidebar for the migration, in Arc's order. kNotInstalled: no
// Arc for Windows data folder; kUnreadable: the folder is there but
// StorableSidebar.json is missing, unreadable or not Arc's shape.
enum class PhiArcLoadStatus { kOk, kNotInstalled, kUnreadable };
PhiArcLoadStatus PhiLoadArcSidebar(const std::string& untitled,
                                   PhiArcSidebar* out);

// --- Landing in the client store ---------------------------------------------

// The window profile's Chromium bookmark tree (PhiFramework::
// AllBookmarksJson) after an import: the bookmark bar's children — the
// "Imported From <browser>" folders the fork's ProfileWriter filed each
// source under — go to the Space's root, Chromium-sourced (the Mac's
// saveChromiumBookmarksToLocalStore). Returns the bookmarks written
// (folders not counted), or -1 when the tree has no bookmark bar.
int PhiLandChromiumBookmarks(PhiTabStore& store,
                             const std::string& profile_id,
                             const std::string& space_id,
                             const base::ListValue& tree);
// One Arc Space's tree under "Imported From Arc" ▸ <Space> (the Mac's
// saveArcBookmarksToLocalStore). Returns the bookmarks written.
int PhiLandArcSpace(PhiTabStore& store,
                    const std::string& profile_id,
                    const std::string& space_id,
                    const PhiArcSpace& space,
                    const std::string& arc_folder_title);
// The Space root's order after an import: other folders, then the
// imported-browser folders in the window's row order, then the rest (the
// Mac's reorderImportedBrowserFolders).
void PhiReorderImportedFolders(PhiTabStore& store,
                               const std::string& profile_id,
                               const std::string& space_id,
                               const std::string& arc_folder_title);

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_BROWSER_IMPORT_H_
