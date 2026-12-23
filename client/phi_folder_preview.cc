// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_folder_preview.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <commctrl.h>

#include "base/strings/utf_string_conversions.h"
#include "client/phi_dwrite.h"
#include "client/phi_fluent.h"
#include "client/phi_i18n.h"
#include "client/phi_icons.h"
#include "client/phi_popover.h"
#include "client/phi_shell_window.h"
#include "client/phi_sidebar_view.h"
#include "client/phi_theme.h"
#include "client/phi_word_edit.h"

namespace phi_client {

namespace {

// Geometry of the panel in DIP (the Mac's BookmarkFolderPreviewLayout). The
// width is fixed; the height is the search header plus up to five rows, so
// fewer results shrink it and more scroll inside it.
constexpr int kWidth = 280;
constexpr int kHeaderHeight = 48;
constexpr int kSeparatorHeight = 1;
constexpr int kRowHeight = 44;
constexpr int kMaxVisibleRows = 5;
constexpr int kListInset = 4;  // Above the first row and below the last.
constexpr int kRowInset = 4;   // The highlight's horizontal inset.
constexpr int kRowCorner = 6;
constexpr int kIconLeading = 12;  // The search glyph and the favicons.
constexpr int kIconSize = 16;
constexpr int kTextLeading = 36;  // The search text and the row titles.
constexpr int kTextTrailing = 12;
constexpr int kLastOpenedSpacing = 2;
constexpr int kEmptyHeight = 40;
constexpr int kAnchorGap = 4;
constexpr int kScreenMargin = 4;
constexpr int kTitleText = 13;
constexpr int kLastOpenedText = 11;
// Top edge to the first row's centre: the panel opens with that row level
// with the hovered folder row.
constexpr int kFirstRowCenter =
    kHeaderHeight + kSeparatorHeight + kListInset + kRowHeight / 2;

constexpr UINT kShowDelayMs = 400;
constexpr ULONGLONG kExitGraceMs = 300;
constexpr UINT kPointerCheckMs = 100;
// Missing favicons are asked again a few times: the history cache loads
// them asynchronously after a miss.
constexpr int kFaviconRetries = 5;

int ListHeight(int results) {
  if (results <= 0) {
    return kEmptyHeight;
  }
  return std::min(results, kMaxVisibleRows) * kRowHeight + kListInset * 2;
}

int ContentHeight(int results) {
  return kHeaderHeight + kSeparatorHeight + ListHeight(results);
}

std::wstring Lower(std::wstring text) {
  if (!text.empty()) {
    ::CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
  }
  return text;
}

std::wstring Trimmed(const std::wstring& text) {
  const size_t first = text.find_first_not_of(L" \t\r\n　");
  if (first == std::wstring::npos) {
    return std::wstring();
  }
  const size_t last = text.find_last_not_of(L" \t\r\n　");
  return text.substr(first, last - first + 1);
}

// The address's host ("example.com" of "https://user@example.com:8080/a"),
// or empty when it has none (a data: or about: address).
std::string HostOf(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) {
    return std::string();
  }
  size_t start = scheme + 3;
  const size_t end = url.find_first_of("/?#", start);
  std::string authority =
      url.substr(start, end == std::string::npos ? std::string::npos
                                                 : end - start);
  if (const size_t at = authority.rfind('@'); at != std::string::npos) {
    authority = authority.substr(at + 1);
  }
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    return close == std::string::npos ? authority
                                      : authority.substr(0, close + 1);
  }
  if (const size_t colon = authority.find(':'); colon != std::string::npos) {
    authority = authority.substr(0, colon);
  }
  return authority;
}

// The row label: the page title, or the host when the title is missing or
// only repeats the address (the Mac's displayTitle).
std::wstring DisplayTitle(const std::wstring& title, const std::string& url) {
  if (!title.empty() && title != base::UTF8ToWide(url)) {
    return title;
  }
  const std::string host = HostOf(url);
  if (!host.empty()) {
    return base::UTF8ToWide(host);
  }
  return title.empty() ? base::UTF8ToWide(url) : title;
}

// The query (trimmed; empty matches everything) in the title or the address,
// case-insensitively (the Mac's localizedStandardContains).
bool Matches(const std::wstring& title,
             const std::string& url,
             const std::wstring& query) {
  const std::wstring q = Lower(Trimmed(query));
  if (q.empty()) {
    return true;
  }
  return Lower(title).find(q) != std::wstring::npos ||
         Lower(base::UTF8ToWide(url)).find(q) != std::wstring::npos;
}

