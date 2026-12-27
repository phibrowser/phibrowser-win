// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_search_tabs_panel.h"

#include "client/phi_dwrite.h"

#include <windows.h>

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/json/json_reader.h"
#include "base/memory/raw_ptr_exclusion.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_popover.h"
#include "client/phi_popup_chrome.h"
#include "client/phi_fluent.h"
#include "client/phi_icons.h"
#include "client/phi_reader.h"
#include "client/phi_i18n.h"
#include "client/phi_theme.h"
#include "client/phi_shell_window.h"

namespace phi_client {

namespace {

// Design metrics (DIP), the Mac panel's centered 680pt form.
constexpr int kPanelWidth = 680;
constexpr int kPanelHeight = 520;
constexpr int kFieldHeight = 40;
constexpr int kRowHeight = 36;
constexpr int kHeaderHeight = 26;
constexpr int kPad = 10;
// Section caps: a browse-y handful unfiltered, more once the user types.
constexpr size_t kUnfilteredCap = 6;

// One visible line of the palette: either a section header or an openable
// result.
struct Row {
  enum class Kind {
    kHeader, kGroup, kOpenTab, kPinned, kBookmark, kRecentlyClosed
  };
  Kind kind = Kind::kHeader;
  std::wstring title;
  std::wstring url;     // Dim, after the title.
  std::wstring detail;  // Right-aligned recency text.
  std::wstring group_name;  // Also match members by their group's name.
  std::wstring context;
  // Which of these means something depends on `kind`.
  int64_t tab_id = 0;
  int64_t window_id = 0;
  int64_t session_id = 0;
  bool stored_split = false;
  std::vector<unsigned char> favicon;
  int favicon_width = 0;
  int favicon_height = 0;
  std::string guid;
  std::string group_id;
  std::string url_utf8;
};

std::wstring Lower(const std::wstring& text) {
  std::wstring out = text;
  ::CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
  return out;
}

// Every space-separated token must appear in the row's title or url.
bool Matches(const std::wstring& haystack_lower, const std::wstring& query) {
  size_t start = 0;
  while (start < query.size()) {
    size_t end = query.find(L' ', start);
    if (end == std::wstring::npos) {
      end = query.size();
    }
    if (end > start) {
      const std::wstring token = Lower(query.substr(start, end - start));
      if (haystack_lower.find(token) == std::wstring::npos) {
        return false;
      }
    }
    start = end + 1;
  }
  return true;
}

// The palette keeps its sources, its row model, its Paint() and its EDIT
// child. The window, the placement, the back buffer, hover, dismissal and
// lifetime belong to PhiPopover (lane 3 §6.2).
class Panel : public PhiPopover {
 public:
  Panel(PhiShellWindow* controller, bool all_open)
      : controller_(controller), all_open_(all_open) {}

  ~Panel() override {
    if (field_brush_) {
      ::DeleteObject(field_brush_);
    }
  }

  bool Open() {
    HWND owner = controller_ ? controller_->shell_hwnd() : nullptr;
    if (!owner) {
      return false;
    }
    ClassSpec spec;
    spec.name = L"PhiSearchTabsPanel";
    spec.cursor = nullptr;

    Options options;  // Activating, dismiss on inactive, 500 ms grace.

    // Centred over the shell's upper fifth, then clamped into the work
    // area of the owner's monitor: a shell dragged half off screen (or
    // smaller than the palette) still gets the whole palette on screen.
    RECT owner_rect = {};
    ::GetWindowRect(owner, &owner_rect);
    Placement placement;
    placement.side = PhiPopoverSide::kExplicit;
    placement.clamp = true;
    placement.monitor_from_owner = true;

    SIZE probe = {1, 1};
    if (!CreatePopover(spec, owner, probe, placement, options)) {
      return false;
    }
    // Result rows change under a stationary pointer while filtering.
    EnableTooltips(false);
    instance = this;  // Before Show(): activation churn can destroy us.
    SIZE size = {Scaled(kPanelWidth), Scaled(kPanelHeight)};
    // Never larger than the work area either (the list scrolls).
    MONITORINFO monitor = {sizeof(monitor)};
    if (::GetMonitorInfoW(::MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST),
                          &monitor)) {
      size.cx = std::min<LONG>(size.cx,
                               monitor.rcWork.right - monitor.rcWork.left);
      size.cy = std::min<LONG>(size.cy,
                               monitor.rcWork.bottom - monitor.rcWork.top);
    }
    const LONG x = (owner_rect.left + owner_rect.right) / 2 - size.cx / 2;
    const LONG y =
        owner_rect.top + (owner_rect.bottom - owner_rect.top) / 5;
    placement.anchor = {x, y, x, y};
    Reposition(placement, size);

