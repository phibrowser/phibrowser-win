// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_bookmark_manager.h"
#include "client/phi_pop_animation.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdlib>
#include <cwctype>
#include <map>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "client/phi_client_analytics.h"
#include "client/phi_dwrite.h"
#include "client/phi_folder_icons.h"
#include "client/phi_glyph_bitmap.h"
#include "client/phi_history_page.h"
#include "client/phi_i18n.h"
#include "client/phi_mac_icons.h"
#include "client/phi_new_tab_page.h"
#include "client/phi_opaque_edit.h"
#include "client/phi_popup_chrome.h"
#include "client/phi_prompt.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"

namespace phi_client {

namespace {

// Page metrics (DIP), following the Mac page's proportions.
constexpr int kPagePad = 24;
constexpr int kHeaderHeight = 64;
constexpr int kSearchWidth = 260;
constexpr int kSearchHeight = 28;
constexpr int kButtonWidth = 104;
constexpr int kButtonHeight = 28;
constexpr int kRowHeight = 32;
constexpr int kIndent = 18;
constexpr int kTwisty = 14;
constexpr int kIconSize = 16;
constexpr int kColumnGap = 24;
// The Address column takes the trailing 45% of the body, as the Mac's
// stretching Address column settles to at a typical page width.
constexpr int kAddressPercent = 45;
constexpr int kRowRadius = 6;

const wchar_t kClassName[] = L"PhiBookmarkManager";
constexpr int kSearchId = 4101;
// The New Folder button rides in hits_ with the rows; its key is out of
// the rows' index space.
constexpr int kNewFolderKey = -1;
// The Import button beside it (GitHub issue 6): the app menu's "Import from
// another browser…" window, reachable from the page a user looks on first.
constexpr int kImportKey = -2;
// The width kept clear for the "Bookmarks" title before the header buttons.
constexpr int kTitleReserve = 130;

// The four faces, in DESIGN units — the base's PhiFontSet scales them.
constexpr int kTitleSize = 20;
constexpr int kRowSize = 13;
constexpr int kDimSize = 12;
constexpr int kButtonSize = 12;

// Case-insensitive, whitespace-trimmed containment — the Mac matches
// localized/case/diacritic-insensitively; this keeps the case and whitespace
// halves and leaves diacritic folding to a later pass.
std::wstring Fold(const std::wstring& text) {
  std::wstring out = text;
  std::transform(out.begin(), out.end(), out.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
  return out;
}

std::wstring Trim(const std::wstring& text) {
  size_t begin = text.find_first_not_of(L" \t\r\n");
  if (begin == std::wstring::npos) {
    return std::wstring();
  }
  size_t end = text.find_last_not_of(L" \t\r\n");
  return text.substr(begin, end - begin + 1);
}

// Puts `text` on the clipboard (the context menu's Copy Link).
void CopyToClipboard(HWND owner, const std::wstring& text) {
  if (!::OpenClipboard(owner)) {
    return;
  }
  ::EmptyClipboard();
  const size_t count = text.size() + 1;
  if (HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, count * sizeof(wchar_t))) {
    if (void* dest = ::GlobalLock(mem)) {
      // SAFETY: the allocation above is exactly `count` wchar_t.
      auto span = UNSAFE_BUFFERS(
          base::span<wchar_t>(static_cast<wchar_t*>(dest), count));
      std::copy(text.begin(), text.end(), span.begin());
      span[text.size()] = L'\0';
      ::GlobalUnlock(mem);
      if (::SetClipboardData(CF_UNICODETEXT, mem)) {
        mem = nullptr;  // The system owns it now.
      }
    }
    if (mem) {
      ::GlobalFree(mem);
    }
  }
  ::CloseClipboard();
}

}  // namespace

PhiBookmarkManager::PhiBookmarkManager(PhiShellWindow* controller)
    : controller_(controller) {}

PhiBookmarkManager::~PhiBookmarkManager() {
  EndSession();  // A window closing over the page ends its session too.
  Destroy();  // Takes the search field with it.
  if (field_brush_) {
    ::DeleteObject(field_brush_);
  }
}

// static
const char* PhiBookmarkManager::ManagerUrl() {
  return "chrome://bookmarks/";
}

// static
bool PhiBookmarkManager::IsManagerUrl(const std::string& url) {
  return url.rfind("chrome://bookmarks", 0) == 0 ||
         url.rfind("phi://bookmarks", 0) == 0;
}

std::string PhiTabDisplayTitle(const std::string& title,
                               const std::string& url,
                               const std::string& pending_url) {
  if (PhiBookmarkManager::IsManagerUrl(url)) {
    return "Bookmarks";
  }
  // The native History page's tab (the Mac's HistoryRoute.tabTitle).
  if (PhiHistoryPage::IsHistoryUrl(url)) {
    return base::WideToUTF8(PhiStr("history.tab.title"));
  }
  const std::string name =
      !title.empty() ? title
                     : PhiUntitledTabName(!url.empty() ? url : pending_url);
  static constexpr char kChrome[] = "chrome://";
  if (name.rfind(kChrome, 0) == 0) {
    return "phi://" + name.substr(sizeof(kChrome) - 1);
  }
  return name;
}

std::string PhiUntitledTabName(const std::string& url) {
  if (url.empty()) {
    return std::string();
  }
  if (PhiNewTabPage::IsNewTabUrl(url)) {
    return base::WideToUTF8(PhiStr("app.newTab"));
  }
  // The query and fragment stay; only the scheme, host and path are read.
  const size_t tail = url.find_first_of("?#");
  const std::string head = url.substr(0, tail);
  const std::string rest =
      tail == std::string::npos ? std::string() : url.substr(tail);
  if (head.rfind("file:", 0) == 0) {
    // A file by its name, as Chromium titles one.
    const size_t slash = head.find_last_of("/\\");
    const std::string file =
        slash == std::string::npos ? head : head.substr(slash + 1);
    return file.empty() ? url : file;
  }
  std::string name = head;
  const size_t scheme = name.find("://");
  if (scheme != std::string::npos) {
    const std::string kind = name.substr(0, scheme);
    std::string after = name.substr(scheme + 3);
    // A lone trailing slash after a bare host goes (any standard scheme).
    if (rest.empty() && !after.empty() &&
        after.find('/') == after.size() - 1) {
      after.pop_back();
    }
    if (kind == "http" || kind == "https") {
      if (after.rfind("www.", 0) == 0) {
        after = after.substr(4);
      }
      name = after;
    } else {
      name = kind + "://" + after;
    }
  }
  name += rest;
  for (size_t at = name.find("%20"); at != std::string::npos;
       at = name.find("%20", at + 1)) {
    name.replace(at, 3, " ");
  }
  return name;
}

bool PhiBookmarkManager::visible() const {
  return IsPanelVisible();
}

PhiPalette PhiBookmarkManager::QueryPalette() const {
  return controller_ ? controller_->CurrentPalette() : PhiPalette();
}

bool PhiBookmarkManager::HeaderButtonHot(int key) const {
  const int hit = hovered();
  return hit >= 0 && hits()[static_cast<size_t>(hit)].key == key;
}

void PhiBookmarkManager::EnsureWindow() {
  if (alive()) {
    return;
  }
  HWND owner = controller_ ? controller_->shell_hwnd() : nullptr;
  if (!owner) {
    return;
  }
  ClassSpec spec;
  spec.name = kClassName;
  spec.style = CS_DBLCLKS;  // The outline opens rows on double-click.
  Options options;
  // WS_CLIPCHILDREN for the search EDIT; WS_CLIPSIBLINGS is PhiPanel's and
  // keeps the content card's corner caps visible.
  options.style = WS_CLIPCHILDREN;
  const RECT nothing = {0, 0, 0, 0};
  if (!CreatePanel(spec, owner, nothing, options)) {
    return;
  }
  EnsureSearchField();
}

void PhiBookmarkManager::EnsureSearchField() {
  if (search_ || !alive()) {
    return;
  }
  // No WS_EX_CLIENTEDGE: Paint() draws the field's box in palette colours.
  search_ = ::CreateWindowExW(
      0, L"EDIT", L"",
      WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT, 0, 0, 0, 0, hwnd(),
      reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kSearchId)),
      ::GetModuleHandleW(nullptr), nullptr);
  if (search_) {
    ::SendMessageW(search_, WM_SETFONT,
                   reinterpret_cast<WPARAM>(fonts().Get(kRowSize, FW_NORMAL)),
                   TRUE);
  }
  if (search_) {
    // No EM_SETCUEBANNER: SearchFieldProc draws "Search bookmarks" itself,
    // in the palette's placeholder grey.
    ::SetWindowLongPtrW(search_, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(this));
    search_base_proc_ = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
        search_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&SearchFieldProc)));
  }
}