ULONGLONG FileTimeTicks(const FILETIME& ft) {
  return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// Unix ms -> the local calendar day's midnight, as FILETIME ticks.
bool LocalMidnightTicks(int64_t unix_ms, ULONGLONG* out) {
  constexpr ULONGLONG kEpochTicks = 116444736000000000ULL;
  const ULONGLONG ticks =
      static_cast<ULONGLONG>(std::max<int64_t>(unix_ms, 0)) * 10000ULL +
      kEpochTicks;
  FILETIME utc = {static_cast<DWORD>(ticks & 0xFFFFFFFF),
                  static_cast<DWORD>(ticks >> 32)};
  FILETIME local = {};
  SYSTEMTIME st = {};
  if (!::FileTimeToLocalFileTime(&utc, &local) ||
      !::FileTimeToSystemTime(&local, &st)) {
    return false;
  }
  st.wHour = st.wMinute = st.wSecond = st.wMilliseconds = 0;
  FILETIME midnight = {};
  if (!::SystemTimeToFileTime(&st, &midnight)) {
    return false;
  }
  *out = FileTimeTicks(midnight);
  return true;
}

// The Mac's BookmarkFolderPreviewLastOpened: minutes within the hour, hours
// within the same day, then "Yesterday" and whole calendar days.
std::wstring LastOpenedText(int64_t seen_ms, int64_t now_ms) {
  const int64_t elapsed_s = std::max<int64_t>(0, (now_ms - seen_ms) / 1000);
  ULONGLONG seen_day = 0, today = 0;
  const bool days_known = LocalMidnightTicks(seen_ms, &seen_day) &&
                          LocalMidnightTicks(now_ms, &today);
  if (elapsed_s < 3600) {
    return PhiStrF("sidebar.folderPreview.lastOpened.minutes",
                   {PhiFormatNumber(std::max<int64_t>(1, elapsed_s / 60))});
  }
  if (!days_known || seen_day >= today) {
    return PhiStrN("sidebar.folderPreview.lastOpened.hours", elapsed_s / 3600);
  }
  constexpr ULONGLONG kDayTicks = 864000000000ULL;
  // Rounded: a daylight-saving change makes one day 23 or 25 hours long.
  const long long days =
      static_cast<long long>((today - seen_day + kDayTicks / 2) / kDayTicks);
  if (days <= 1) {
    return PhiStr("sidebar.folderPreview.lastOpened.yesterday");
  }
  return PhiStrN("sidebar.folderPreview.lastOpened.days", days);
}

int64_t NowUnixMs() {
  FILETIME ft = {};
  ::GetSystemTimeAsFileTime(&ft);
  return static_cast<int64_t>((FileTimeTicks(ft) - 116444736000000000ULL) /
                              10000ULL);
}

// One page row: a single bookmark, or one pane of a split bookmark.
struct Item {
  size_t row = 0;  // Into Panel::rows_, the bookmark it opens.
  int pane = 0;
  std::wstring title;      // Display title.
  std::wstring raw_title;  // What the search matches, with the address.
  std::string url;
  std::wstring last_opened;  // Empty when the bookmark was never opened.
  std::vector<unsigned char> favicon;
  int favicon_width = 0;
  int favicon_height = 0;
};

std::map<UINT_PTR, PhiFolderPreview*>& ShowTimers() {
  static std::map<UINT_PTR, PhiFolderPreview*> timers;
  return timers;
}

}  // namespace

// ---------------------------------------------------------------------------
// The panel: its rows, its Paint(), its search EDIT and its pointer watch.
// Placement, dismissal on deactivation and Escape are PhiPopover's.
class PhiFolderPreview::Panel : public PhiPopover {
 public:
  Panel(PhiFolderPreview* owner, PhiFolderPreviewHost* host)
      : owner_(owner), host_(host) {}

  ~Panel() override {
    if (field_brush_) {
      ::DeleteObject(field_brush_);
    }
  }

  // Lists the source, places the panel beside `anchor` and shows it with
  // the keyboard in its search field. False (nothing shown) when the
  // source has no pages.
  bool Open(const PhiFolderPreviewSource& source, const RECT& anchor) {
    source_ = source;
    anchor_ = anchor;
    Collect(source.space_root ? std::string() : source.guid);
    if (items_.empty()) {
      return false;
    }
    results_.resize(items_.size());
    for (size_t i = 0; i < items_.size(); ++i) {
      results_[i] = i;
    }
    const HWND owner = host_->FolderPreviewOwner();
    ClassSpec spec;
    spec.name = L"PhiFolderPreview";
    Options options;
    options.show_without_activation = true;  // Hover leaves focus alone.
    options.pop_in = false;  // The Mac shows it at once (no animation).
    Placement placement;
    placement.side = PhiPopoverSide::kExplicit;
    placement.clamp = false;
    placement.anchor = {anchor.left, anchor.top, anchor.left, anchor.top};
    if (!CreatePopover(spec, owner, SIZE{1, 1}, placement, options)) {
      return false;
    }
    // Row names are for UI Automation; the Mac shows no tooltips here.
    EnableTooltips(false);
    SetPalette(host_->FolderPreviewPalette());
    MoveTo(InitialFrame());
    CreateField();
    BuildHits();
    pointer_timer_ = NewTimer();
    pointer_timer_.Start(kPointerCheckMs);
    Show();
    return true;
  }

  const PhiFolderPreviewSource& source() const { return source_; }