    FetchSources();
    BuildRows(std::wstring());
    ResizeForRows();
    BuildHits();
    // The search field: a real EDIT so IME/caret/clipboard just work.
    field_ = ::CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT, Scaled(kPad) * 2,
        Scaled(kPad) + (Scaled(kFieldHeight) - Scaled(20)) / 2,
        size.cx - Scaled(kPad) * 4, Scaled(20), hwnd(), nullptr,
        ::GetModuleHandleW(nullptr), nullptr);
    ::SendMessageW(field_, WM_SETFONT,
                   reinterpret_cast<WPARAM>(FieldFont()), TRUE);
    ::SetWindowLongPtrW(field_, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(this));
    // The base WNDPROC is kept PER PANEL, not in a process global the way
    // the two EDIT subclass chains in the tree do it (lane 3 §13): one
    // more subclass on any EDIT would break a shared chain.
    field_base_proc_ = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
        field_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&FieldProc)));
    ::SendMessageW(field_, EM_SETCUEBANNER, TRUE,
                   reinterpret_cast<LPARAM>(PhiStr("searchTabs.searchTabsBookmarks")));
    empty_message_ = ::CreateWindowExW(
        0, L"STATIC", PhiStr("searchTabs.noMatches"),
        WS_CHILD | SS_CENTER, Scaled(kPad), Scaled(120),
        size.cx - Scaled(kPad) * 2, Scaled(24), hwnd(), nullptr,
        ::GetModuleHandleW(nullptr), nullptr);
    empty_hint_ = ::CreateWindowExW(
        0, L"STATIC", PhiStr("searchTabs.escapeHint"),
        WS_CHILD | SS_CENTER, Scaled(kPad), Scaled(150),
        size.cx - Scaled(kPad) * 2, Scaled(24), hwnd(), nullptr,
        ::GetModuleHandleW(nullptr), nullptr);
    clear_ = ::CreateWindowExW(
        0, L"BUTTON", PhiStr("searchTabs.clearSearch"),
        WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
        (size.cx - Scaled(160)) / 2, Scaled(185), Scaled(160), Scaled(32),
        hwnd(), nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ::SetWindowLongPtrW(clear_, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(this));
    clear_base_proc_ = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
        clear_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ClearProc)));
    PhiPopupStyleButton(clear_, PhiPopupButtonRole::kSecondary);
    for (HWND child : {empty_message_, empty_hint_, clear_}) {
      ::SendMessageW(child, WM_SETFONT,
                     reinterpret_cast<WPARAM>(FieldFont()), TRUE);
    }
    Show();
    ::SetFocus(field_);
    return true;
  }

  PhiShellWindow* controller() const { return controller_; }

  static Panel* instance;

 private:
  HFONT FieldFont() { return fonts().Get(15, FW_NORMAL); }
  HFONT RowFont() { return fonts().Get(13, FW_NORMAL); }
  HFONT DimFont() { return fonts().Get(13, FW_NORMAL); }
  HFONT HeaderFont() { return fonts().Get(11, FW_SEMIBOLD); }

  // Reads every source ONCE at open; typing only re-filters.
  void FetchSources() {
    groups_.clear();
    open_tabs_.clear();
    pinned_.clear();
    bookmarks_.clear();
    recently_closed_.clear();
    SidebarHost* host = controller_->sidebar_host();
    phi_framework::PhiFramework* framework = controller_->framework();
    const int64_t browser = controller_->active_browser_id().value;
    std::map<int64_t, std::wstring> group_names;
    std::map<int64_t, std::string> tab_bindings;
    std::map<int64_t, int> window_numbers;
    std::map<int64_t, int> tab_numbers;
    const PhiWindowModel* model = controller_->model();
    const auto* current = model ? model->Get(BrowserId{browser}) : nullptr;
    if (model && current) {
      for (BrowserId id : model->Browsers()) {
        const auto* snapshot = model->Get(id);
        if (!snapshot || snapshot->profile_id != current->profile_id ||
            snapshot->incognito != current->incognito) {
          continue;
        }
        window_numbers[id.value] = static_cast<int>(window_numbers.size()) + 1;
        for (const auto& tab : snapshot->tabs) {
          SidebarTag binding;
          if (ParseTag(tab.tag, &binding)) {
            tab_bindings[tab.id.value] = binding.guid;
          }
          tab_numbers[tab.id.value] = tab.index + 1;
        }
        for (const auto& group : snapshot->groups) {
          if (group.title.empty()) {
            continue;
          }
          const int count = static_cast<int>(std::count_if(
              snapshot->tabs.begin(), snapshot->tabs.end(),
              [&](const auto& tab) { return tab.group_id == group.id; }));
          if (!count) {
            continue;
          }
          Row row;
          row.kind = Row::Kind::kGroup;
          row.title = base::UTF8ToWide(group.title);
          row.detail = PhiStrN("tabs.tabGroup.memberCount", count);
          row.group_id = group.id;
          row.window_id = id.value;
          for (const auto& tab : snapshot->tabs) {
            if (tab.group_id == group.id) {
              group_names[tab.id.value] = row.title;
            }
          }
          groups_.push_back(std::move(row));
        }
      }
    }
    if (framework && browser) {
      std::optional<base::DictValue> data = base::JSONReader::ReadDict(
          framework->SearchTabsDataJson(browser), base::JSON_PARSE_RFC);
      if (data) {
        if (const base::ListValue* tabs = data->FindList("openTabs")) {
          for (const base::Value& v : *tabs) {
            const base::DictValue* d = v.GetIfDict();
            if (!d) {
              continue;
            }
            Row row;
            row.kind = Row::Kind::kOpenTab;
            if (const std::string* s = d->FindString("title")) {
              row.title = base::UTF8ToWide(*s);
            }
            if (const std::string* s = d->FindString("url")) {
              row.url = base::UTF8ToWide(*s);
            }
            if (const std::string* s = d->FindString("lastActiveText")) {
              row.detail = base::UTF8ToWide(*s);
            }
            row.tab_id =
                static_cast<int64_t>(d->FindDouble("tabId").value_or(0));
            row.window_id =
                static_cast<int64_t>(d->FindDouble("windowId").value_or(0));
            const auto group = group_names.find(row.tab_id);
            if (group != group_names.end()) {
              row.group_name = group->second;
            }
            open_tabs_.push_back(std::move(row));
          }
        }
        if (const base::ListValue* closed =
                data->FindList("recentlyClosed")) {
          for (const base::Value& v : *closed) {
            const base::DictValue* d = v.GetIfDict();
            if (!d) {
              continue;
            }
            const std::string* url = d->FindString("url");
            if (url && PhiReaderBridge::IsReaderPageUrl(*url)) {
              continue;  // Ignore Reader surfaces recorded by older builds.
            }
            Row row;
            row.kind = Row::Kind::kRecentlyClosed;
            if (const std::string* s = d->FindString("title")) {
              row.title = base::UTF8ToWide(*s);
            }
            if (const std::string* s = d->FindString("url")) {
              row.url = base::UTF8ToWide(*s);
            }
            if (const std::string* s = d->FindString("lastActiveText")) {
              row.detail = base::UTF8ToWide(*s);
            }
            row.session_id =
                static_cast<int64_t>(d->FindDouble("sessionId").value_or(0));
            recently_closed_.push_back(std::move(row));
          }
        }
      }
    }
    if (host) {
      for (const PhiStoredRowView& pin :
           host->PinnedRows(controller_->slot().value)) {
        Row row;
        row.kind = Row::Kind::kPinned;
        row.title =
            base::UTF8ToWide(!pin.title.empty() ? pin.title : pin.url);
        row.url = base::UTF8ToWide(pin.url);
        row.guid = pin.guid;
        row.url_utf8 = pin.url;
        row.stored_split = !pin.url_b.empty();
        row.favicon = pin.favicon_bgra;
        row.favicon_width = pin.favicon_width;
        row.favicon_height = pin.favicon_height;
        pinned_.push_back(std::move(row));
      }
      // Bookmarks flatten depth-first, folders skipped (the palette opens
      // pages, not folders — the Mac drills folders via a submenu we skip).
      const auto descend = [&](const auto& self,
                               const std::string& parent) -> void {
        for (const PhiStoredRowView& view :
             host->BookmarkRows(controller_->slot().value, parent)) {
          if (view.folder) {
            self(self, view.guid);
            continue;
          }
          if (view.url.empty()) {
            continue;
          }
          Row row;
          row.kind = Row::Kind::kBookmark;
          row.title =
              base::UTF8ToWide(!view.title.empty() ? view.title : view.url);
          row.url = base::UTF8ToWide(view.url);
          row.guid = view.guid;
          row.url_utf8 = view.url;
          row.favicon = view.favicon_bgra;
          row.favicon_width = view.favicon_width;
          row.favicon_height = view.favicon_height;
          bookmarks_.push_back(std::move(row));
        }
      };
      descend(descend, std::string());
    }

    std::set<std::string> pin_guids;
    std::set<std::wstring> pin_urls;
    std::set<std::wstring> bookmark_urls;
    std::set<std::wstring> open_urls;
    for (const Row& pin : pinned_) {
      pin_guids.insert(pin.guid);
      pin_urls.insert(pin.url);
    }
    for (const Row& bookmark : bookmarks_) bookmark_urls.insert(bookmark.url);
    for (const Row& tab : open_tabs_) open_urls.insert(tab.url);
    const auto append = [](std::wstring* target, const std::wstring& value) {
      if (!target->empty()) *target += L" · ";
      *target += value;
    };
    for (Row& tab : open_tabs_) {
      if (!tab.group_name.empty()) {
        append(&tab.context, PhiStrF("searchTabs.groupContext", {tab.group_name}));
      }
      const auto binding = tab_bindings.find(tab.tab_id);
      if (binding != tab_bindings.end() && pin_guids.count(binding->second)) {
        append(&tab.context, PhiStr("sidebar.section.pinned"));
      } else if (pin_urls.count(tab.url)) {
        append(&tab.context, PhiStr("searchTabs.savedPin"));
      }
      if (bookmark_urls.count(tab.url)) {
        append(&tab.context, PhiStr("searchTabs.saved"));
      }
      const auto window = window_numbers.find(tab.window_id);
      const auto index = tab_numbers.find(tab.tab_id);
      if (window != window_numbers.end() && index != tab_numbers.end()) {
        append(&tab.context, PhiStrF("searchTabs.location", {
            PhiFormatNumber(window->second), PhiFormatNumber(index->second)}));
      }
      tab.detail = PhiStr("searchTabs.switchAction");
    }
    for (Row& pin : pinned_) {
      append(&pin.context, PhiStr("sidebar.section.pinned"));
      if (bookmark_urls.count(pin.url)) {
        append(&pin.context, PhiStr("searchTabs.saved"));
      }
      bool bound_here = false;
      if (current) {
        for (const auto& tab : current->tabs) {
          const auto binding = tab_bindings.find(tab.id.value);
          if (binding != tab_bindings.end() && binding->second == pin.guid) {
            bound_here = true;
            break;
          }
        }
      }
      pin.detail = PhiStr(pin.stored_split ? "searchTabs.openOrSwitchAction"
                          : bound_here ? "searchTabs.switchAction"
                                       : "contextMenu.open");
    }
    for (Row& bookmark : bookmarks_) {
      bookmark.context = PhiStr("searchTabs.saved");
      bookmark.detail = PhiStr(open_urls.count(bookmark.url)
                                   ? "searchTabs.openAnotherAction"
                                   : "contextMenu.open");
    }
  }

  void AppendSection(const wchar_t* header, const std::vector<Row>& source,
                     const std::wstring& query, bool uncapped = false) {
    const size_t cap =
        query.empty() && !uncapped ? kUnfilteredCap : source.size();
    const size_t matching = static_cast<size_t>(std::count_if(
        source.begin(), source.end(), [&](const Row& row) {
          return query.empty() || Matches(
              Lower(row.title + L" " + row.url + L" " + row.group_name), query);
        }));
    size_t added = 0;
    for (const Row& row : source) {
      if (added >= cap) {
        break;
      }
      if (!query.empty() &&
          !Matches(Lower(row.title + L" " + row.url + L" " + row.group_name),
                   query)) {
        continue;
      }
      if (added == 0) {
        Row head;
        head.kind = Row::Kind::kHeader;
        head.title = header;
        if (!query.empty()) {
          head.title += L" (" + PhiFormatNumber(matching) + L")";
        }
        rows_.push_back(std::move(head));
      }
      rows_.push_back(row);
      ++added;
    }
  }

  void BuildRows(const std::wstring& query) {
    query_ = query;
    rows_.clear();
    selected_ = -1;
    if (!query.empty()) {
      AppendSection(PhiStr("searchTabs.section.groups"), groups_, query);
    }
    std::vector<Row> ranked = open_tabs_;
    if (query.find(L"://") != std::wstring::npos) {
      const int64_t current = controller_->active_browser_id().value;
      const auto rank = [&](const Row& row) {
        return row.url == query ? (row.window_id == current ? 0 : 1) : 2;
      };
      std::stable_sort(ranked.begin(), ranked.end(), [&](const Row& a, const Row& b) {
        return rank(a) < rank(b);
      });
    }
    AppendSection(PhiStr("searchTabs.section.openTabs"), ranked, query, all_open_);
    AppendSection(PhiStr("searchTabs.section.pinnedTabs"), pinned_, query);
    AppendSection(PhiStr("searchTabs.section.bookmarks"), bookmarks_, query);
    AppendSection(PhiStr("searchTabs.section.recentlyClosed"), recently_closed_, query);
    // Arm the first openable row, the Mac's default selection.
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (rows_[i].kind != Row::Kind::kHeader) {
        selected_ = static_cast<int>(i);
        break;
      }
    }
    scroll_ = 0;
    BuildHits();
  }

  // THE layout pass: one hit per OPENABLE row (headers are painted, never
  // hit). Rebuilt whenever the rows or the scroll offset move.
  void BuildHits() {
    ClearHits();
    if (!alive()) {
      return;
    }
    const RECT list = ListRect();
    int y = list.top - scroll_;
    const int hit_top = list.top + (StickyHeader() >= 0 ? Scaled(kHeaderHeight) : 0);
    for (size_t i = 0; i < rows_.size(); ++i) {
      const int height = rows_[i].kind == Row::Kind::kHeader
                             ? Scaled(kHeaderHeight)
                             : Scaled(kRowHeight);
      if (rows_[i].kind != Row::Kind::kHeader) {
        RECT bounds = {list.left, std::max<LONG>(y, hit_top), list.right,
                       std::min<LONG>(y + height, list.bottom)};
        if (bounds.bottom > bounds.top) {
          const Row& row = rows_[i];
          std::wstring name = row.title;
          if (!row.context.empty()) name += L" · " + row.context;
          if (!row.url.empty()) name += L" · " + row.url;
          if (!row.detail.empty()) name += L" · " + row.detail;
          AddHit(bounds, static_cast<int>(i), name, PhiHitRole::kListItem,
                 static_cast<int>(i) == selected_);
        }
      }
      y += height;
    }
  }

  void Requery() {
    const int len = ::GetWindowTextLengthW(field_);
    std::vector<wchar_t> buffer(static_cast<size_t>(len) + 1, L'\0');
    if (len > 0) {
      ::GetWindowTextW(field_, buffer.data(), len + 1);
    }
    BuildRows(buffer.data());
    const bool empty = len > 0 && rows_.empty();
    const bool became_empty = empty && !empty_visible_;
    empty_visible_ = empty;
    ResizeForRows();
    BuildHits();
    for (HWND child : {empty_message_, empty_hint_, clear_}) {
      ::ShowWindow(child, empty ? SW_SHOWNA : SW_HIDE);
    }
    if (became_empty) {
      ::NotifyWinEvent(EVENT_SYSTEM_ALERT, empty_message_, OBJID_CLIENT,
                       CHILDID_SELF);
    }
    Invalidate();
  }

  RECT ListRect() const {
    RECT rc;
    ::GetClientRect(hwnd(), &rc);
    rc.top += Scaled(kPad) + Scaled(kFieldHeight);
    rc.left += Scaled(kPad);
    rc.right -= Scaled(kPad);
    rc.bottom -= Scaled(kPad);
    return rc;
  }

  // Keep the empty state usable and cap the result list at the existing
  // maximum. Restrict growth to the work area below the current anchor.
  void ResizeForRows() {
    RECT window = {};
    if (!::GetWindowRect(hwnd(), &window)) return;
    const int content = rows_.empty() ? Scaled(230)
        : Scaled(kPad * 2 + kFieldHeight) + RowTop(rows_.size());
    int height = std::min(Scaled(kPanelHeight), content);
    MONITORINFO monitor = {sizeof(monitor)};
    if (::GetMonitorInfoW(::MonitorFromWindow(hwnd(), MONITOR_DEFAULTTONEAREST),
                          &monitor)) {
      height = std::min(height, static_cast<int>(monitor.rcWork.bottom - window.top));
    }
    height = std::max(1, height);
    ::SetWindowPos(hwnd(), nullptr, 0, 0, window.right - window.left, height,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  }

  // The furthest the list scrolls: its last row flush with the bottom.
  int MaxScroll() const {
    const RECT list = ListRect();
    return std::max(0, RowTop(rows_.size()) -
                           static_cast<int>(list.bottom - list.top));
  }

  int RowTop(size_t index) const {
    int y = 0;
    for (size_t i = 0; i < index; ++i) {
      y += rows_[i].kind == Row::Kind::kHeader ? Scaled(kHeaderHeight)
                                               : Scaled(kRowHeight);
    }
    return y;
  }

  int RowAtY(int client_y) const {
    const RECT list = ListRect();
    if (StickyHeader() >= 0 && client_y < list.top + Scaled(kHeaderHeight)) {
      return -1;
    }
    int y = list.top - scroll_;
    for (size_t i = 0; i < rows_.size(); ++i) {
      const int h = rows_[i].kind == Row::Kind::kHeader
                        ? Scaled(kHeaderHeight)
                        : Scaled(kRowHeight);
      if (client_y >= y && client_y < y + h) {
        return rows_[i].kind == Row::Kind::kHeader ? -1
                                                   : static_cast<int>(i);
      }
      y += h;
    }
    return -1;
  }

  int StickyHeader() const {
    int header = -1;
    int top = 0;
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (top >= scroll_) break;
      if (rows_[i].kind == Row::Kind::kHeader) header = static_cast<int>(i);
      top += rows_[i].kind == Row::Kind::kHeader ? Scaled(kHeaderHeight)
                                                 : Scaled(kRowHeight);
    }
    return header;
  }

  void MoveSelection(int direction) {
    if (rows_.empty()) {
      return;
    }
    int i = selected_;
    const int count = static_cast<int>(rows_.size());
    for (int step = 0; step < count; ++step) {
      i += direction;
      if (i < 0) {
        i = count - 1;
      } else if (i >= count) {
        i = 0;
      }
      if (rows_[static_cast<size_t>(i)].kind != Row::Kind::kHeader) {
        selected_ = i;
        EnsureVisible(static_cast<size_t>(i));
        BuildHits();
        Invalidate();
        return;
      }
    }
  }

  void EnsureVisible(size_t index) {
    const RECT list = ListRect();
    const int view = list.bottom - list.top;
    const int top = RowTop(index);
    const int bottom = top + Scaled(kRowHeight);
    const int pinned = StickyHeader() >= 0 ? Scaled(kHeaderHeight) : 0;
    if (top - scroll_ < pinned) {
      scroll_ = std::max(0, top - pinned);
    } else if (bottom - scroll_ > view) {
      scroll_ = bottom - view;
    }
  }

  void Commit() {
    if (selected_ < 0 ||
        selected_ >= static_cast<int>(rows_.size())) {
      return;
    }
    const Row row = rows_[static_cast<size_t>(selected_)];
    PhiShellWindow* controller = controller_;
    // First — the action may refocus other windows. Everything below runs
    // on locals: `this` is gone once the window is.
    Destroy();
    SidebarHost* sidebar_host = controller->sidebar_host();
    WindowHost* window_host = controller->window_host();
    phi_framework::PhiFramework* framework = controller->framework();
    const int64_t browser = controller->active_browser_id().value;
    switch (row.kind) {
      case Row::Kind::kGroup:
        if (framework && framework->SetTabGroupCollapsed(
                             row.window_id, row.group_id.c_str(), false) &&
            window_host) {
          window_host->FocusWindowForBrowser(row.window_id);
        }
        break;
      case Row::Kind::kOpenTab:
        if (framework && framework->ActivateSearchTab(row.tab_id) &&
            window_host) {
          // The tab may live in another window (or a hidden Space) — the
          // client surfaces the right shell.
          window_host->FocusWindowForBrowser(row.window_id);
        }
        break;
      case Row::Kind::kPinned:
        controller->OpenOrFocusPinned(row.guid, row.url_utf8);
        break;
      case Row::Kind::kBookmark:
        if (sidebar_host) {
          sidebar_host->RequestOpen(controller->slot().value, row.url_utf8);
        }
        break;
      case Row::Kind::kRecentlyClosed:
        if (framework && browser) {
          framework->OpenRecentlyClosedEntry(browser, row.session_id);
        }
        break;
      case Row::Kind::kHeader:
        break;
    }
  }

  void PaintPanel(HDC dc) {
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    const PhiPalette& palette = PhiWindow::palette();
    HBRUSH bg = ::CreateSolidBrush(palette.card);
    ::FillRect(dc, &rc, bg);
    ::DeleteObject(bg);
    HPEN pen = ::CreatePen(PS_SOLID, 1, palette.border);
    HGDIOBJ old_pen = ::SelectObject(dc, pen);
    HGDIOBJ old_brush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
    if (!dwm_rounded()) {
      ::Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
    }
    // A hairline under the search field.
    ::MoveToEx(dc, rc.left,
               rc.top + Scaled(kPad) + Scaled(kFieldHeight) - Scaled(4),
               nullptr);
    ::LineTo(dc, rc.right,
             rc.top + Scaled(kPad) + Scaled(kFieldHeight) - Scaled(4));
    ::SelectObject(dc, old_brush);
    ::SelectObject(dc, old_pen);
    ::DeleteObject(pen);

    ::SetBkMode(dc, TRANSPARENT);
    const RECT list = ListRect();
    ::IntersectClipRect(dc, list.left, list.top, list.right, list.bottom);
    int y = list.top - scroll_;
    for (size_t i = 0; i < rows_.size(); ++i) {
      const Row& row = rows_[i];
      if (row.kind == Row::Kind::kHeader) {
        RECT r = {list.left + Scaled(6), y, list.right - Scaled(6),
                  y + Scaled(kHeaderHeight)};
        ::SelectObject(dc, HeaderFont());
        ::SetTextColor(dc, palette.label_dim);
        ::DrawTextW(dc, row.title.c_str(), -1, &r,
                    DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
        y += Scaled(kHeaderHeight);
        continue;
      }
      RECT r = {list.left, y, list.right, y + Scaled(kRowHeight)};
      if (static_cast<int>(i) == selected_) {
        PhiFillRoundRectAA(dc, r, Scaled(6), palette.hover_strong);
      }
      const int icon_size = Scaled(16);
      const int icon_top = (r.top + r.bottom - icon_size) / 2;
      const RECT icon = {r.left + Scaled(10), icon_top,
                         r.left + Scaled(10) + icon_size,
                         icon_top + icon_size};
      bool drew_favicon = false;
      if (row.favicon_width > 0 && row.favicon_height > 0 &&
          row.favicon.size() == static_cast<size_t>(row.favicon_width) *
                                    static_cast<size_t>(row.favicon_height) * 4) {
        drew_favicon = PhiDrawBgra(
            dc, PhiFaviconDrawRect(icon, row.favicon_width, row.favicon_height),
            row.favicon.data(), row.favicon_width, row.favicon_height);
      }
      if (row.kind == Row::Kind::kOpenTab && row.window_id && row.tab_id) {
        if (auto* framework = controller_->framework()) {
          int width = 0, height = 0;
          const unsigned char* pixels = framework->TabFaviconBgraById(
              row.window_id, row.tab_id, &width, &height);
          if (pixels && width > 0 && height > 0) {
            drew_favicon = PhiDrawBgra(dc, PhiFaviconDrawRect(icon, width, height),
                                       pixels, width, height);
          }
        }
      }
      if (!drew_favicon) {
        const wchar_t* glyph = row.kind == Row::Kind::kPinned ? fluent::kPin
            : row.kind == Row::Kind::kBookmark ? fluent::kFavoriteStar
            : row.kind == Row::Kind::kRecentlyClosed ? fluent::kHistory
            : row.kind == Row::Kind::kGroup ? fluent::kTabs : fluent::kGlobe;
        PhiDrawIconGlyph(dc, icon, glyph, icon_size, palette.label_dim);
      }
      // Action or recency right-aligned; title and context precede the URL.
      RECT detail_rc = {r.right - Scaled(175), r.top, r.right - Scaled(10),
                        r.bottom};
      if (!row.detail.empty()) {
        ::SelectObject(dc, DimFont());
        ::SetTextColor(dc, palette.label_tertiary);
        ::DrawTextW(dc, row.detail.c_str(), -1, &detail_rc,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      }
      RECT text_rc = {icon.right + Scaled(8), r.top,
                      detail_rc.left - Scaled(8), r.bottom};
      ::SelectObject(dc, RowFont());
      ::SetTextColor(dc, palette.label);
      const std::wstring display_title = row.context.empty()
          ? row.title : row.title + L" · " + row.context;
      RECT measure = text_rc;
      ::DrawTextW(dc, display_title.c_str(), -1, &measure,
                  DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
      RECT title_rc = text_rc;
      title_rc.right = std::min(
          text_rc.right,
          static_cast<LONG>(text_rc.left + (measure.right - measure.left)));
      std::vector<PhiTextRange> matches;
      const std::wstring lower_title = Lower(row.title);
      for (size_t start = 0; start < query_.size();) {
        size_t end = query_.find(L' ', start);
        if (end == std::wstring::npos) end = query_.size();
        if (end > start) {
          const std::wstring token = Lower(query_.substr(start, end - start));
          size_t pos = 0;
          while ((pos = lower_title.find(token, pos)) != std::wstring::npos) {
            matches.push_back({pos, token.size()});
            pos += token.size();
          }
        }
        start = end + 1;
      }
      // A repeated or overlapping token should tint each character only once.
      std::sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) {
        return a.start < b.start;
      });
      std::vector<PhiTextRange> merged;
      for (const auto& match : matches) {
        if (!merged.empty() && match.start <= merged.back().start + merged.back().length) {
          auto& last = merged.back();
          last.length = std::max(last.start + last.length,
                                 match.start + match.length) - last.start;
        } else {
          merged.push_back(match);
        }
      }
      if (matches.empty() || !PhiDrawHighlightedText(dc, title_rc, display_title,
                                                       merged, palette.label,
                                                       palette.accent)) {
        ::DrawTextW(dc, display_title.c_str(), -1, &title_rc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
      }
      if (!row.url.empty() && title_rc.right + Scaled(16) < text_rc.right) {
        RECT url_rc = {title_rc.right + Scaled(8), r.top, text_rc.right,
                       r.bottom};
        ::SetTextColor(dc, palette.label_dim);
        const std::wstring dim = L"— " + row.url;
        ::DrawTextW(dc, dim.c_str(), -1, &url_rc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
      }
      y += Scaled(kRowHeight);
    }
    const int sticky = StickyHeader();
    if (sticky >= 0) {
      RECT header = {list.left, list.top, list.right, list.top + Scaled(kHeaderHeight)};
      HBRUSH background = ::CreateSolidBrush(palette.card);
      ::FillRect(dc, &header, background);
      ::DeleteObject(background);
      header.left += Scaled(6);
      ::SelectObject(dc, HeaderFont());
      ::SetTextColor(dc, palette.label_dim);
      ::DrawTextW(dc, rows_[static_cast<size_t>(sticky)].title.c_str(), -1,
                  &header, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    }
    const int max_scroll = MaxScroll();
    if (max_scroll > 0) {
      const int track = list.bottom - list.top;
      const int thumb = std::max(Scaled(20), track * track / (track + max_scroll));
      const int top = list.top + (track - thumb) * scroll_ / max_scroll;
      RECT bar = {list.right - Scaled(5), top, list.right - Scaled(1), top + thumb};
      PhiFillRoundRectAA(dc, bar, Scaled(2), palette.label_dim);
    }
    ::SelectClipRgn(dc, nullptr);
  }

  static LRESULT CALLBACK FieldProc(HWND hwnd, UINT msg, WPARAM wparam,
                                    LPARAM lparam) {
    Panel* self = reinterpret_cast<Panel*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
      case WM_KEYDOWN:
        if (!self) {
          break;
        }
        if (wparam == VK_TAB && self->empty_visible_) {
          ::SendMessageW(self->clear_, WM_CHANGEUISTATE,
                         MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
          ::SetFocus(self->clear_);
          return 0;
        }
        if (wparam == VK_DOWN || wparam == VK_UP) {
          self->MoveSelection(wparam == VK_DOWN ? 1 : -1);
          return 0;
        }
        if (wparam == VK_RETURN) {
          self->Commit();  // Destroys the panel.
          return 0;
        }
        if (wparam == VK_ESCAPE) {
          self->Destroy();
          return 0;
        }
        break;
      case WM_CHAR:
        if (wparam == VK_RETURN || wparam == VK_ESCAPE || wparam == VK_TAB) {
          return 0;  // Handled above; the EDIT would only beep.
        }
        break;
    }
    if (!self || !self->field_base_proc_) {
      return ::DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return ::CallWindowProcW(self->field_base_proc_, hwnd, msg, wparam,
                             lparam);
  }

  static LRESULT CALLBACK ClearProc(HWND hwnd, UINT msg, WPARAM wparam,
                                    LPARAM lparam) {
    Panel* self =
        reinterpret_cast<Panel*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && msg == WM_KEYDOWN && wparam == VK_ESCAPE) {
      self->Destroy();
      return 0;
    }
    if (self && msg == WM_KEYDOWN && wparam == VK_TAB) {
      ::SetFocus(self->field_);
      return 0;
    }
    if (self && msg == WM_KEYDOWN && wparam == VK_RETURN) {
      ::SendMessageW(hwnd, BM_CLICK, 0, 0);
      return 0;
    }
    if (msg == WM_CHAR &&
        (wparam == VK_ESCAPE || wparam == VK_TAB || wparam == VK_RETURN)) {
      return 0;
    }
    return self && self->clear_base_proc_
               ? ::CallWindowProcW(self->clear_base_proc_, hwnd, msg, wparam,
                                   lparam)
               : ::DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  // The EDIT is a real child control, so WM_COMMAND / WM_CTLCOLOREDIT
  // still come through the parent proc; everything else the panel used to
  // hand-roll (paint framing, hover, dismissal, Escape) is the base's.
  LRESULT OnMessage(UINT message, WPARAM w, LPARAM l,
                    bool* handled) override {
    switch (message) {
      case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        if (item && item->hwndItem == clear_ &&
            PhiPopupDrawButton(*item, PhiPopupColorsNow(), FieldFont())) {
          *handled = true;
          return TRUE;
        }
        break;
      }
      case WM_COMMAND:
        if (reinterpret_cast<HWND>(l) == field_ && HIWORD(w) == EN_CHANGE) {
          *handled = true;
          Requery();
          return 0;
        }
        if (reinterpret_cast<HWND>(l) == clear_ && HIWORD(w) == BN_CLICKED) {
          *handled = true;
          ::SetWindowTextW(field_, L"");
          ::SetFocus(field_);
          return 0;
        }
        break;
      case WM_CTLCOLORSTATIC: {
        *handled = true;
        const PhiPalette& colors = palette();
        HDC dc = reinterpret_cast<HDC>(w);
        ::SetTextColor(dc, colors.label);
        ::SetBkColor(dc, colors.card);
        if (!field_brush_ || field_brush_color_ != colors.card) {
          if (field_brush_) {
            ::DeleteObject(field_brush_);
          }
          field_brush_ = ::CreateSolidBrush(colors.card);
          field_brush_color_ = colors.card;
        }
        return reinterpret_cast<LRESULT>(field_brush_);
      }
      case WM_CTLCOLOREDIT: {
        *handled = true;
        const PhiPalette& colors = palette();
        HDC edit_dc = reinterpret_cast<HDC>(w);
        ::SetTextColor(edit_dc, colors.label);
        ::SetBkColor(edit_dc, colors.card);
        // The brush is cached BY COLOUR: the old code created it once and
        // never compared it again, so a theme switch left the field
        // painted in the previous palette (lane 3 §3.5, the one wrong copy
        // of the four "cached brush by colour" idioms).
        if (!field_brush_ || field_brush_color_ != colors.card) {
          if (field_brush_) {
            ::DeleteObject(field_brush_);
          }
          field_brush_ = ::CreateSolidBrush(colors.card);
          field_brush_color_ = colors.card;
        }
        return reinterpret_cast<LRESULT>(field_brush_);
      }
      default:
        break;
    }
    return PhiPopover::OnMessage(message, w, l, handled);
  }

  PhiPalette QueryPalette() const override {
    return controller_->CurrentPalette();
  }

  void Paint(HDC dc, const RECT&) override { PaintPanel(dc); }

  void OnHover(int hit, int) override {
    if (hit < 0) {
      return;  // A header or the gutter keeps the current selection.
    }
    const int row = hits_[static_cast<size_t>(hit)].key;
    if (row != selected_) {
      selected_ = row;
      Invalidate();
    }
  }

  void OnMouseDown(int hit, POINT) override {
    if (hit < 0) {
      return;
    }
    selected_ = hits_[static_cast<size_t>(hit)].key;
    Commit();  // Destroys the panel.
  }

  void OnWheel(int delta, POINT) override {
    scroll_ = std::clamp(scroll_ - delta / 2, 0, MaxScroll());
    BuildHits();
    Invalidate();
  }

  void OnDpiChanged(UINT) override {
    SIZE size = {Scaled(kPanelWidth), Scaled(kPanelHeight)};
    ::SetWindowPos(hwnd(), nullptr, 0, 0, size.cx, size.cy,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (field_) {
      // fonts() dropped every HFONT; the EDIT is holding a dead handle.
      ::SendMessageW(field_, WM_SETFONT,
                     reinterpret_cast<WPARAM>(FieldFont()), TRUE);
      ::SetWindowPos(field_, nullptr, Scaled(kPad) * 2,
                     Scaled(kPad) + (Scaled(kFieldHeight) - Scaled(20)) / 2,
                     size.cx - Scaled(kPad) * 4, Scaled(20),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (empty_message_) {
      ::SetWindowPos(empty_message_, nullptr, Scaled(kPad), Scaled(120),
                     size.cx - Scaled(kPad) * 2, Scaled(24), SWP_NOZORDER | SWP_NOACTIVATE);
      ::SetWindowPos(empty_hint_, nullptr, Scaled(kPad), Scaled(150),
                     size.cx - Scaled(kPad) * 2, Scaled(24), SWP_NOZORDER | SWP_NOACTIVATE);
      ::SetWindowPos(clear_, nullptr, (size.cx - Scaled(160)) / 2, Scaled(185),
                     Scaled(160), Scaled(32), SWP_NOZORDER | SWP_NOACTIVATE);
      for (HWND child : {empty_message_, empty_hint_, clear_})
        ::SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(FieldFont()), TRUE);
    }
    ResizeForRows();
    BuildHits();
  }

  void OnNcDestroy() override {
    if (instance == this) {
      instance = nullptr;
    }
  }

  // The controller owns the shell that owns this popup.
  RAW_PTR_EXCLUSION PhiShellWindow* const controller_;
  const bool all_open_;
  HWND field_ = nullptr;
  HWND empty_message_ = nullptr;
  HWND empty_hint_ = nullptr;
  HWND clear_ = nullptr;
  bool empty_visible_ = false;
  WNDPROC field_base_proc_ = nullptr;
  WNDPROC clear_base_proc_ = nullptr;
  HBRUSH field_brush_ = nullptr;
  COLORREF field_brush_color_ = 0;
  std::vector<Row> open_tabs_;
  std::vector<Row> groups_;
  std::vector<Row> pinned_;
  std::vector<Row> bookmarks_;
  std::vector<Row> recently_closed_;
  std::vector<Row> rows_;
  std::wstring query_;
  int selected_ = -1;
  int scroll_ = 0;
};

Panel* Panel::instance = nullptr;

}  // namespace

// static
void PhiSearchTabsPanel::Toggle(PhiShellWindow* controller, bool all_open) {
  if (Panel::instance) {
    Panel::instance->Dismiss();
    return;
  }
  if (!controller) {
    return;
  }
  Panel* panel = new Panel(controller, all_open);
  panel->DeleteWhenDestroyed();
  if (!panel->Open()) {
    delete panel;
  }
}

// static
void PhiSearchTabsPanel::CloseIfBoundTo(const PhiShellWindow* controller) {
  if (Panel::instance && Panel::instance->controller() == controller) {
    // WM_NCDESTROY clears the singleton and deletes the panel.
    Panel::instance->Dismiss();
  }
}

}  // namespace phi_client