// static
LRESULT CALLBACK PhiBookmarkManager::SearchFieldProc(HWND hwnd,
                                                     UINT msg,
                                                     WPARAM wparam,
                                                     LPARAM lparam) {
  auto* self = reinterpret_cast<PhiBookmarkManager*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  WNDPROC base = self && self->search_base_proc_ ? self->search_base_proc_
                                                 : ::DefWindowProcW;
  if (self && self->controller_) {
    if (msg == WM_PAINT) {
      // The ground WM_CTLCOLOREDIT hands the EDIT, and the Settings search's
      // placeholder colour (label_tertiary, the Mac's placeholder grey).
      const PhiPalette colors = self->QueryPalette();
      self->search_ground_ = colors.hover_strong;
      self->search_ink_ = colors.label_tertiary;
      if (PhiPaintEditOpaque(hwnd, base, colors.hover_strong,
                             self->search_surface_,
                             PhiStr("bookmarkManager.searchBookmarks"),
                             colors.label_tertiary)) {
        return 0;
      }
    } else if (msg == WM_ERASEBKGND) {
      return 1;  // WM_PAINT supplies the complete opaque interior.
    }
  }
  // The EDIT also draws synchronously while typing or selecting: redraw that
  // output through the opaque path once the native operation has run.
  const bool repaint = self && PhiEditDrawsDirectly(msg, wparam);
  const LRESULT result = ::CallWindowProcW(base, hwnd, msg, wparam, lparam);
  if (repaint && ::IsWindow(hwnd)) {
    ::InvalidateRect(hwnd, nullptr, FALSE);
  }
  return result;
}

void PhiBookmarkManager::LayoutChrome() {
  if (!alive()) {
    return;
  }
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  const int pad = Scaled(kPagePad);
  const int header_mid = rc.top + Scaled(kHeaderHeight) / 2;
  const int search_w = Scaled(kSearchWidth);
  const int search_h = Scaled(kSearchHeight);
  const int button_w = Scaled(kButtonWidth);
  const int button_h = Scaled(kButtonHeight);
  search_box_ = {rc.right - pad - search_w, header_mid - search_h / 2,
                 rc.right - pad, header_mid - search_h / 2 + search_h};
  if (search_) {
    // The EDIT is one text line high, centred in the box, inset from its
    // rounded ends.
    int line = Scaled(16);
    if (HDC screen = ::GetDC(nullptr)) {
      HGDIOBJ prev = ::SelectObject(
          screen, reinterpret_cast<HGDIOBJ>(
                      ::SendMessageW(search_, WM_GETFONT, 0, 0)));
      TEXTMETRICW tm = {};
      if (::GetTextMetricsW(screen, &tm)) {
        line = tm.tmHeight;
      }
      ::SelectObject(screen, prev);
      ::ReleaseDC(nullptr, screen);
    }
    line = std::min(line, search_h - 2);
    const int inset = Scaled(8);
    ::SetWindowPos(search_, nullptr, search_box_.left + inset,
                   header_mid - line / 2, search_w - 2 * inset, line,
                   SWP_NOZORDER | SWP_NOACTIVATE);
  }
  new_folder_button_ = {rc.right - pad - search_w - Scaled(12) - button_w,
                        header_mid - button_h / 2,
                        rc.right - pad - search_w - Scaled(12),
                        header_mid + button_h / 2};
  import_button_ = new_folder_button_;
  ::OffsetRect(&import_button_, -(button_w + Scaled(8)), 0);
  // A narrow page has no room for it beside the title: the button goes,
  // and the app menu's Bookmarks ▸ Import bookmarks… stays.
  if (import_button_.left < rc.left + pad + Scaled(kTitleReserve)) {
    ::SetRectEmpty(&import_button_);
  }
}

void PhiBookmarkManager::Show() {
  EnsureWindow();
  if (!alive()) {
    return;
  }
  Reposition();
  Refresh();
  ShowPanel();
  BeginSession();
}

void PhiBookmarkManager::Hide() {
  EndSession();
  HidePanel();
}

void PhiBookmarkManager::BeginSession() {
  if (session_open_) {
    return;
  }
  session_open_ = true;
  session_edited_ = false;
  if (controller_ && controller_->window_host()) {
    controller_->window_host()->CaptureAnalytics(
        kAnalyticsModuleBookmarks, kEventBookmarkManagerOpened,
        base::DictValue());
  }
}

void PhiBookmarkManager::EndSession() {
  if (!session_open_) {
    return;
  }
  session_open_ = false;
  if (session_edited_ && controller_ && controller_->window_host()) {
    controller_->window_host()->CaptureAnalytics(
        kAnalyticsModuleBookmarks, kEventBookmarkManagerEdited,
        base::DictValue());
  }
  session_edited_ = false;
}

void PhiBookmarkManager::Reposition() {
  if (!alive() || !controller_) {
    return;
  }
  SyncDpiFromParent();
  SetPagePanelBounds(controller_->ContentRect(), Scaled(8));
  RaisePanel();
  LayoutChrome();
  Rebuild();
}

void PhiBookmarkManager::Refresh() {
  if (!alive()) {
    return;
  }
  Rebuild();
  // Re-reads QueryPalette() and repaints: a palette ramp moves the page
  // with the chrome.
  NotifyThemeChanged();
}

void PhiBookmarkManager::OnDpiChanged(UINT) {
  if (search_) {
    ::SendMessageW(search_, WM_SETFONT,
                   reinterpret_cast<WPARAM>(fonts().Get(kRowSize, FW_NORMAL)),
                   TRUE);
  }
  LayoutChrome();
  Rebuild();
}

void PhiBookmarkManager::OnSize(int, int) {
  LayoutChrome();
  Rebuild();
  Invalidate();
}