 private:
  // --- Model ---------------------------------------------------------------
  void Collect(const std::string& parent) {
    const auto descend = [&](const auto& self,
                             const std::string& guid) -> void {
      for (PhiStoredRowView& view : host_->FolderPreviewChildren(guid)) {
        if (view.folder) {
          self(self, view.guid);
          continue;
        }
        rows_.push_back(std::move(view));
        const size_t index = rows_.size() - 1;
        const PhiStoredRowView& row = rows_.back();
        const std::wstring last_opened =
            row.last_seen_ms > 0 ? LastOpenedText(row.last_seen_ms, now_ms_)
                                 : std::wstring();
        const auto add = [&](int pane, const std::string& title,
                             const std::string& url,
                             const std::vector<unsigned char>& favicon,
                             int width, int height) {
          Item item;
          item.row = index;
          item.pane = pane;
          item.raw_title = base::UTF8ToWide(title);
          item.title = DisplayTitle(item.raw_title, url);
          item.url = url;
          item.last_opened = last_opened;
          if (width > 0 && height > 0 &&
              favicon.size() == static_cast<size_t>(width) * height * 4) {
            item.favicon = favicon;
            item.favicon_width = width;
            item.favicon_height = height;
          }
          items_.push_back(std::move(item));
        };
        if (row.url_b.empty()) {
          if (!row.url.empty()) {
            add(0, row.title, row.url, row.favicon_bgra, row.favicon_width,
                row.favicon_height);
          }
          continue;
        }
        // A split bookmark: one row per pane, each opening the whole split.
        add(0, row.title, row.url, row.favicon_bgra, row.favicon_width,
            row.favicon_height);
        add(1, row.title_b, row.url_b, row.favicon_b_bgra, row.favicon_b_width,
            row.favicon_b_height);
        for (size_t i = 0; i < row.more.size(); ++i) {
          const PhiStoredRowView::ExtraPane& extra = row.more[i];
          add(static_cast<int>(i) + 2, extra.title, extra.url,
              extra.favicon_bgra, extra.favicon_width, extra.favicon_height);
        }
      }
    };
    descend(descend, parent);
    FillFavicons();
  }

  // Pages with no stored icon take the history cache's.
  void FillFavicons() {
    bool missing = false;
    for (Item& item : items_) {
      if (!item.favicon.empty() || item.url.empty()) {
        continue;
      }
      if (!host_->FolderPreviewFavicon(item.url, &item.favicon,
                                       &item.favicon_width,
                                       &item.favicon_height)) {
        item.favicon.clear();
        missing = true;
      }
    }
    favicons_pending_ = missing;
  }

  std::wstring Query() const {
    if (!field_) {
      return std::wstring();
    }
    const int len = ::GetWindowTextLengthW(field_);
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    if (len > 0) {
      ::GetWindowTextW(field_, text.data(), len + 1);
    }
    text.resize(static_cast<size_t>(len));
    return text;
  }

  bool HasQuery() const { return !Trimmed(Query()).empty(); }

  void ApplyQuery() {
    const std::wstring query = Query();
    results_.clear();
    for (size_t i = 0; i < items_.size(); ++i) {
      if (Matches(items_[i].raw_title, items_[i].url, query)) {
        results_.push_back(i);
      }
    }
    // Typing highlights the first match, so Enter opens it.
    highlighted_ = !Trimmed(query).empty() && !results_.empty() ? 0 : -1;
    scroll_ = 0;
    Resize();
    BuildHits();
    Invalidate();
  }