// static
std::vector<PhiBookmarkManager::Row::Pane> PhiBookmarkManager::PanesOf(
    PhiStoredRowView& view) {
  std::vector<Row::Pane> panes;
  for (PhiStoredRowView::ExtraPane& extra : view.more) {
    Row::Pane pane;
    pane.url = extra.url;
    pane.title = base::UTF8ToWide(extra.title);
    pane.favicon = std::move(extra.favicon_bgra);
    pane.favicon_width = extra.favicon_width;
    pane.favicon_height = extra.favicon_height;
    panes.push_back(std::move(pane));
  }
  return panes;
}

void PhiBookmarkManager::AppendSubtree(const std::string& parent_guid,
                                       int depth) {
  if (!controller_ || !controller_->sidebar_host()) {
    return;
  }
  for (PhiStoredRowView& view :
       controller_->sidebar_host()->BookmarkRows(controller_->slot().value,
                                         parent_guid)) {
    Row row;
    row.guid = view.guid;
    row.parent_guid = parent_guid;
    row.title = base::UTF8ToWide(!view.title.empty() ? view.title : view.url);
    row.url = view.url;
    row.title_b = base::UTF8ToWide(view.title_b);
    row.url_b = view.url_b;
    row.favicon_b = std::move(view.favicon_b_bgra);
    row.favicon_b_width = view.favicon_b_width;
    row.favicon_b_height = view.favicon_b_height;
    row.more = PanesOf(view);
    row.icon = view.icon;
    row.folder = view.folder;
    row.depth = depth;
    row.favicon = std::move(view.favicon_bgra);
    row.favicon_width = view.favicon_width;
    row.favicon_height = view.favicon_height;
    if (row.folder) {
      row.child_count = static_cast<int>(
          controller_->sidebar_host()
              ->BookmarkRows(controller_->slot().value, row.guid)
              .size());
      row.expanded = expanded_.count(row.guid) > 0;
    }
    const bool expanded = row.folder && row.expanded;
    const std::string guid = row.guid;
    rows_.push_back(std::move(row));
    if (expanded) {
      AppendSubtree(guid, depth + 1);
    }
  }
}

void PhiBookmarkManager::AppendMatches(const std::string& parent_guid) {
  if (!controller_ || !controller_->sidebar_host()) {
    return;
  }
  const std::wstring needle = Fold(Trim(query_));
  for (PhiStoredRowView& view :
       controller_->sidebar_host()->BookmarkRows(controller_->slot().value,
                                         parent_guid)) {
    const std::wstring title = base::UTF8ToWide(view.title);
    const std::wstring url = base::UTF8ToWide(view.url);
    const std::wstring title_b = base::UTF8ToWide(view.title_b);
    const std::wstring url_b = base::UTF8ToWide(view.url_b);
    bool hit = Fold(title).find(needle) != std::wstring::npos ||
               Fold(url).find(needle) != std::wstring::npos ||
               Fold(title_b).find(needle) != std::wstring::npos ||
               Fold(url_b).find(needle) != std::wstring::npos;
    for (const PhiStoredRowView::ExtraPane& pane : view.more) {
      hit = hit ||
            Fold(base::UTF8ToWide(pane.title)).find(needle) !=
                std::wstring::npos ||
            Fold(base::UTF8ToWide(pane.url)).find(needle) != std::wstring::npos;
    }
    const std::string guid = view.guid;
    const bool folder = view.folder;
    if (hit) {
      Row row;
      row.guid = view.guid;
      row.parent_guid = parent_guid;
      row.title =
          base::UTF8ToWide(!view.title.empty() ? view.title : view.url);
      row.url = view.url;
      row.title_b = title_b;
      row.url_b = view.url_b;
      row.favicon_b = std::move(view.favicon_b_bgra);
      row.favicon_b_width = view.favicon_b_width;
      row.favicon_b_height = view.favicon_b_height;
      row.more = PanesOf(view);
      row.icon = view.icon;
      row.folder = folder;
      // Results are FLAT root rows and folders are not expandable here, as
      // the spec requires — a flat index is not a sibling index.
      row.depth = 0;
      row.favicon = std::move(view.favicon_bgra);
      row.favicon_width = view.favicon_width;
      row.favicon_height = view.favicon_height;
      if (folder) {
        row.child_count = static_cast<int>(
            controller_->sidebar_host()
                ->BookmarkRows(controller_->slot().value, guid)
                .size());
      }
      rows_.push_back(std::move(row));
    }
    if (folder) {
      AppendMatches(guid);  // Depth-first source order.
    }
  }
}

void PhiBookmarkManager::Rebuild() {
  rows_.clear();
  if (!alive()) {
    ClearHits();
    return;
  }
  if (Trim(query_).empty()) {
    AppendSubtree(std::string(), 0);
  } else {
    AppendMatches(std::string());
  }
  LayoutRows();
}

void PhiBookmarkManager::LayoutRows() {
  // Clamp FIRST, against the new row count, so a delete at the bottom of a
  // scrolled list lays out flush instead of leaving a blank gap.
  ClampScroll();
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  const int pad = Scaled(kPagePad);
  int y = rc.top + Scaled(kHeaderHeight) - scroll_;
  for (Row& row : rows_) {
    row.bounds = {rc.left + pad, y, rc.right - pad, y + Scaled(kRowHeight)};
    const int text_left =
        row.bounds.left + row.depth * Scaled(kIndent) + Scaled(4);
    row.disclosure = {text_left, y + (Scaled(kRowHeight) - Scaled(kTwisty)) / 2,
                      text_left + Scaled(kTwisty),
                      y + (Scaled(kRowHeight) + Scaled(kTwisty)) / 2};
    y += Scaled(kRowHeight);
  }
  RebuildHits();
}

RECT PhiBookmarkManager::BodyRect() const {
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  rc.top += Scaled(kHeaderHeight);
  return rc;
}

bool PhiBookmarkManager::RowVisible(const Row& row) const {
  const RECT body = BodyRect();
  RECT shown = {};
  return ::IntersectRect(&shown, &row.bounds, &body) != FALSE;
}

void PhiBookmarkManager::RebuildHits() {
  ClearHits();
  // Rows are clipped to the body: a row scrolled under the header (or past
  // the bottom) is not pointable, as it is not painted.
  const RECT body = BodyRect();
  for (size_t i = 0; i < rows_.size(); ++i) {
    const Row& row = rows_[i];
    RECT shown = {};
    if (!::IntersectRect(&shown, &row.bounds, &body)) {
      continue;
    }
    AddHit(shown, static_cast<int>(i), row.title,
           row.folder ? PhiHitRole::kGroup : PhiHitRole::kListItem,
           selected_.count(row.guid) > 0);
  }
  // LAST, so it wins the pointer over a row scrolled under the header —
  // the two independent PtInRect tests this replaces could both answer yes.
  AddHit(new_folder_button_, kNewFolderKey,
         PhiStr("app.bookmarkFolderDialog.createTitle"), PhiHitRole::kButton);
  if (!::IsRectEmpty(&import_button_)) {
    AddHit(import_button_, kImportKey,
           std::wstring(PhiStr("appMenu.importFromBrowser")),
           PhiHitRole::kButton);
  }
}

int PhiBookmarkManager::ContentHeight() const {
  return static_cast<int>(rows_.size()) * Scaled(kRowHeight);
}

void PhiBookmarkManager::ClampScroll() {
  if (!alive()) {
    return;
  }
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  const int visible = rc.bottom - rc.top - Scaled(kHeaderHeight);
  const int limit = std::max(0, ContentHeight() - visible);
  scroll_ = std::max(0, std::min(limit, scroll_));
}

int PhiBookmarkManager::RowAt(POINT pt) const {
  // Only the body is a row surface; the header covers whatever scrolled
  // under it.
  const RECT body = BodyRect();
  if (!::PtInRect(&body, pt)) {
    return -1;
  }
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (::PtInRect(&rows_[i].bounds, pt)) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

std::vector<std::string> PhiBookmarkManager::SelectedGuids() const {
  std::vector<std::string> out;
  for (const Row& row : rows_) {
    if (selected_.count(row.guid) > 0) {
      out.push_back(row.guid);
    }
  }
  return out;
}

void PhiBookmarkManager::PaintRow(HDC dc,
                                  const Row& row,
                                  const PhiPalette& palette) {
  const bool is_selected = selected_.count(row.guid) > 0;
  if (is_selected) {
    const int r = Scaled(kRowRadius);
    PhiFillRoundRectAA(dc, row.bounds, r, palette.hover_strong);
    PhiStrokeRoundRectAA(dc, row.bounds, r, palette.accent, 1);
  }

  const int mid = (row.bounds.top + row.bounds.bottom) / 2;
  int x = row.bounds.left + row.depth * Scaled(kIndent) + Scaled(4);

  // Disclosure twisty — folders only, and never while a search flattens the
  // tree (the spec makes search results non-expandable).
  if (row.folder && Trim(query_).empty()) {
    RECT twisty = row.disclosure;
    ::SetTextColor(dc, palette.label_dim);
    HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kRowSize, FW_NORMAL));
    ::DrawTextW(dc, row.expanded ? L"▾" : L"▸", -1, &twisty,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, prev);
  }
  x += Scaled(kTwisty) + Scaled(6);

  const int icon_px = Scaled(kIconSize);
  RECT icon = {x, mid - icon_px / 2, x + icon_px, mid + icon_px / 2};
  if (row.folder) {
    const std::string resolved = PhiResolveFolderIcon(row.icon);
    const PhiMacIcon* mask = resolved == PhiFolderIconDefaultId()
                                 ? PhiPlainFolderMask(row.expanded)
                                 : PhiFolderIconMask(resolved);
    if (mask) {
      const std::vector<unsigned char> bgra =
          PhiTintedIconBgra(*mask, palette.label_dim, icon_px);
      if (!bgra.empty()) {
        PhiBlendBgra(dc, icon, bgra.data(), icon_px, icon_px);
      }
    }
  } else if (!row.favicon.empty()) {
    PhiDrawBgra(dc, icon, row.favicon.data(), row.favicon_width,
                row.favicon_height);
  }
  x = icon.right + Scaled(8);
  // A split bookmark shows every pane's favicon, as its Website cell does
  // on Mac (all panes of a split of three or four since 9f3756f2).
  if (!row.url_b.empty() && !row.favicon_b.empty()) {
    RECT icon_b = {x, mid - icon_px / 2, x + icon_px, mid + icon_px / 2};
    PhiDrawBgra(dc, icon_b, row.favicon_b.data(), row.favicon_b_width,
                row.favicon_b_height);
    x = icon_b.right + Scaled(8);
  }
  if (!row.url_b.empty()) {
    for (const Row::Pane& pane : row.more) {
      if (pane.favicon.empty()) {
        continue;
      }
      RECT icon_n = {x, mid - icon_px / 2, x + icon_px, mid + icon_px / 2};
      PhiDrawBgra(dc, icon_n, pane.favicon.data(), pane.favicon_width,
                  pane.favicon_height);
      x = icon_n.right + Scaled(8);
    }
  }

  const int body_width = row.bounds.right - row.bounds.left;
  const int address_left =
      row.bounds.right - body_width * kAddressPercent / 100;
  RECT title_rc = {x, row.bounds.top, address_left - Scaled(kColumnGap),
                   row.bounds.bottom};
  HGDIOBJ prev_font = ::SelectObject(dc, fonts().Get(kRowSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label);
  ::DrawTextW(dc, row.title.c_str(), -1, &title_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);

  // Address column: a folder's child count, a bookmark's URL, or the split's
  // "primary | secondary".
  std::wstring address;
  if (row.folder) {
    address = base::UTF8ToWide(base::NumberToString(row.child_count)) +
              (row.child_count == 1 ? L" item" : L" items");
  } else if (!row.url_b.empty()) {
    address = base::UTF8ToWide(row.url) + L"  |  " + base::UTF8ToWide(row.url_b);
    for (const Row::Pane& pane : row.more) {
      address += L"  |  " + base::UTF8ToWide(pane.url);
    }
  } else {
    address = base::UTF8ToWide(row.url);
  }
  RECT address_rc = {address_left, row.bounds.top, row.bounds.right,
                     row.bounds.bottom};
  ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label_dim);
  ::DrawTextW(dc, address.c_str(), -1, &address_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
  ::SelectObject(dc, prev_font);
}