  // --- Geometry ------------------------------------------------------------
  RECT WorkArea() const {
    MONITORINFO info = {sizeof(info)};
    const RECT anchor = anchor_;
    if (::GetMonitorInfoW(::MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST),
                          &info)) {
      return info.rcWork;
    }
    return {0, 0, ::GetSystemMetrics(SM_CXSCREEN),
            ::GetSystemMetrics(SM_CYSCREEN)};
  }

  int PanelHeight() const {
    return Scaled(ContentHeight(static_cast<int>(results_.size())));
  }

  // Beside the row's pill on the side facing the page (a left sidebar opens
  // it to the right), with its first row level with the hovered row, kept
  // on screen: flipped to the other side when it does not fit, then clamped.
  RECT InitialFrame() const {
    const int width = Scaled(kWidth);
    const int height = PanelHeight();
    const int gap = Scaled(kAnchorGap);
    const RECT work = WorkArea();
    const int margin = Scaled(kScreenMargin);
    const int min_x = work.left + margin;
    const int max_x = work.right - margin;
    const int right_x = anchor_.right + gap;
    const int left_x = anchor_.left - gap - width;
    RECT shell = {};
    const HWND owner = host_->FolderPreviewOwner();
    ::GetWindowRect(owner, &shell);
    const bool toward_right =
        (anchor_.left + anchor_.right) / 2 < (shell.left + shell.right) / 2;
    int x = toward_right ? right_x : left_x;
    if (toward_right && x + width > max_x && left_x >= min_x) {
      x = left_x;
    } else if (!toward_right && x < min_x && right_x + width <= max_x) {
      x = right_x;
    }
    x = std::min(std::max(x, min_x), std::max(min_x, max_x - width));
    const int mid_y = (anchor_.top + anchor_.bottom) / 2;
    const int y = ClampY(mid_y - Scaled(kFirstRowCenter), height);
    return {x, y, x + width, y + height};
  }

  int ClampY(int y, int height) const {
    const RECT work = WorkArea();
    const int min_y = work.top + Scaled(kScreenMargin);
    const int max_y =
        std::max(min_y, static_cast<int>(work.bottom) -
                            Scaled(kScreenMargin) - height);
    return std::min(std::max(y, min_y), max_y);
  }

  // A new result count resizes the panel with its top edge — and so the
  // search field — still; it moves up only when the bottom would leave the
  // screen.
  void Resize() {
    RECT frame = {};
    ::GetWindowRect(hwnd(), &frame);
    const int height = PanelHeight();
    if (frame.bottom - frame.top == height) {
      return;
    }
    const int y = ClampY(frame.top, height);
    MoveTo({frame.left, y, frame.right, y + height});
    LayoutField();
  }

  RECT ListRect() const {
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    rc.top += Scaled(kHeaderHeight + kSeparatorHeight);
    return rc;
  }

  int RowPitch() const { return Scaled(kRowHeight); }

  int MaxScroll() const {
    const RECT list = ListRect();
    const int content = static_cast<int>(results_.size()) * RowPitch() +
                        Scaled(kListInset) * 2;
    return std::max(0, content - static_cast<int>(list.bottom - list.top));
  }

  RECT RowRect(size_t result) const {
    const RECT list = ListRect();
    const int top = list.top + Scaled(kListInset) - scroll_ +
                    static_cast<int>(result) * RowPitch();
    return {list.left, top, list.right, top + RowPitch()};
  }

  // Whether the pointer is over the row, the panel, or the gap between
  // them at the row's height — the path a pointer takes into the panel.
  bool HoverRegionContains(POINT pt) const {
    RECT panel = {};
    ::GetWindowRect(hwnd(), &panel);
    if (::PtInRect(&anchor_, pt) || ::PtInRect(&panel, pt)) {
      return true;
    }
    LONG gap_left = 0, gap_right = 0;
    if (panel.left >= anchor_.right) {
      gap_left = anchor_.right;
      gap_right = panel.left;
    } else if (panel.right <= anchor_.left) {
      gap_left = panel.right;
      gap_right = anchor_.left;
    } else {
      return false;
    }
    return pt.x >= gap_left && pt.x <= gap_right && pt.y >= anchor_.top &&
           pt.y <= anchor_.bottom;
  }

  // --- The search field ----------------------------------------------------
  HFONT TitleFont() { return fonts().Get(kTitleText, FW_NORMAL); }
  HFONT LastOpenedFont() { return fonts().Get(kLastOpenedText, FW_NORMAL); }

  RECT FieldRect() {
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    HDC dc = ::GetDC(hwnd());
    HGDIOBJ old = ::SelectObject(dc, TitleFont());
    TEXTMETRICW tm = {};
    ::GetTextMetricsW(dc, &tm);
    ::SelectObject(dc, old);
    ::ReleaseDC(hwnd(), dc);
    const int height = tm.tmHeight + Scaled(2);
    const int top = (Scaled(kHeaderHeight) - height) / 2;
    return {Scaled(kTextLeading), top, rc.right - Scaled(kTextTrailing),
            top + height};
  }

  void CreateField() {
    const RECT r = FieldRect();
    field_ = ::CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT,
        r.left, r.top, r.right - r.left, r.bottom - r.top, hwnd(), nullptr,
        ::GetModuleHandleW(nullptr), nullptr);
    if (!field_) {
      return;
    }
    ::SendMessageW(field_, WM_SETFONT, reinterpret_cast<WPARAM>(TitleFont()),
                   TRUE);
    ::SendMessageW(field_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    ::SetWindowLongPtrW(field_, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(this));
    // The base WNDPROC per panel, as the search-tabs palette keeps it.
    field_base_proc_ = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
        field_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&FieldProc)));
    const std::wstring placeholder = PhiStrF(
        "sidebar.folderPreview.searchPlaceholder", {source_.title});
    ::SendMessageW(field_, EM_SETCUEBANNER, TRUE,
                   reinterpret_cast<LPARAM>(placeholder.c_str()));
    // The accessible name of the field is its cue text.
    ::SetWindowTextW(field_, L"");
  }

  void LayoutField() {
    if (!field_) {
      return;
    }
    const RECT r = FieldRect();
    ::SetWindowPos(field_, nullptr, r.left, r.top, r.right - r.left,
                   r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
  }

  static LRESULT CALLBACK FieldProc(HWND hwnd,
                                    UINT msg,
                                    WPARAM wparam,
                                    LPARAM lparam) {
    Panel* self =
        reinterpret_cast<Panel*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
      case WM_KEYDOWN:
        if (!self) {
          break;
        }
        if (const UINT command = self->host_->FolderPreviewShortcut(
                static_cast<UINT>(wparam))) {
          HWND shell = self->host_->FolderPreviewOwner();
          self->owner_->Close();  // Deletes self and the filter window.
          ::PostMessageW(shell, WM_COMMAND, MAKEWPARAM(command, 1), 0);
          return 0;
        }
        if (wparam == VK_BACK && ::GetKeyState(VK_CONTROL) < 0) {
          return 0;  // WM_CHAR deletes the selection or word as one edit.
        }
        if (wparam == 'Z' && ::GetKeyState(VK_CONTROL) < 0 &&
            self->word_undo_) {
          return 0;  // WM_CHAR restores the word edit.
        }
        if (wparam == VK_DOWN || wparam == VK_UP) {
          self->MoveHighlight(wparam == VK_DOWN ? 1 : -1);
          return 0;
        }
        if (wparam == VK_RETURN) {
          self->ActivateResult(self->highlighted_ >= 0 ? self->highlighted_
                                                       : 0);
          return 0;  // The panel may be gone.
        }
        if (wparam == VK_ESCAPE) {
          self->owner_->Close();
          return 0;  // The panel is gone.
        }
        break;
      case WM_CHAR:
        if (wparam == 0x7f) {
          if (!self) {
            break;
          }
          DWORD start = 0, end = 0;
          ::SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&start),
                         reinterpret_cast<LPARAM>(&end));
          const std::wstring before = self->Query();
          if (start == end && PhiPreviousWordStart(before, end) == end) {
            return 0;
          }
          self->word_undo_ = before;
          self->word_undo_start_ = start;
          self->word_undo_end_ = end;
          self->word_edit_ = true;
          PhiEditDeleteWordBack(hwnd);
          self->word_edit_ = false;
          return 0;
        }
        if (wparam == 0x1a && self && self->word_undo_) {
          const std::wstring restore = *self->word_undo_;
          self->word_undo_.reset();
          self->word_edit_ = true;
          ::SetWindowTextW(hwnd, restore.c_str());
          ::SendMessageW(hwnd, EM_SETSEL, self->word_undo_start_,
                         self->word_undo_end_);
          self->word_edit_ = false;
          return 0;
        }
        if (wparam == VK_RETURN || wparam == VK_ESCAPE) {
          return 0;  // Handled at WM_KEYDOWN; the EDIT would only beep.
        }
        break;
      default:
        break;
    }
    if (!self || !self->field_base_proc_) {
      return ::DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return ::CallWindowProcW(self->field_base_proc_, hwnd, msg, wparam,
                             lparam);
  }

  // --- Highlight and activation ------------------------------------------
  // Wraps past either end of the results.
  void MoveHighlight(int delta) {
    if (results_.empty()) {
      return;
    }
    const int count = static_cast<int>(results_.size());
    const int next = highlighted_ >= 0
                         ? ((highlighted_ + delta) % count + count) % count
                         : (delta > 0 ? 0 : count - 1);
    highlighted_ = next;
    // Scroll the least distance that shows it.
    const RECT list = ListRect();
    const RECT row = RowRect(static_cast<size_t>(next));
    if (row.top < list.top) {
      scroll_ -= list.top - row.top + (next == 0 ? Scaled(kListInset) : 0);
    } else if (row.bottom > list.bottom) {
      scroll_ += row.bottom - list.bottom +
                 (next == count - 1 ? Scaled(kListInset) : 0);
    }
    scroll_ = std::clamp(scroll_, 0, MaxScroll());
    // The keyboard owns the highlight until the pointer moves.
    keyboard_highlight_ = true;
    BuildHits();
    Invalidate();
  }

  void ActivateResult(int result) {
    if (result < 0 || result >= static_cast<int>(results_.size())) {
      return;
    }
    // Everything after Close() runs on locals: the panel is deleted.
    const PhiStoredRowView row =
        rows_[items_[results_[static_cast<size_t>(result)]].row];
    PhiFolderPreviewHost* const host = host_;
    owner_->Close();
    host->FolderPreviewOpen(row);
  }

  // --- Layout pass and paint ---------------------------------------------
  void BuildHits() {
    ClearHits();
    if (!alive()) {
      return;
    }
    const RECT list = ListRect();
    for (size_t i = 0; i < results_.size(); ++i) {
      RECT r = RowRect(i);
      r.top = std::max(r.top, list.top);
      r.bottom = std::min(r.bottom, list.bottom);
      if (r.bottom <= r.top) {
        continue;
      }
      AddHit(r, static_cast<int>(i), items_[results_[i]].title,
             PhiHitRole::kListItem, static_cast<int>(i) == highlighted_);
    }
  }

  COLORREF Ground() const { return palette().flyout; }

  void Paint(HDC dc, const RECT&) override {
    const PhiPalette& colors = palette();
    RECT rc = {};
    ::GetClientRect(hwnd(), &rc);
    HBRUSH ground = ::CreateSolidBrush(Ground());
    ::FillRect(dc, &rc, ground);
    ::DeleteObject(ground);
    // The divider under the search header (the Mac's separatorColor).
    const COLORREF divider = PhiBlendOver(colors.ink, Ground(), 26);
    RECT line = {rc.left, Scaled(kHeaderHeight), rc.right,
                 Scaled(kHeaderHeight) + std::max(1, Scaled(kSeparatorHeight))};
    HBRUSH line_brush = ::CreateSolidBrush(divider);
    ::FillRect(dc, &line, line_brush);
    ::DeleteObject(line_brush);
    if (!dwm_rounded()) {
      // Windows 10: no DWM rim, so the panel draws its own.
      HBRUSH rim = ::CreateSolidBrush(colors.border);
      ::FrameRect(dc, &rc, rim);
      ::DeleteObject(rim);
    }
    // The search glyph.
    const int header_mid = Scaled(kHeaderHeight) / 2;
    const RECT glyph = {Scaled(kIconLeading), header_mid - Scaled(kIconSize) / 2,
                        Scaled(kIconLeading) + Scaled(kIconSize),
                        header_mid + Scaled(kIconSize) / 2};
    PhiDrawIconGlyph(dc, glyph, fluent::kSearch, Scaled(13), colors.label_dim);

    ::SetBkMode(dc, TRANSPARENT);
    const RECT list = ListRect();
    if (results_.empty()) {
      ::SelectObject(dc, TitleFont());
      ::SetTextColor(dc, colors.label_dim);
      RECT text = {list.left + Scaled(kTextTrailing), list.top,
                   list.right - Scaled(kTextTrailing), list.bottom};
      PhiDrawTextAA(dc, PhiStr("sidebar.folderPreview.noResults"), -1, &text,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
      return;
    }
    const int saved = ::SaveDC(dc);
    ::IntersectClipRect(dc, list.left, list.top, list.right, list.bottom);
    const COLORREF highlight =
        PhiBlendOver(colors.ink, Ground(), colors.dark ? 26 : 15);
    for (size_t i = 0; i < results_.size(); ++i) {
      const RECT row = RowRect(i);
      if (row.bottom <= list.top || row.top >= list.bottom) {
        continue;
      }
      const Item& item = items_[results_[i]];
      if (static_cast<int>(i) == highlighted_) {
        RECT wash = row;
        ::InflateRect(&wash, -Scaled(kRowInset), 0);
        PhiFillRoundRectAA(dc, wash, Scaled(kRowCorner), highlight);
      }
      const int mid = (row.top + row.bottom) / 2;
      const RECT slot = {row.left + Scaled(kIconLeading),
                         mid - Scaled(kIconSize) / 2,
                         row.left + Scaled(kIconLeading) + Scaled(kIconSize),
                         mid + Scaled(kIconSize) / 2};
      if (!item.favicon.empty()) {
        PhiDrawBgra(dc,
                    PhiFaviconDrawRect(slot, item.favicon_width,
                                       item.favicon_height),
                    item.favicon.data(), item.favicon_width,
                    item.favicon_height);
      } else {
        // The no-favicon placeholder, the globe the sidebar draws.
        PhiDrawIconGlyph(dc, slot, fluent::kGlobe, Scaled(kIconSize),
                         colors.label_dim);
      }
      // The title, and under it when the page was last opened; the pair is
      // centred, a lone title on its own.
      const int text_left = row.left + Scaled(kTextLeading);
      const int text_right = row.right - Scaled(kTextTrailing);
      ::SelectObject(dc, TitleFont());
      TEXTMETRICW title_tm = {};
      ::GetTextMetricsW(dc, &title_tm);
      int sub_height = 0;
      if (!item.last_opened.empty()) {
        ::SelectObject(dc, LastOpenedFont());
        TEXTMETRICW sub_tm = {};
        ::GetTextMetricsW(dc, &sub_tm);
        sub_height = sub_tm.tmHeight;
      }
      const int block = title_tm.tmHeight +
                        (sub_height ? Scaled(kLastOpenedSpacing) + sub_height
                                    : 0);
      const int top = mid - block / 2;
      RECT title_rc = {text_left, top, text_right, top + title_tm.tmHeight};
      ::SelectObject(dc, TitleFont());
      ::SetTextColor(dc, colors.label);
      PhiDrawTextAA(dc, item.title.c_str(), -1, &title_rc,
                    DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
      if (sub_height) {
        RECT sub_rc = {text_left,
                       title_rc.bottom + Scaled(kLastOpenedSpacing),
                       text_right,
                       title_rc.bottom + Scaled(kLastOpenedSpacing) +
                           sub_height};
        ::SelectObject(dc, LastOpenedFont());
        ::SetTextColor(dc, colors.label_dim);
        PhiDrawTextAA(dc, item.last_opened.c_str(), -1, &sub_rc,
                      DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                          DT_NOPREFIX);
      }
    }
    // An overlay scroll thumb while the list overflows (the Mac's overlay
    // scroller).
    const int max_scroll = MaxScroll();
    if (max_scroll > 0) {
      const int track = list.bottom - list.top - Scaled(4);
      const int content = track + max_scroll;
      const int thumb = std::max(Scaled(20), track * track / content);
      const int thumb_top =
          list.top + Scaled(2) +
          (track - thumb) * scroll_ / std::max(1, max_scroll);
      const RECT bar = {list.right - Scaled(6), thumb_top,
                        list.right - Scaled(3), thumb_top + thumb};
      PhiFillRoundRectAA(dc, bar, Scaled(2),
                         PhiBlendOver(colors.ink, Ground(), 90));
    }
    ::RestoreDC(dc, saved);
  }

  // --- Events --------------------------------------------------------------
  void OnHover(int hit, int) override {
    // The row under the pointer takes the highlight, and leaving the rows
    // drops it — unless the keyboard just moved it and the pointer has not.
    if (keyboard_highlight_) {
      return;
    }
    const int row = hit >= 0 ? hits_[static_cast<size_t>(hit)].key : -1;
    if (row != highlighted_) {
      highlighted_ = row;
      BuildHits();
      Invalidate();
    }
  }

  void OnClick(int hit, POINT) override {
    if (hit < 0) {
      return;
    }
    ActivateResult(hits_[static_cast<size_t>(hit)].key);
  }

  void OnWheel(int delta, POINT) override {
    const int next = std::clamp(scroll_ - delta * RowPitch() / WHEEL_DELTA, 0,
                                MaxScroll());
    if (next == scroll_) {
      return;
    }
    scroll_ = next;
    keyboard_highlight_ = false;
    BuildHits();
    // The rows moved under a still pointer: it highlights what it is on now.
    POINT cursor = {};
    ::GetCursorPos(&cursor);
    ::ScreenToClient(hwnd(), &cursor);
    const int hit = HitTest(cursor);
    highlighted_ = hit >= 0 ? hits_[static_cast<size_t>(hit)].key
                            : highlighted_;
    BuildHits();
    Invalidate();
  }

  void OnTimerFired(UINT_PTR id) override {
    if (id != pointer_timer_.id()) {
      return;
    }
    CheckPointer();
  }

  // Every 100 ms: the row must still be there and collapsed, and the
  // pointer on the row, the panel or the gap — or the user engaged (a query
  // typed, a button held). Outside for more than 0.3 s closes it.
  void CheckPointer() {
    RECT anchor = {};
    if (!host_->FolderPreviewAnchor(source_, &anchor)) {
      owner_->Close();
      return;
    }
    anchor_ = anchor;
    if (favicons_pending_ && favicon_retries_ < kFaviconRetries) {
      ++favicon_retries_;
      FillFavicons();
      if (!favicons_pending_) {
        Invalidate();
      }
    }
    POINT cursor = {};
    ::GetCursorPos(&cursor);
    if (cursor.x != last_cursor_.x || cursor.y != last_cursor_.y) {
      last_cursor_ = cursor;
      keyboard_highlight_ = false;
    }
    const bool buttons = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) ||
                         (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) ||
                         (::GetAsyncKeyState(VK_MBUTTON) & 0x8000);
    if (HasQuery() || buttons || HoverRegionContains(cursor)) {
      outside_since_ = 0;
      return;
    }
    const ULONGLONG now = ::GetTickCount64();
    if (!outside_since_) {
      outside_since_ = now;
    } else if (now - outside_since_ > kExitGraceMs) {
      owner_->Close();
    }
  }

  LRESULT OnMessage(UINT message,
                    WPARAM w,
                    LPARAM l,
                    bool* handled) override {
    switch (message) {
      case WM_COMMAND:
        if (reinterpret_cast<HWND>(l) == field_ && HIWORD(w) == EN_CHANGE) {
          if (!word_edit_) {
            word_undo_.reset();
          }
          *handled = true;
          ApplyQuery();
          return 0;
        }
        break;
      case WM_CTLCOLOREDIT: {
        *handled = true;
        const PhiPalette& colors = palette();
        HDC edit_dc = reinterpret_cast<HDC>(w);
        ::SetTextColor(edit_dc, colors.label);
        ::SetBkColor(edit_dc, Ground());
        if (!field_brush_ || field_brush_color_ != Ground()) {
          if (field_brush_) {
            ::DeleteObject(field_brush_);
          }
          field_brush_ = ::CreateSolidBrush(Ground());
          field_brush_color_ = Ground();
        }
        return reinterpret_cast<LRESULT>(field_brush_);
      }
      default:
        break;
    }
    return PhiPopover::OnMessage(message, w, l, handled);
  }

  PhiPalette QueryPalette() const override {
    return host_->FolderPreviewPalette();
  }

  void OnDpiChanged(UINT) override {
    if (field_) {
      ::SendMessageW(field_, WM_SETFONT,
                     reinterpret_cast<WPARAM>(TitleFont()), TRUE);
    }
    RECT frame = {};
    ::GetWindowRect(hwnd(), &frame);
    MoveTo({frame.left, frame.top, frame.left + Scaled(kWidth),
            frame.top + PanelHeight()});
    LayoutField();
    scroll_ = std::clamp(scroll_, 0, MaxScroll());
    BuildHits();
  }

  // Activation loss (a click elsewhere, another app): the preview closes
  // it. While a close is already under way — Dismiss handing the
  // foreground back to the shell deactivates the panel — the second
  // dismissal is dropped, or it would destroy the panel inside the first.
  void OnDismiss() override {
    if (closing_) {
      return;
    }
    owner_->Close();
  }

  void OnNcDestroy() override { owner_->PanelGone(this); }

 public:
  bool closing_ = false;

 private:

  // The preview owns the panel's lifetime through its window; the host
  // (the shell) outlives both.
  RAW_PTR_EXCLUSION PhiFolderPreview* const owner_;
  RAW_PTR_EXCLUSION PhiFolderPreviewHost* const host_;
  PhiFolderPreviewSource source_;
  RECT anchor_ = {};
  std::vector<PhiStoredRowView> rows_;
  std::vector<Item> items_;
  std::vector<size_t> results_;  // Into items_.
  int highlighted_ = -1;         // Into results_.
  bool keyboard_highlight_ = false;
  int scroll_ = 0;
  HWND field_ = nullptr;
  std::optional<std::wstring> word_undo_;
  DWORD word_undo_start_ = 0;
  DWORD word_undo_end_ = 0;
  bool word_edit_ = false;
  WNDPROC field_base_proc_ = nullptr;
  HBRUSH field_brush_ = nullptr;
  COLORREF field_brush_color_ = 0;
  Timer pointer_timer_;
  ULONGLONG outside_since_ = 0;
  POINT last_cursor_ = {};
  bool favicons_pending_ = false;
  int favicon_retries_ = 0;
  const int64_t now_ms_ = NowUnixMs();
};