void PhiBookmarkManager::Paint(HDC dc, const RECT&) {
  if (!controller_) {
    return;
  }
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  // Live, as before: the slot's palette ramps between frames. The base's
  // cached palette() is what the theme bus repaints against.
  const PhiPalette palette = QueryPalette();
  // The search EDIT is a window of its own: the shell's paint never reaches
  // it, so a palette change repaints it from here.
  if (search_ && (palette.hover_strong != search_ground_ ||
                  palette.label_tertiary != search_ink_)) {
    ::InvalidateRect(search_, nullptr, FALSE);
  }
  HBRUSH ground = ::CreateSolidBrush(palette.window_bg);
  ::FillRect(dc, &rc, ground);
  ::DeleteObject(ground);
  ::SetBkMode(dc, TRANSPARENT);

  const int pad = Scaled(kPagePad);
  RECT title_rc = {rc.left + pad, rc.top, rc.left + pad + Scaled(300),
                   rc.top + Scaled(kHeaderHeight)};
  HGDIOBJ prev_font = ::SelectObject(dc, fonts().Get(kTitleSize, FW_SEMIBOLD));
  ::SetTextColor(dc, palette.label);
  ::DrawTextW(dc, PhiStr("app.bookmarksMenu.title"), -1, &title_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

  // The "Import…" and "New Folder" buttons.
  ::SelectObject(dc, fonts().Get(kButtonSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label);
  const std::wstring import_label(PhiStr("bookmarkManager.import"));
  const struct {
    RECT bounds;
    int key;
    const wchar_t* label;
  } buttons[] = {{import_button_, kImportKey, import_label.c_str()},
                 {new_folder_button_, kNewFolderKey,
                  PhiStr("app.bookmarkFolderDialog.createTitle")}};
  for (const auto& button : buttons) {
    if (::IsRectEmpty(&button.bounds)) {
      continue;
    }
    PhiFillRoundRectAA(
        dc, button.bounds, Scaled(6),
        HeaderButtonHot(button.key) ? palette.hover_strong : palette.hover);
    PhiStrokeRoundRectAA(dc, button.bounds, Scaled(6), palette.border, 1);
    RECT button_text = button.bounds;
    ::DrawTextW(dc, button.label, -1, &button_text,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                    DT_END_ELLIPSIS);
  }

  // The search field's box: the EDIT's own ground and a hairline, as the
  // buttons beside it.
  if (search_ && !::IsRectEmpty(&search_box_)) {
    PhiFillRoundRectAA(dc, search_box_, Scaled(6), palette.hover_strong);
    PhiStrokeRoundRectAA(dc, search_box_, Scaled(6), palette.border, 1);
  }

  // A hairline under the header, then the rows.
  RECT rule = {rc.left + pad, rc.top + Scaled(kHeaderHeight) - 1,
               rc.right - pad, rc.top + Scaled(kHeaderHeight)};
  HBRUSH line = ::CreateSolidBrush(palette.separator);
  ::FillRect(dc, &rule, line);
  ::DeleteObject(line);
  ::SelectObject(dc, prev_font);

  if (rows_.empty()) {
    // The Mac's centred empty state; no synthetic node is added to the tree.
    RECT empty = {rc.left, rc.top + Scaled(kHeaderHeight), rc.right,
                  rc.bottom};
    HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kRowSize, FW_NORMAL));
    ::SetTextColor(dc, palette.label_tertiary);
    ::DrawTextW(dc,
                Trim(query_).empty() ? PhiStr("bookmarkManager.noBookmarksYet")
                                     : PhiStr("bookmarkManager.noBookmarksMatchYourSearch"),
                -1, &empty,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, prev);
    return;
  }

  // Clip the list so rows never paint over the header.
  const RECT body = {rc.left, rc.top + Scaled(kHeaderHeight), rc.right,
                     rc.bottom};
  HRGN clip = ::CreateRectRgnIndirect(&body);
  ::SelectClipRgn(dc, clip);
  for (const Row& row : rows_) {
    if (row.bounds.bottom < body.top || row.bounds.top > body.bottom) {
      continue;
    }
    PaintRow(dc, row, palette);
  }
  if (drag_active_ && drop_.valid) {
    // Where the drop lands: the folder taking it, or the 2px accent line.
    if (drop_.folder_row >= 0 &&
        drop_.folder_row < static_cast<int>(rows_.size())) {
      PhiStrokeRoundRectAA(
          dc, rows_[static_cast<size_t>(drop_.folder_row)].bounds, Scaled(6),
          palette.accent, Scaled(2));
    } else {
      RECT line = {drop_.line_left, drop_.line_y - Scaled(1),
                   rc.right - Scaled(kPagePad), drop_.line_y + Scaled(1)};
      HBRUSH accent = ::CreateSolidBrush(palette.accent);
      ::FillRect(dc, &line, accent);
      ::DeleteObject(accent);
    }
  }
  ::SelectClipRgn(dc, nullptr);
  ::DeleteObject(clip);
}

void PhiBookmarkManager::ClickAt(POINT pt, bool ctrl, bool shift) {
  if (::PtInRect(&new_folder_button_, pt)) {
    NewFolder(std::string());
    return;
  }
  if (::PtInRect(&import_button_, pt)) {
    if (controller_ && controller_->window_host()) {
      controller_->window_host()->RequestBrowserImport();
    }
    return;
  }
  const int index = RowAt(pt);
  if (index < 0) {
    selected_.clear();
    Invalidate();
    return;
  }
  const Row& row = rows_[static_cast<size_t>(index)];
  if (row.folder && Trim(query_).empty() && ::PtInRect(&row.disclosure, pt)) {
    if (expanded_.count(row.guid) > 0) {
      expanded_.erase(row.guid);
    } else {
      expanded_.insert(row.guid);
    }
    Refresh();
    return;
  }

  if (ctrl) {
    if (selected_.count(row.guid) > 0) {
      selected_.erase(row.guid);
    } else {
      selected_.insert(row.guid);
      anchor_guid_ = row.guid;
    }
  } else if (shift && !anchor_guid_.empty()) {
    int anchor = -1;
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (rows_[i].guid == anchor_guid_) {
        anchor = static_cast<int>(i);
        break;
      }
    }
    if (anchor >= 0) {
      selected_.clear();
      const int from = std::min(anchor, index);
      const int to = std::max(anchor, index);
      for (int i = from; i <= to; ++i) {
        selected_.insert(rows_[static_cast<size_t>(i)].guid);
      }
    }
  } else if (selected_.count(row.guid) > 0 && selected_.size() > 1 &&
             Trim(query_).empty()) {
    // Inside the selection: it may be dragged as a whole; a plain release
    // narrows it to this row then.
    ArmDrag(pt, row.guid);
    return;
  } else {
    selected_.clear();
    selected_.insert(row.guid);
    anchor_guid_ = row.guid;
    if (Trim(query_).empty()) {
      ArmDrag(pt, std::string());
    }
  }
  RebuildHits();  // hits_ carries the selection for assistive tech.
  Invalidate();
}

void PhiBookmarkManager::ArmDrag(POINT pt, const std::string& pending_click) {
  drag_armed_ = true;
  drag_active_ = false;
  drag_start_ = pt;
  drag_pending_click_ = pending_click;
  drop_ = DropTarget();
  ::SetCapture(hwnd());
}

std::vector<std::string> PhiBookmarkManager::SelectedRoots() const {
  std::vector<std::string> out;
  std::set<std::string> taken;
  for (const Row& row : rows_) {
    if (taken.count(row.parent_guid)) {
      if (row.folder) {
        taken.insert(row.guid);
      }
      continue;
    }
    if (selected_.count(row.guid)) {
      out.push_back(row.guid);
      if (row.folder) {
        taken.insert(row.guid);
      }
    }
  }
  return out;
}

PhiBookmarkManager::DropTarget PhiBookmarkManager::DropAt(POINT pt) const {
  DropTarget target;
  if (rows_.empty()) {
    return target;
  }
  const std::vector<std::string> moving = SelectedRoots();
  const std::set<std::string> moving_set(moving.begin(), moving.end());
  std::map<std::string, std::string> parent_of;
  for (const Row& row : rows_) {
    parent_of[row.guid] = row.parent_guid;
  }
  const int index = RowAt(pt);
  if (index < 0) {
    const Row& last = rows_.back();
    if (pt.y < last.bounds.bottom) {
      return target;
    }
    target.parent_guid.clear();  // Past the end: the root's end.
    target.line_y = last.bounds.bottom;
    target.line_left = rows_.front().bounds.left;
  } else {
    const Row& row = rows_[static_cast<size_t>(index)];
    const int height = row.bounds.bottom - row.bounds.top;
    const int y = pt.y - row.bounds.top;
    target.line_left = row.bounds.left;
    if (row.folder && y >= height / 4 && y < height - height / 4) {
      target.parent_guid = row.guid;  // Into the folder, at its end.
      target.folder_row = index;
    } else if (y < height / 2) {
      target.parent_guid = row.parent_guid;
      target.before_guid = row.guid;
      target.line_y = row.bounds.top;
    } else {
      // After the row (and its shown subtree): before its next sibling.
      target.parent_guid = row.parent_guid;
      target.line_y = row.bounds.bottom;
      for (size_t i = static_cast<size_t>(index) + 1; i < rows_.size(); ++i) {
        if (rows_[i].depth < row.depth) {
          break;
        }
        if (rows_[i].depth == row.depth) {
          target.before_guid = rows_[i].guid;
          break;
        }
      }
    }
  }
  // Never into itself or under itself (canMoveSelectedBookmarks).
  for (std::string at = target.parent_guid; !at.empty();) {
    if (moving_set.count(at)) {
      return DropTarget();
    }
    const auto up = parent_of.find(at);
    at = up == parent_of.end() ? std::string() : up->second;
  }
  // An anchor that is itself moving: the next sibling that stays.
  while (!target.before_guid.empty() && moving_set.count(target.before_guid)) {
    std::string next;
    bool past = false;
    for (const Row& row : rows_) {
      if (row.guid == target.before_guid) {
        past = true;
        continue;
      }
      if (past && row.parent_guid == target.parent_guid) {
        next = row.guid;
        break;
      }
    }
    target.before_guid = next;
  }
  target.valid = !moving.empty();
  return target;
}