// ---------------------------------------------------------------------------

PhiFolderPreview::PhiFolderPreview(PhiFolderPreviewHost* host) : host_(host) {}

PhiFolderPreview::~PhiFolderPreview() {
  StopShowTimer();
  Close();
}

bool PhiFolderPreview::presented() const {
  return panel_ != nullptr;
}

HWND PhiFolderPreview::window() const {
  return panel_ ? panel_->hwnd() : nullptr;
}

void PhiFolderPreview::SetHovering(const PhiFolderPreviewSource* source) {
  StopShowTimer();
  has_pending_ = false;
  if (!source || (panel_ && source_ == *source)) {
    return;
  }
  pending_ = *source;
  has_pending_ = true;
  show_timer_ = ::SetTimer(nullptr, 0, kShowDelayMs, &ShowTimerProc);
  if (show_timer_) {
    ShowTimers()[show_timer_] = this;
  }
}

void PhiFolderPreview::Cancel() {
  StopShowTimer();
  has_pending_ = false;
  Close();
}

void PhiFolderPreview::Close() {
  if (!panel_) {
    return;
  }
  Panel* panel = panel_;
  if (panel->closing_) {
    return;
  }
  panel->closing_ = true;
  // Dismiss hands the foreground back to the shell when the panel has it,
  // then destroys the window; WM_NCDESTROY clears panel_ and deletes it.
  panel->Dismiss();
  panel_ = nullptr;
}