void PhiBookmarkManager::UpdateDrag(POINT pt) {
  if (!drag_armed_) {
    return;
  }
  if (!drag_active_) {
    if (std::abs(pt.x - drag_start_.x) < ::GetSystemMetrics(SM_CXDRAG) &&
        std::abs(pt.y - drag_start_.y) < ::GetSystemMetrics(SM_CYDRAG)) {
      return;
    }
    drag_active_ = true;
  }
  drop_ = DropAt(pt);
  Invalidate();
}

void PhiBookmarkManager::EndDrag(bool commit) {
  if (!drag_armed_) {
    return;
  }
  const bool active = drag_active_;
  const DropTarget drop = drop_;
  const std::string pending = drag_pending_click_;
  drag_armed_ = false;
  drag_active_ = false;
  drag_pending_click_.clear();
  drop_ = DropTarget();
  if (::GetCapture() == hwnd()) {
    ::ReleaseCapture();
  }
  if (!active) {
    if (commit && !pending.empty()) {
      selected_.clear();
      selected_.insert(pending);
      anchor_guid_ = pending;
      RebuildHits();
    }
    Invalidate();
    return;
  }
  if (commit && drop.valid && controller_) {
    std::map<std::string, bool> folder_of;
    for (const Row& row : rows_) {
      folder_of[row.guid] = row.folder;
    }
    const auto key_of = [&](const std::string& guid) {
      return folder_of[guid] ? SidebarKey::Folder(guid)
                             : SidebarKey::Cell(guid);
    };
    SidebarPlace place;
    place.section = SidebarPlace::Section::kBookmarks;
    place.parent_guid = drop.parent_guid;
    if (!drop.before_guid.empty()) {
      place.before = key_of(drop.before_guid);
    }
    // Each root before the same anchor, in outline order: the block keeps
    // its order (moveSelectedBookmarks).
    const std::vector<std::string> roots = SelectedRoots();
    PhiUndoScope undo(controller_->sidebar_host(), controller_->slot().value,
                      roots.size() == 1 ? "spaceUndo.action.moveBookmark"
                                        : "spaceUndo.action.moveBookmarks");
    bool moved = false;
    for (const std::string& guid : roots) {
      moved = controller_->ApplySidebarCommand(SidebarMove{key_of(guid), place}) ||
              moved;
    }
    if (moved) {
      if (!drop.parent_guid.empty()) {
        expanded_.insert(drop.parent_guid);  // Show where they landed.
      }
      MarkEdited();
      Refresh();
      return;
    }
  }
  Invalidate();
}

void PhiBookmarkManager::OpenRow(const Row& row) {
  if (row.folder || row.url.empty() || !controller_ ||
      !controller_->sidebar_host()) {
    return;
  }
  controller_->sidebar_host()->RequestOpen(controller_->slot().value, row.url);
  if (!row.url_b.empty()) {
    controller_->sidebar_host()->RequestOpen(controller_->slot().value,
                                             row.url_b);
    for (const Row::Pane& pane : row.more) {
      controller_->sidebar_host()->RequestOpen(controller_->slot().value,
                                               pane.url);
    }
  }
}

void PhiBookmarkManager::OnDoubleClick(POINT pt) {
  const int index = RowAt(pt);
  if (index < 0) {
    return;
  }
  const Row row = rows_[static_cast<size_t>(index)];
  if (row.folder) {
    if (Trim(query_).empty()) {
      if (expanded_.count(row.guid) > 0) {
        expanded_.erase(row.guid);
      } else {
        expanded_.insert(row.guid);
      }
      Refresh();
    }
    return;
  }
  OpenRow(row);
}

void PhiBookmarkManager::NewFolder(const std::string& parent_guid) {
  if (!controller_ || !controller_->sidebar_host()) {
    return;
  }
  std::wstring name = PhiStr("common.bookmarkFolder.defaultName");
  if (!PhiPromptText(controller_->shell_hwnd(),
                     PhiStr("app.bookmarkFolderDialog.createTitle"),
                     PhiStr("bookmarkManager.folderName"), &name,
                     /*confirm_label=*/nullptr, kPhiNameRules)) {
    return;
  }
  if (!parent_guid.empty()) {
    expanded_.insert(parent_guid);
  }
  PhiUndoScope undo(controller_->sidebar_host(), controller_->slot().value,
                    "spaceUndo.action.addFolder");
  controller_->sidebar_host()->AddBookmarkFolder(controller_->slot().value,
                                                 parent_guid,
                                                 base::WideToUTF8(name));
  MarkEdited();
  Refresh();
}

void PhiBookmarkManager::EditRow(const Row& row) {
  if (!controller_ || !controller_->sidebar_host()) {
    return;
  }
  std::wstring name = row.title;
  if (PhiPromptText(controller_->shell_hwnd(),
                    PhiStr(row.folder ? "bookmarkManager.renameFolder"
                                      : "bookmarkManager.renameBookmark"),
                    PhiStr(row.folder ? "bookmarkManager.enterANewNameFor2"
                                      : "bookmarkManager.enterANewNameFor"),
                    &name, /*confirm_label=*/nullptr, kPhiNameRules)) {
    PhiUndoScope undo(controller_->sidebar_host(), controller_->slot().value,
                      "spaceUndo.action.renameBookmark");
    controller_->sidebar_host()->RenameStoredRow(row.guid,
                                                 base::WideToUTF8(name));
    MarkEdited();
  }
  Refresh();
}