// static
void CALLBACK PhiFolderPreview::ShowTimerProc(HWND, UINT, UINT_PTR id, DWORD) {
  auto& timers = ShowTimers();
  const auto it = timers.find(id);
  if (it == timers.end()) {
    ::KillTimer(nullptr, id);
    return;
  }
  PhiFolderPreview* self = it->second;
  self->StopShowTimer();
  self->Present();
}

void PhiFolderPreview::StopShowTimer() {
  if (!show_timer_) {
    return;
  }
  ::KillTimer(nullptr, show_timer_);
  ShowTimers().erase(show_timer_);
  show_timer_ = 0;
}

void PhiFolderPreview::Present() {
  if (!has_pending_) {
    return;
  }
  has_pending_ = false;
  const PhiFolderPreviewSource source = pending_;
  RECT anchor = {};
  POINT cursor = {};
  ::GetCursorPos(&cursor);
  const bool buttons = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) ||
                       (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) ||
                       (::GetAsyncKeyState(VK_MBUTTON) & 0x8000);
  // The Mac's present() guards: the window in front with nothing typed in
  // or popped over it, no button held, the row still collapsed and on
  // screen, and the pointer still on it.
  if (buttons || !host_->FolderPreviewAnchor(source, &anchor) ||
      !::PtInRect(&anchor, cursor)) {
    return;
  }
  // Another row's preview hands over to this one.
  Close();
  if (!host_->FolderPreviewAllowed()) {
    return;
  }
  Panel* panel = new Panel(this, host_);
  panel->DeleteWhenDestroyed();
  panel_ = panel;
  source_ = source;
  if (!panel->Open(source, anchor)) {
    if (panel->alive()) {
      panel->Destroy();  // WM_NCDESTROY deletes it.
    } else {
      delete panel;
    }
    panel_ = nullptr;
    return;
  }
  host_->FolderPreviewPresentationChanged();
}

void PhiFolderPreview::PanelGone(Panel* panel) {
  if (panel_ == panel) {
    panel_ = nullptr;
  }
  if (!panel_) {
    host_->FolderPreviewPresentationChanged();
  }
}

}  // namespace phi_client