void PhiBookmarkManager::DeleteSelection() {
  if (!controller_ || !controller_->sidebar_host()) {
    return;
  }
  const std::vector<std::string> guids = SelectedGuids();
  if (guids.empty()) {
    return;
  }
  // The spec: a multi-item or folder deletion confirms; a single leaf goes
  // straight through, as the sidebar already behaves.
  // A selection scrolled out of sight confirms too: Delete never removes
  // something the user cannot see without asking.
  bool needs_confirm = guids.size() > 1;
  for (const Row& row : rows_) {
    if (selected_.count(row.guid) > 0) {
      needs_confirm = needs_confirm || row.folder || !RowVisible(row);
    }
  }
  if (needs_confirm) {
    // The Mac's confirmBookmarkDeletion, in the catalog's words: "Delete
    // N Bookmarks / Folders / Items?" and what goes with them.
    int folders = 0;
    int bookmarks = 0;
    for (const Row& row : rows_) {
      if (selected_.count(row.guid) > 0) {
        ++(row.folder ? folders : bookmarks);
      }
    }
    std::wstring title;
    std::wstring message;
    if (guids.size() == 1 && bookmarks == 1) {
      title = PhiStrN("common.bookmarkDeletion.bookmarksTitle", 1);
      message = PhiStr("bookmarkManager.deleteThisBookmark");
    } else if (bookmarks == 0) {
      title = PhiStrN("common.bookmarkDeletion.foldersTitle", folders);
      message = PhiStrF(
          "common.bookmarkDeletion.foldersMessage",
          {PhiStrN("common.bookmarkDeletion.foldersDescription", folders)});
    } else if (folders == 0) {
      title = PhiStrN("common.bookmarkDeletion.bookmarksTitle", bookmarks);
      message = PhiStrF(
          "common.bookmarkDeletion.bookmarksMessage",
          {PhiStrN("common.bookmarkDeletion.bookmarksDescription", bookmarks)});
    } else {
      title = PhiStrN("common.bookmarkDeletion.itemsTitle", folders + bookmarks);
      message = PhiStrF(
          "common.bookmarkDeletion.mixedItemsMessage",
          {PhiStrN("common.bookmarkDeletion.foldersDescription", folders),
           PhiStrN("common.bookmarkDeletion.bookmarksDescription", bookmarks)});
    }
    message += L" ";
    message += PhiStr("common.bookmarkDeletion.irreversibleWarning");
    if (!PhiConfirm(controller_->shell_hwnd(), title.c_str(), message.c_str(),
                    PhiStr("common.bookmarkDeletion.deleteButton"))) {
      return;
    }
  }
  {
    // One Undo step for the whole delete (PHI-2360).
    PhiUndoScope undo(controller_->sidebar_host(), controller_->slot().value,
                      guids.size() == 1 ? "spaceUndo.action.deleteBookmark"
                                        : "spaceUndo.action.deleteBookmarks");
    for (const std::string& guid : guids) {
      // A folder takes its subtree.
      controller_->sidebar_host()->RemoveStoredRow(guid);
    }
  }
  MarkEdited();
  selected_.clear();
  Refresh();
}

void PhiBookmarkManager::OnContextMenu(POINT pt) {
  const int index = RowAt(pt);
  if (index < 0) {
    return;
  }
  const Row row = rows_[static_cast<size_t>(index)];
  // Right-clicking an unselected row replaces the selection; right-clicking
  // inside the batch keeps it (the spec's rule).
  if (selected_.count(row.guid) == 0) {
    selected_.clear();
    selected_.insert(row.guid);
    anchor_guid_ = row.guid;
    Invalidate();
  }
  const bool batch = selected_.size() > 1;
  const bool split = !row.url_b.empty();

  enum : UINT { kOpen = 1, kCopy, kCopyLeft, kCopyRight, kEdit, kNewNested,
                kDelete, kDuplicate, kCopyLinks };
  // Move / Clone to Space rows: the choice's index past these bases.
  constexpr UINT kMoveSpaceBase = 1000;
  constexpr UINT kCloneSpaceBase = 2000;
  HMENU menu = ::CreatePopupMenu();
  if (!menu) {
    return;
  }
  int batch_folders = 0;
  int batch_bookmarks = 0;
  for (const Row& r : rows_) {
    if (selected_.count(r.guid) > 0) {
      ++(r.folder ? batch_folders : batch_bookmarks);
    }
  }
  std::vector<PhiMenuChoice> spaces;
  std::vector<HBITMAP> space_bitmaps;  // Alive while the menu holds them.
  if (batch) {
    // The Mac's appendMultiSelectionActions: Duplicate and Copy Links when
    // anything opens, the Space transfer (a folder goes with its subtree,
    // PHI-2360), then "Delete N …". The group items are not ported: they
    // need the opened tabs' ids.
    if (batch_bookmarks > 0) {
      ::AppendMenuW(
          menu, MF_STRING, kDuplicate,
          PhiStr("common.tabMultiSelectionContextMenu.duplicateTabsAction"));
      ::AppendMenuW(
          menu, MF_STRING, kCopyLinks,
          PhiStr("common.tabMultiSelectionContextMenu.copyLinksAction"));
    }
    if (controller_) {
      spaces = controller_->BookmarkSpaceChoices();
    }
    if (!spaces.empty()) {
      HMENU move = ::CreatePopupMenu();
      HMENU clone = ::CreatePopupMenu();
      for (size_t i = 0; i < spaces.size(); ++i) {
        ::AppendMenuW(move, MF_STRING, kMoveSpaceBase + i,
                      spaces[i].label.c_str());
        ::AppendMenuW(clone, MF_STRING, kCloneSpaceBase + i,
                      spaces[i].label.c_str());
        // Each row wears its Space's icon, as the shell's menus do; one
        // bitmap serves both rows. No icon, no bitmap. The ink is the
        // label's in the appearance PhiTrackPopupMenu gives this plain menu.
        if (spaces[i].glyph.empty()) {
          continue;
        }
        if (HBITMAP bitmap = PhiSpaceGlyphBitmap(
                spaces[i].glyph, Scaled(16), PhiPopupColorsNow().label)) {
          space_bitmaps.push_back(bitmap);
          PhiSetMenuItemBitmap(move, kMoveSpaceBase + i, bitmap);
          PhiSetMenuItemBitmap(clone, kCloneSpaceBase + i, bitmap);
        }
      }
      ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
      ::AppendMenuW(
          menu, MF_POPUP, reinterpret_cast<UINT_PTR>(move),
          PhiStr("common.tabMultiSelectionContextMenu.moveToSpaceSubmenu"));
      ::AppendMenuW(
          menu, MF_POPUP, reinterpret_cast<UINT_PTR>(clone),
          PhiStr("common.tabMultiSelectionContextMenu.cloneToSpaceSubmenu"));
    }
    if (batch_bookmarks > 0 || !spaces.empty()) {
      ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
  }
  if (!batch) {
    if (!row.folder) {
      ::AppendMenuW(menu, MF_STRING, kOpen,
                    PhiStr("bookmarkManager.open"));
      if (split) {
        ::AppendMenuW(menu, MF_STRING, kCopyLeft,
                      PhiStr("sidebar.bookmarkContextMenu.copyLeftPrimaryUrl"));
        ::AppendMenuW(menu, MF_STRING, kCopyRight,
                      PhiStr("sidebar.bookmarkContextMenu.copyRightSecondaryUrl"));
      } else {
        ::AppendMenuW(menu, MF_STRING, kCopy,
                      PhiStr("history.menu.copyLink"));
      }
    }
    ::AppendMenuW(menu, MF_STRING, kEdit,
                  PhiStr("sidebar.bookmarkContextMenu.editAction"));
    if (row.folder) {
      ::AppendMenuW(menu, MF_STRING, kNewNested,
                    PhiStr("sidebar.bookmarkContextMenu.newNestedFolderAction"));
    }
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  }
  if (batch) {
    const char* family =
        batch_bookmarks == 0
            ? "common.tabMultiSelectionContextMenu.deleteFolders"
        : batch_folders == 0
            ? "common.tabMultiSelectionContextMenu.deleteBookmarks"
            : "common.tabMultiSelectionContextMenu.deleteItems";
    const int count = batch_bookmarks == 0  ? batch_folders
                      : batch_folders == 0 ? batch_bookmarks
                                           : batch_bookmarks + batch_folders;
    ::AppendMenuW(menu, MF_STRING, kDelete, PhiStrN(family, count).c_str());
  } else {
    ::AppendMenuW(menu, MF_STRING, kDelete,
                  PhiStr("common.bookmarkDeletion.deleteButton"));
  }

  POINT screen = pt;
  ::ClientToScreen(hwnd(), &screen);
  const UINT chosen = static_cast<UINT>(PhiTrackPopupMenu(
      menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
      screen.x, screen.y, 0, hwnd(), nullptr));
  ::DestroyMenu(menu);
  for (HBITMAP bitmap : space_bitmaps) {
    ::DeleteObject(bitmap);
  }

  if (chosen >= kMoveSpaceBase && chosen < kCloneSpaceBase + spaces.size() &&
      controller_) {
    const bool clone = chosen >= kCloneSpaceBase;
    const size_t at = chosen - (clone ? kCloneSpaceBase : kMoveSpaceBase);
    if (at < spaces.size()) {
      SidebarMoveRowsToSpace cmd;
      cmd.space_id = spaces[at].id;
      cmd.clone = clone;
      for (const Row& r : rows_) {
        if (selected_.count(r.guid) > 0) {
          cmd.keys.push_back(r.folder ? SidebarKey::Folder(r.guid)
                                      : SidebarKey::Cell(r.guid));
        }
      }
      controller_->ApplySidebarCommand(cmd);
      MarkEdited();
      selected_.clear();
      Refresh();
    }
    return;
  }
  switch (chosen) {
    case kDuplicate:
      // Fresh, unbound tabs (duplicateBookmarks).
      for (const Row& r : rows_) {
        if (selected_.count(r.guid) > 0 && !r.folder && !r.url.empty() &&
            controller_ && controller_->sidebar_host()) {
          controller_->sidebar_host()->RequestOpen(controller_->slot().value,
                                                   r.url);
        }
      }
      break;
    case kCopyLinks: {
      // copyBookmarkLinks: one address per line, panes in order.
      std::wstring text;
      for (const Row& r : rows_) {
        if (selected_.count(r.guid) == 0 || r.folder) {
          continue;
        }
        std::vector<std::string> urls = {r.url, r.url_b};
        for (const Row::Pane& pane : r.more) {
          urls.push_back(pane.url);
        }
        for (const std::string& url : urls) {
          if (!url.empty()) {
            text += (text.empty() ? L"" : L"\n") + base::UTF8ToWide(url);
          }
        }
      }
      if (!text.empty()) {
        CopyToClipboard(hwnd(), text);
      }
      break;
    }
    case kOpen:
      OpenRow(row);
      break;
    case kCopy:
    case kCopyLeft:
      CopyToClipboard(hwnd(), base::UTF8ToWide(row.url));
      break;
    case kCopyRight:
      CopyToClipboard(hwnd(), base::UTF8ToWide(row.url_b));
      break;
    case kEdit:
      EditRow(row);
      break;
    case kNewNested:
      NewFolder(row.guid);
      break;
    case kDelete:
      DeleteSelection();
      break;
    default:
      break;
  }
}

bool PhiBookmarkManager::OnKey(WPARAM key) {
  if (key == VK_DELETE) {
    DeleteSelection();
    return true;
  }
  if (key == 'A' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
    // Select All (the outline's selectAll:): every row the list shows.
    selected_.clear();
    for (const Row& row : rows_) {
      selected_.insert(row.guid);
    }
    if (!rows_.empty()) {
      anchor_guid_ = rows_.front().guid;
    }
    RebuildHits();
    Invalidate();
    return true;
  }
  if (key == VK_ESCAPE && drag_armed_) {
    EndDrag(/*commit=*/false);
    return true;
  }
  if (key == VK_ESCAPE && !selected_.empty()) {
    selected_.clear();  // The outline's deselect; a second Esc goes on.
    RebuildHits();
    Invalidate();
    return true;
  }
  return PhiPanel::OnKey(key);
}

void PhiBookmarkManager::OnMouseDown(int, POINT pt) {
  ::SetFocus(hwnd());
  ClickAt(pt, (::GetKeyState(VK_CONTROL) & 0x8000) != 0,
          (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
}

void PhiBookmarkManager::OnWheel(int delta, POINT) {
  // Scrolling moves the existing rows; the tree (and its favicons) is only
  // re-read when the store or the outline changes.
  const int before = scroll_;
  scroll_ -= delta / 2;
  ClampScroll();
  if (scroll_ == before) {
    return;
  }
  LayoutRows();
  Invalidate();
}

LRESULT PhiBookmarkManager::OnMessage(UINT message,
                                      WPARAM wparam,
                                      LPARAM lparam,
                                      bool* handled) {
  switch (message) {
    case WM_LBUTTONDBLCLK:
      *handled = true;
      OnDoubleClick({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
      return 0;
    case WM_RBUTTONUP:
      *handled = true;
      OnContextMenu({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
      return 0;
    case WM_MOUSEMOVE:
      if (drag_armed_) {
        *handled = true;
        UpdateDrag({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
      }
      break;
    case WM_LBUTTONUP:
      if (drag_armed_) {
        *handled = true;
        EndDrag(/*commit=*/true);
        return 0;
      }
      break;
    case WM_CAPTURECHANGED:
      if (drag_armed_ && reinterpret_cast<HWND>(lparam) != hwnd()) {
        EndDrag(/*commit=*/false);
      }
      break;
    case WM_COMMAND:
      if (HIWORD(wparam) == EN_CHANGE &&
          LOWORD(wparam) == static_cast<WORD>(kSearchId)) {
        const int length = ::GetWindowTextLengthW(search_);
        std::wstring text;
        if (length > 0) {
          text.resize(static_cast<size_t>(length) + 1, L'\0');
          const int copied =
              ::GetWindowTextW(search_, text.data(), length + 1);
          text.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
        }
        query_ = text;
        scroll_ = 0;
        *handled = true;
        Refresh();
        return 0;
      }
      break;
    case WM_CTLCOLOREDIT:
      if (controller_) {
        const PhiPalette colors = QueryPalette();
        ::SetTextColor(reinterpret_cast<HDC>(wparam), colors.label);
        ::SetBkColor(reinterpret_cast<HDC>(wparam), colors.hover_strong);
        if (!field_brush_ || field_brush_color_ != colors.hover_strong) {
          if (field_brush_) {
            ::DeleteObject(field_brush_);
          }
          field_brush_ = ::CreateSolidBrush(colors.hover_strong);
          field_brush_color_ = colors.hover_strong;
        }
        *handled = true;
        return reinterpret_cast<LRESULT>(field_brush_);
      }
      break;
    default:
      break;
  }
  return PhiPanel::OnMessage(message, wparam, lparam, handled);
}

}  // namespace phi_client
