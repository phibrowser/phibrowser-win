// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_history_page.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <utility>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_dwrite.h"
#include "client/phi_i18n.h"
#include "client/phi_menu_paint.h"
#include "client/phi_opaque_edit.h"
#include "client/phi_pop_animation.h"
#include "client/phi_prompt.h"
#include "client/phi_shell_window.h"
#include "client/phi_tab_archive.h"
#include "client/phi_toast.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

// Page metrics (DIP), the bookmark manager's proportions.
constexpr int kPagePad = 24;
constexpr int kHeaderHeight = 56;
constexpr int kFilterHeight = 40;
constexpr int kMessageHeight = 26;
constexpr int kSearchWidth = 240;
constexpr int kFieldHeight = 28;
constexpr int kWebsiteWidth = 170;
constexpr int kButtonHeight = 26;
constexpr int kDayHeight = 30;
constexpr int kRowHeight = 34;
constexpr int kIconSize = 16;
constexpr int kCheckSize = 14;
constexpr int kRowRadius = 6;
constexpr int kTitleSize = 20;
constexpr int kRowSize = 13;
constexpr int kDimSize = 12;
constexpr int kPageLimit = 100;
constexpr int kContextLimit = 20;
constexpr size_t kMaxSelection = 500;
constexpr size_t kMaxOpen = 50;
// The Mac's HistoryRetention.queryHorizonDays: a grouped query over all
// dates spans the "Keep browsing history" setting, or for Forever ten years,
// which stays within the 4000 local days a Chromium groups query accepts.
constexpr int kForeverHorizonDays = 3650;
constexpr UINT kFilterDelayMs = 350;

const wchar_t kClassName[] = L"PhiHistoryPage";
constexpr int kSearchId = 4201;
constexpr int kWebsiteId = 4202;

// Hit keys outside the row index space.
enum : int {
  kKeyTabVisits = -10,
  kKeyTabArchives = -11,
  kKeyClear = -12,
  kKeyRefresh = -13,
  kKeyChip0 = -20,  // ..-24
  kKeyGroup = -25,
  kKeySource = -26,
  kKeySelOpen = -30,
  kKeySelDelete = -31,
  kKeySelClear = -32,
  kKeyCtxEarlier = -40,
  kKeyCtxLater = -41,
  kKeyCtxClose = -42,
  kKeyCtxRow = 100000,
};

constexpr const char* kRangeKeys[] = {
    "history.dateRange.all", "history.dateRange.today",
    "history.dateRange.yesterday", "history.dateRange.week",
    "history.dateRange.custom"};
constexpr const char* kRangeNames[] = {"all", "today", "yesterday", "week",
                                       "custom"};

// --- Local time -----------------------------------------------------------

constexpr int64_t kEpochDelta100ns = 116444736000000000LL;

FILETIME FileTimeOf(double seconds) {
  const int64_t ticks =
      static_cast<int64_t>(seconds * 10000000.0) + kEpochDelta100ns;
  FILETIME ft;
  ft.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFF);
  ft.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
  return ft;
}

double SecondsOf(const FILETIME& ft) {
  const int64_t ticks =
      (static_cast<int64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
  return static_cast<double>(ticks - kEpochDelta100ns) / 10000000.0;
}

SYSTEMTIME LocalOf(double seconds) {
  const FILETIME ft = FileTimeOf(seconds);
  SYSTEMTIME utc = {}, local = {};
  ::FileTimeToSystemTime(&ft, &utc);
  ::SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
  return local;
}

double SecondsOfLocal(const SYSTEMTIME& local) {
  SYSTEMTIME utc = {};
  ::TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc);
  FILETIME ft = {};
  ::SystemTimeToFileTime(&utc, &ft);
  return SecondsOf(ft);
}

// The start of the local day `seconds` falls in.
double DayStart(double seconds) {
  SYSTEMTIME local = LocalOf(seconds);
  local.wHour = local.wMinute = local.wSecond = local.wMilliseconds = 0;
  return SecondsOfLocal(local);
}

// The start of the local day `days` after the one `day_start` begins
// (negative: before). DST-safe: steps by 26 hours from midday and floors.
double AddDays(double day_start, int days) {
  double at = day_start + 12 * 3600;
  for (int i = 0; i < std::abs(days); ++i) {
    at += (days > 0 ? 1 : -1) * 24 * 3600;
  }
  return DayStart(at);
}

double NowSeconds() {
  return static_cast<double>(PhiNowUnixMs()) / 1000.0;
}

std::wstring TimeText(double seconds) {
  const SYSTEMTIME local = LocalOf(seconds);
  wchar_t text[64] = {};
  ::GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr,
                    text, 64);
  return text;
}

std::wstring DateText(double seconds, DWORD flags) {
  const SYSTEMTIME local = LocalOf(seconds);
  wchar_t text[128] = {};
  ::GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, flags, &local, nullptr, text,
                    128, nullptr);
  return text;
}

std::wstring DayLabel(double day) {
  const double today = DayStart(NowSeconds());
  if (std::fabs(day - today) < 1) {
    return PhiStr("history.list.today");
  }
  if (std::fabs(day - AddDays(today, -1)) < 1) {
    return PhiStr("history.list.yesterday");
  }
  return DateText(day, DATE_LONGDATE);
}

// "YYYY-MM-DD" in local time; false when it does not parse.
bool ParseDay(const std::wstring& text, double* out) {
  int y = 0, m = 0, d = 0;
  if (swscanf_s(text.c_str(), L"%d-%d-%d", &y, &m, &d) != 3 || y < 1970 ||
      m < 1 || m > 12 || d < 1 || d > 31) {
    return false;
  }
  SYSTEMTIME local = {};
  local.wYear = static_cast<WORD>(y);
  local.wMonth = static_cast<WORD>(m);
  local.wDay = static_cast<WORD>(d);
  *out = SecondsOfLocal(local);
  return true;
}

std::wstring DayInput(double seconds) {
  const SYSTEMTIME local = LocalOf(seconds);
  wchar_t text[32] = {};
  swprintf_s(text, L"%04d-%02d-%02d", local.wYear, local.wMonth, local.wDay);
  return text;
}

std::string HostOf(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) {
    return std::string();
  }
  std::string rest = url.substr(scheme + 3);
  rest = rest.substr(0, rest.find_first_of("/?#"));
  if (const size_t at = rest.rfind('@'); at != std::string::npos) {
    rest = rest.substr(at + 1);
  }
  if (const size_t colon = rest.rfind(':');
      colon != std::string::npos && rest.find(']') == std::string::npos) {
    rest = rest.substr(0, colon);
  }
  std::transform(rest.begin(), rest.end(), rest.begin(), [](unsigned char c) {
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  });
  return rest;
}

std::wstring Fold(const std::wstring& text) {
  std::wstring out = text;
  std::transform(out.begin(), out.end(), out.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
  return out;
}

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
        mem = nullptr;
      }
    }
    if (mem) {
      ::GlobalFree(mem);
    }
  }
  ::CloseClipboard();
}

std::wstring Wide(const std::string& text) {
  return base::UTF8ToWide(text);
}

std::wstring FieldText(HWND field) {
  const int length = field ? ::GetWindowTextLengthW(field) : 0;
  std::wstring text;
  if (length > 0) {
    text.resize(static_cast<size_t>(length) + 1, L'\0');
    const int copied = ::GetWindowTextW(field, text.data(), length + 1);
    text.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
  }
  return text;
}

std::wstring Trim(const std::wstring& text) {
  return PhiTrimWhitespace(text);
}

// The Mac's historyURLIsSafe: only http(s) with a host, and file URLs, open.
bool UrlIsSafe(const std::string& url) {
  if (url.rfind("file:", 0) == 0) {
    return true;
  }
  return (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) &&
         !HostOf(url).empty();
}

std::wstring StatusMessage(PhiHistoryStatus status) {
  switch (status) {
    case PhiHistoryStatus::kInvalidQuery:
      return PhiStr("history.error.invalidQuery");
    case PhiHistoryStatus::kInvalidCursor:
      return PhiStr("history.error.staleCursor");
    case PhiHistoryStatus::kMissingAnchor:
      return PhiStr("history.error.missingAnchor");
    case PhiHistoryStatus::kTooMany:
      return PhiStr("history.error.tooMany");
    case PhiHistoryStatus::kDisallowed:
      return PhiStr("history.error.deletionDisallowed");
    case PhiHistoryStatus::kInvalidProfile:
      return PhiStr("history.error.missingProfile");
    default:
      return PhiStr("history.error.unavailable");
  }
}

}  // namespace

std::string PhiHistoryPage::Row::Key() const {
  switch (kind) {
    case RowKind::kVisit:
    case RowKind::kGroupVisit:
      return visit.id;
    case RowKind::kGroup:
      return "group:" + group.id;
    case RowKind::kArchive:
      return archive.id;
    default:
      return std::string();
  }
}

std::string PhiHistoryPage::Row::Url() const {
  if (kind == RowKind::kArchive) {
    return archive.members.empty() ? std::string() : archive.members[0].url;
  }
  return kind == RowKind::kGroup ? group.latest.url : visit.url;
}

PhiHistoryPage::PhiHistoryPage(PhiShellWindow* controller)
    : controller_(controller) {
  history_observer_ = PhiHistoryService::Get().AddObserver(
      [this](const std::string& profile_id, int change) {
        if (!visible() || tab_ != Tab::kVisits || profile_id != ProfileId()) {
          return;
        }
        if (change == 1) {
          // Deleted elsewhere: cursors are void; reload, keeping filters.
          Reload();
        } else {
          new_activity_ = true;  // The Mac's "New activity · Refresh".
          LayoutChrome();
          RebuildHits();
          Invalidate();
        }
      });
  if (PhiTabArchive* archive = PhiTabArchive::Instance()) {
    archive_observer_ = archive->AddObserver([this] {
      if (visible() && tab_ == Tab::kArchives) {
        LoadArchives();
      }
    });
  }
}

PhiHistoryPage::~PhiHistoryPage() {
  PhiHistoryService::Get().RemoveObserver(history_observer_);
  if (PhiTabArchive* archive = PhiTabArchive::Instance()) {
    archive->RemoveObserver(archive_observer_);
  }
  if (request_) {
    PhiHistoryService::Get().Cancel(request_profile_, request_);
  }
  Destroy();
  if (field_brush_) {
    ::DeleteObject(field_brush_);
  }
}

// static
bool PhiHistoryPage::IsHistoryUrl(const std::string& url) {
  for (const char* prefix : {"chrome://history", "phi://history"}) {
    const size_t n = std::char_traits<char>::length(prefix);
    if (url.rfind(prefix, 0) == 0 &&
        (url.size() == n || url[n] == '/' || url[n] == '?' || url[n] == '#')) {
      return true;
    }
  }
  return false;
}

// static
bool PhiHistoryPage::IsArchiveUrl(const std::string& url) {
  return IsHistoryUrl(url) &&
         (url.find("://history/archived") != std::string::npos);
}

bool PhiHistoryPage::visible() const {
  return IsPanelVisible();
}

PhiPalette PhiHistoryPage::QueryPalette() const {
  return controller_ ? controller_->CurrentPalette() : PhiPalette();
}

std::string PhiHistoryPage::ProfileId() const {
  if (!controller_ || !controller_->model()) {
    return std::string();
  }
  const phi_framework::WindowSnapshot* window =
      controller_->model()->Get(controller_->active_browser_id());
  return window ? window->profile_id : std::string();
}

bool PhiHistoryPage::Unavailable() const {
  return !controller_ || controller_->ShowsIncognito() ||
         !PhiHistoryService::Get().available();
}

int64_t PhiHistoryPage::ActiveBrowser() const {
  return controller_ ? controller_->active_browser_id().value : 0;
}

void PhiHistoryPage::EnsureWindow() {
  if (alive()) {
    return;
  }
  HWND owner = embedded_parent_ ? embedded_parent_
               : controller_ ? controller_->shell_hwnd() : nullptr;
  if (!owner) {
    return;
  }
  ClassSpec spec;
  spec.name = kClassName;
  spec.style = CS_DBLCLKS;
  Options options;
  options.style = WS_CLIPCHILDREN;
  const RECT nothing = {0, 0, 0, 0};
  if (!CreatePanel(spec, owner, nothing, options)) {
    return;
  }
  EnsureField(&search_, kSearchId, "history.search.placeholder");
  EnsureField(&website_, kWebsiteId, "history.page.websitePlaceholder");
  filter_timer_ = AllocTimer();
}

void PhiHistoryPage::EnsureField(Field* field,
                                 int id,
                                 const char* placeholder_key) {
  if (field->hwnd || !alive()) {
    return;
  }
  field->placeholder_key = placeholder_key;
  field->hwnd = ::CreateWindowExW(
      0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_LEFT, 0, 0,
      0, 0, hwnd(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
      ::GetModuleHandleW(nullptr), nullptr);
  if (!field->hwnd) {
    return;
  }
  ::SendMessageW(field->hwnd, WM_SETFONT,
                 reinterpret_cast<WPARAM>(fonts().Get(kRowSize, FW_NORMAL)),
                 TRUE);
  ::SetWindowLongPtrW(field->hwnd, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(this));
  field->base_proc = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
      field->hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&FieldProc)));
}

// static
LRESULT CALLBACK PhiHistoryPage::FieldProc(HWND hwnd,
                                           UINT msg,
                                           WPARAM wparam,
                                           LPARAM lparam) {
  auto* self = reinterpret_cast<PhiHistoryPage*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  Field* field = nullptr;
  if (self) {
    field = hwnd == self->search_.hwnd ? &self->search_ : &self->website_;
  }
  WNDPROC base = field && field->base_proc ? field->base_proc : ::DefWindowProcW;
  if (self && field && self->controller_) {
    if (msg == WM_PAINT) {
      const PhiPalette colors = self->QueryPalette();
      field->ground = colors.hover_strong;
      if (PhiPaintEditOpaque(hwnd, base, colors.hover_strong, field->surface,
                             PhiStr(field->placeholder_key),
                             colors.label_tertiary)) {
        return 0;
      }
    } else if (msg == WM_ERASEBKGND) {
      return 1;
    } else if (msg == WM_KEYDOWN && wparam == VK_RETURN) {
      self->StopTimer(self->filter_timer_);
      self->OnTimerFired(self->filter_timer_);
      return 0;
    } else if (msg == WM_CHAR && (wparam == VK_RETURN || wparam == 0x0A)) {
      return 0;  // No beep.
    }
  }
  const bool repaint = self && PhiEditDrawsDirectly(msg, wparam);
  const LRESULT result = ::CallWindowProcW(base, hwnd, msg, wparam, lparam);
  if (repaint && ::IsWindow(hwnd)) {
    ::InvalidateRect(hwnd, nullptr, FALSE);
  }
  return result;
}

void PhiHistoryPage::LayoutChrome() {
  if (!alive()) {
    return;
  }
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  const int pad = Scaled(kPagePad);
  const int header_mid = rc.top + Scaled(kHeaderHeight) / 2;
  const int filter_mid =
      rc.top + Scaled(kHeaderHeight) + Scaled(kFilterHeight) / 2;
  const int field_h = Scaled(kFieldHeight);
  const int button_h = Scaled(kButtonHeight);
  HDC screen = ::GetDC(nullptr);
  const auto text_width = [&](const std::wstring& text, int size) {
    HGDIOBJ prev = ::SelectObject(screen, fonts().Get(size, FW_NORMAL));
    SIZE extent = {};
    ::GetTextExtentPoint32W(screen, text.c_str(),
                            static_cast<int>(text.size()), &extent);
    ::SelectObject(screen, prev);
    return extent.cx;
  };
  // Title, then the Visits / Archived segments.
  int x = rc.left + pad + Scaled(110);
  const int visits_w =
      text_width(PhiStr("history.tab.visits"), kRowSize) + Scaled(24);
  const int archives_w =
      text_width(PhiStr("history.tab.archives"), kRowSize) + Scaled(24);
  tab_visits_ = {x, header_mid - button_h / 2, x + visits_w,
                 header_mid + button_h / 2};
  tab_archives_ = {tab_visits_.right, tab_visits_.top,
                   tab_visits_.right + archives_w, tab_visits_.bottom};
  // Right: Clear History…, the search field left of it.
  int right = rc.right - pad;
  if (tab_ == Tab::kVisits && !Unavailable()) {
    const int clear_w =
        text_width(PhiStr("history.clearHistory.openButton"), kRowSize) +
        Scaled(24);
    clear_button_ = {right - clear_w, header_mid - button_h / 2, right,
                     header_mid + button_h / 2};
    right = clear_button_.left - Scaled(10);
  } else {
    ::SetRectEmpty(&clear_button_);
  }
  search_.box = {std::max(right - Scaled(kSearchWidth),
                          static_cast<int>(tab_archives_.right) + Scaled(12)),
                 header_mid - field_h / 2, right, header_mid + field_h / 2};
  if (new_activity_ && tab_ == Tab::kVisits) {
    const int pill_w =
        text_width(PhiStr("history.refreshSuggestion"), kDimSize) + Scaled(20);
    refresh_pill_ = {search_.box.left - Scaled(10) - pill_w,
                     header_mid - button_h / 2, search_.box.left - Scaled(10),
                     header_mid + button_h / 2};
    if (refresh_pill_.left < tab_archives_.right + Scaled(8)) {
      ::SetRectEmpty(&refresh_pill_);
    }
  } else {
    ::SetRectEmpty(&refresh_pill_);
  }
  // The filter bar: the date chips, the website field, then the options.
  x = rc.left + pad;
  for (int i = 0; i < 5; ++i) {
    std::wstring label = PhiStr(kRangeKeys[i]);
    if (i == 4 && range_ == Range::kCustom) {
      label = DateText(custom_begin_, DATE_SHORTDATE) + L" – " +
              DateText(custom_end_, DATE_SHORTDATE);
    }
    const int w = text_width(label, kDimSize) + Scaled(20);
    chips_[i] = {x, filter_mid - button_h / 2, x + w,
                 filter_mid + button_h / 2};
    x += w + Scaled(6);
  }
  x += Scaled(6);
  website_.box = {x, filter_mid - field_h / 2, x + Scaled(kWebsiteWidth),
                  filter_mid + field_h / 2};
  x = website_.box.right + Scaled(10);
  if (tab_ == Tab::kVisits) {
    const int w =
        text_width(PhiStr("history.options.groupVisits"), kDimSize) +
        Scaled(20);
    group_chip_ = {x, filter_mid - button_h / 2, x + w,
                   filter_mid + button_h / 2};
    ::SetRectEmpty(&source_chip_);
  } else {
    std::wstring label = PhiStr("history.archiveFilter.all");
    if (source_ == "kiosk") {
      label = PhiStr("history.archiveFilter.kiosk");
    } else if (!source_.empty() && PhiTabArchive::Instance()) {
      for (const auto& [id, name] :
           PhiTabArchive::Instance()->SpacesOf(ProfileId())) {
        if (id == source_) {
          label = Wide(name);
        }
      }
    }
    const int w = text_width(label + L" ▾", kDimSize) + Scaled(20);
    source_chip_ = {x, filter_mid - button_h / 2, x + w,
                    filter_mid + button_h / 2};
    ::SetRectEmpty(&group_chip_);
  }
  // The selection bar replaces the right end of the filter bar.
  if (!selected_.empty()) {
    const int w_clear = Scaled(28);
    sel_clear_ = {rc.right - pad - w_clear, filter_mid - button_h / 2,
                  rc.right - pad, filter_mid + button_h / 2};
    const int w_delete =
        text_width(PhiStr("history.delete.confirmButton"), kDimSize) +
        Scaled(20);
    sel_delete_ = {sel_clear_.left - Scaled(6) - w_delete, sel_clear_.top,
                   sel_clear_.left - Scaled(6), sel_clear_.bottom};
    const int w_open =
        text_width(PhiStr(tab_ == Tab::kVisits ? "history.selection.open"
                                               : "history.selection.restore"),
                   kDimSize) +
        Scaled(20);
    sel_open_ = {sel_delete_.left - Scaled(6) - w_open, sel_clear_.top,
                 sel_delete_.left - Scaled(6), sel_clear_.bottom};
  } else {
    ::SetRectEmpty(&sel_open_);
    ::SetRectEmpty(&sel_delete_);
    ::SetRectEmpty(&sel_clear_);
  }
  ::ReleaseDC(nullptr, screen);
  // The two EDITs sit inside their drawn boxes, one text line high.
  for (Field* field : {&search_, &website_}) {
    if (!field->hwnd) {
      continue;
    }
    const bool shown = !Unavailable();
    ::ShowWindow(field->hwnd, shown ? SW_SHOWNA : SW_HIDE);
    int line = Scaled(16);
    if (HDC dc = ::GetDC(nullptr)) {
      HGDIOBJ prev = ::SelectObject(
          dc, reinterpret_cast<HGDIOBJ>(
                  ::SendMessageW(field->hwnd, WM_GETFONT, 0, 0)));
      TEXTMETRICW tm = {};
      if (::GetTextMetricsW(dc, &tm)) {
        line = tm.tmHeight;
      }
      ::SelectObject(dc, prev);
      ::ReleaseDC(nullptr, dc);
    }
    const RECT& box = field->box;
    const int inset = Scaled(8);
    ::SetWindowPos(field->hwnd, nullptr, box.left + inset,
                   (box.top + box.bottom) / 2 - line / 2,
                   std::max(0, static_cast<int>(box.right - box.left) -
                                   2 * inset),
                   line, SWP_NOZORDER | SWP_NOACTIVATE);
  }
}

RECT PhiHistoryPage::BodyRect() const {
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  rc.top += Scaled(kHeaderHeight) + Scaled(kFilterHeight);
  if (!message_.empty()) {
    rc.top += Scaled(kMessageHeight);
  }
  return rc;
}

int PhiHistoryPage::ContentHeight() const {
  int height = 0;
  for (const Row& row : rows_) {
    height += Scaled(row.kind == RowKind::kDay ? kDayHeight : kRowHeight);
  }
  return height;
}

void PhiHistoryPage::ClampScroll() {
  const RECT body = BodyRect();
  const int visible = body.bottom - body.top;
  scroll_ = std::max(0, std::min(std::max(0, ContentHeight() - visible),
                                 scroll_));
}

void PhiHistoryPage::LayoutRows() {
  if (!alive()) {
    return;
  }
  ClampScroll();
  const RECT body = BodyRect();
  const int pad = Scaled(kPagePad);
  int y = body.top - scroll_;
  for (Row& row : rows_) {
    const int h = Scaled(row.kind == RowKind::kDay ? kDayHeight : kRowHeight);
    row.bounds = {body.left + pad, y, body.right - pad, y + h};
    const int indent = row.kind == RowKind::kGroupVisit ? Scaled(24) : 0;
    const int mid = y + h / 2;
    row.check = {row.bounds.left + Scaled(8) + indent,
                 mid - Scaled(kCheckSize) / 2,
                 row.bounds.left + Scaled(8) + indent + Scaled(kCheckSize),
                 mid + Scaled(kCheckSize) / 2};
    row.twisty = {};
    y += h;
  }
  RebuildHits();
  // The last page is near: fetch the next one.
  if (!rows_.empty() && !next_cursor_.empty() && !loading_ &&
      rows_.back().bounds.top < body.bottom + Scaled(kRowHeight) * 6) {
    LoadMore();
  }
}

void PhiHistoryPage::RebuildHits() {
  ClearHits();
  if (!alive()) {
    return;
  }
  const RECT body = BodyRect();
  if (!context_open_) {
    for (size_t i = 0; i < rows_.size(); ++i) {
      const Row& row = rows_[i];
      RECT shown = {};
      if (row.kind == RowKind::kDay ||
          !::IntersectRect(&shown, &row.bounds, &body)) {
        continue;
      }
      std::wstring name =
          row.kind == RowKind::kArchive
              ? (row.archive.members.empty()
                     ? std::wstring()
                     : Wide(row.archive.members[0].title))
              : Wide(row.kind == RowKind::kGroup ? row.group.latest.title
                                                 : row.visit.title);
      AddHit(shown, static_cast<int>(i), name, PhiHitRole::kListItem,
             selected_.count(row.Key()) > 0);
    }
  }
  if (Unavailable()) {
    return;
  }
  AddHit(tab_visits_, kKeyTabVisits, PhiStr("history.tab.visits"),
         PhiHitRole::kTab, tab_ == Tab::kVisits);
  AddHit(tab_archives_, kKeyTabArchives, PhiStr("history.tab.archives"),
         PhiHitRole::kTab, tab_ == Tab::kArchives);
  if (!::IsRectEmpty(&clear_button_)) {
    AddHit(clear_button_, kKeyClear, PhiStr("history.clearHistory.openButton"),
           PhiHitRole::kButton);
  }
  if (!::IsRectEmpty(&refresh_pill_)) {
    AddHit(refresh_pill_, kKeyRefresh, PhiStr("history.refreshSuggestion"),
           PhiHitRole::kButton);
  }
  for (int i = 0; i < 5; ++i) {
    AddHit(chips_[i], kKeyChip0 - i, PhiStr(kRangeKeys[i]), PhiHitRole::kToggle,
           static_cast<int>(range_) == i);
  }
  if (!::IsRectEmpty(&group_chip_)) {
    AddHit(group_chip_, kKeyGroup, PhiStr("history.options.groupVisits"),
           PhiHitRole::kToggle, grouped_);
  }
  if (!::IsRectEmpty(&source_chip_)) {
    AddHit(source_chip_, kKeySource, PhiStr("history.tabPicker.label"),
           PhiHitRole::kButton);
  }
  if (!selected_.empty()) {
    AddHit(sel_open_, kKeySelOpen,
           PhiStr(tab_ == Tab::kVisits ? "history.selection.open"
                                       : "history.selection.restore"),
           PhiHitRole::kButton);
    AddHit(sel_delete_, kKeySelDelete, PhiStr("history.delete.confirmButton"),
           PhiHitRole::kButton);
    AddHit(sel_clear_, kKeySelClear, PhiStr("history.message.dismiss"),
           PhiHitRole::kButton);
  }
  if (context_open_) {
    AddHit(context_close_, kKeyCtxClose, PhiStr("history.message.dismiss"),
           PhiHitRole::kButton);
    if (!context_newer_cursor_.empty()) {
      AddHit(context_later_, kKeyCtxLater, PhiStr("history.context.showLater"),
             PhiHitRole::kButton);
    }
    if (!context_older_cursor_.empty()) {
      AddHit(context_earlier_, kKeyCtxEarlier,
             PhiStr("history.context.showEarlier"), PhiHitRole::kButton);
    }
    for (size_t i = 0; i < context_rows_.size(); ++i) {
      AddHit(context_rows_[i].first, kKeyCtxRow + static_cast<int>(i),
             Wide(context_rows_[i].second), PhiHitRole::kListItem);
    }
  }
}

int PhiHistoryPage::RowAt(POINT pt) const {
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

void PhiHistoryPage::Show(bool archives, int tab_id) {
  EnsureWindow();
  if (!alive()) {
    return;
  }
  const Tab wanted = archives ? Tab::kArchives : Tab::kVisits;
  const bool was_visible = visible();
  const bool other_tab = tab_id != tab_id_;
  tab_id_ = tab_id;
  if (!was_visible || other_tab || wanted != tab_ ||
      request_profile_ != ProfileId()) {
    if (other_tab || request_profile_ != ProfileId()) {
      // Another History tab (or profile): its own clear filters.
      range_ = Range::kAll;
      grouped_ = false;
      source_.clear();
      host_invalid_ = false;
      selected_.clear();
      keyword_.clear();
      host_input_.clear();
      host_.clear();
      if (search_.hwnd) {
        ::SetWindowTextW(search_.hwnd, L"");
      }
      if (website_.hwnd) {
        ::SetWindowTextW(website_.hwnd, L"");
      }
      // The fields' EN_CHANGE armed the filter timer: the reload below
      // already applies them.
      StopTimer(filter_timer_);
    }
    tab_ = wanted;
    selected_.clear();
    CloseContext();
    Reposition();
    Reload();
  } else {
    Reposition();
  }
  ShowPanel();
}

void PhiHistoryPage::ShowEmbedded(HWND parent,
                                  const RECT& bounds,
                                  std::function<void()> on_open) {
  embedded_ = true;
  embedded_parent_ = parent;
  embedded_bounds_ = bounds;
  on_open_ = std::move(on_open);
  Show(/*archives=*/false, /*tab_id=*/0);
}

void PhiHistoryPage::FocusSearch() {
  if (search_.hwnd && ::IsWindowVisible(search_.hwnd)) {
    ::SetFocus(search_.hwnd);
    ::SendMessageW(search_.hwnd, EM_SETSEL, 0, -1);
  }
}

void PhiHistoryPage::MoveEmbedded(const RECT& bounds) {
  embedded_bounds_ = bounds;
  if (embedded_ && alive()) {
    Reposition();
  }
}

void PhiHistoryPage::Hide() {
  CloseContext();
  HidePanel();
}

void PhiHistoryPage::Reposition() {
  if (!alive() || !controller_) {
    return;
  }
  SyncDpiFromParent();
  if (embedded_) {
    SetPanelBounds(embedded_bounds_);
  } else {
    SetPagePanelBounds(controller_->ContentRect(), Scaled(8));
  }
  RaisePanel();
  LayoutChrome();
  LayoutRows();
}

void PhiHistoryPage::Refresh() {
  if (!alive()) {
    return;
  }
  favicon_misses_.clear();  // A favicon may have landed meanwhile.
  NotifyThemeChanged();
}

void PhiHistoryPage::OnDpiChanged(UINT) {
  for (Field* field : {&search_, &website_}) {
    if (field->hwnd) {
      ::SendMessageW(field->hwnd, WM_SETFONT,
                     reinterpret_cast<WPARAM>(fonts().Get(kRowSize, FW_NORMAL)),
                     TRUE);
    }
  }
  LayoutChrome();
  LayoutRows();
}

void PhiHistoryPage::OnSize(int, int) {
  LayoutChrome();
  LayoutRows();
  Invalidate();
}

void PhiHistoryPage::SetMessage(const std::wstring& message) {
  message_ = message;
  LayoutRows();
  Invalidate();
}

// --- Queries ----------------------------------------------------------------

bool PhiHistoryPage::QueryBounds(double* begin, double* end) const {
  const double now = NowSeconds();
  const double today = DayStart(now);
  *begin = 0;
  *end = now;
  switch (range_) {
    case Range::kAll:
      break;
    case Range::kToday:
      *begin = today;
      break;
    case Range::kYesterday:
      *begin = AddDays(today, -1);
      *end = today;
      break;
    case Range::kWeek:
      *begin = AddDays(today, -6);
      break;
    case Range::kCustom: {
      *begin = custom_begin_;
      const double next = AddDays(custom_end_, 1);
      if (!(custom_begin_ < next)) {
        return false;
      }
      *end = std::min(now, next);
      break;
    }
  }
  return true;
}

std::vector<double> PhiHistoryPage::DayStarts(double begin,
                                              double end) const {
  std::vector<double> days;
  for (double day = DayStart(begin); day < end && days.size() < 4000;
       day = AddDays(day, 1)) {
    days.push_back(day);
  }
  return days;
}

void PhiHistoryPage::Reload() {
  ++generation_;
  if (request_) {
    PhiHistoryService::Get().Cancel(request_profile_, request_);
    request_ = 0;
  }
  rows_.clear();
  visits_.clear();
  groups_.clear();
  expanded_.clear();
  archives_.clear();
  next_cursor_.clear();
  loading_ = false;
  load_failed_ = false;
  new_activity_ = false;
  scroll_ = 0;
  message_.clear();
  request_profile_ = ProfileId();
  if (tab_ == Tab::kArchives) {
    LoadArchives();
    return;
  }
  if (Unavailable()) {
    LayoutChrome();
    LayoutRows();
    Invalidate();
    return;
  }
  if (host_invalid_) {
    message_ = PhiStr("history.error.invalidHost");
    LayoutChrome();
    LayoutRows();
    Invalidate();
    return;
  }
  double begin = 0, end = 0;
  if (!QueryBounds(&begin, &end)) {
    message_ = PhiStr("history.error.invalidDates");
    LayoutChrome();
    LayoutRows();
    Invalidate();
    return;
  }
  if (grouped_ && begin == 0) {
    begin = AddDays(DayStart(end), -(RetentionHorizonDays() - 1));
  }
  query_begin_ = begin;
  query_end_ = end;
  day_starts_ = grouped_ ? DayStarts(begin, end) : std::vector<double>();
  LayoutChrome();
  LoadMore();
}

void PhiHistoryPage::LoadMore() {
  if (tab_ != Tab::kVisits || loading_ || Unavailable()) {
    return;
  }
  if (!rows_.empty() && next_cursor_.empty()) {
    return;
  }
  PhiHistoryQuery query;
  query.kind = grouped_ ? "groups" : "visits";
  query.keyword = base::WideToUTF8(Trim(keyword_));
  query.host = host_;
  query.begin = query_begin_;
  query.end = query_end_;
  query.day_starts = day_starts_;
  query.cursor = next_cursor_;
  query.limit = kPageLimit;
  loading_ = true;
  const uint64_t generation = generation_;
  request_ = PhiHistoryService::Get().Query(
      request_profile_, query, [this, generation](const PhiHistoryResults& page) {
        OnVisitsPage(generation, page);
      });
  Invalidate();
}

void PhiHistoryPage::AppendVisit(const PhiHistoryVisit& visit, RowKind kind) {
  Row row;
  row.kind = kind;
  row.visit = visit;
  rows_.push_back(std::move(row));
}

void PhiHistoryPage::OnVisitsPage(uint64_t generation,
                                  const PhiHistoryResults& page) {
  if (generation != generation_) {
    return;  // A page of a query the filters replaced.
  }
  request_ = 0;
  loading_ = false;
  if (page.status == PhiHistoryStatus::kCancelled) {
    return;
  }
  if (page.status != PhiHistoryStatus::kOk) {
    load_failed_ = true;
    next_cursor_.clear();
    message_ = page.status == PhiHistoryStatus::kInvalidCursor
                   ? std::wstring(PhiStr("history.error.staleCursor"))
                   : StatusMessage(page.status);
    LayoutRows();
    Invalidate();
    return;
  }
  next_cursor_ = page.next_cursor;
  visits_.insert(visits_.end(), page.visits.begin(), page.visits.end());
  groups_.insert(groups_.end(), page.groups.begin(), page.groups.end());
  // Rebuild the rows: day headers between local days.
  rows_.clear();
  double last_day = -1;
  const auto header = [&](double day) {
    if (std::fabs(day - last_day) < 1) {
      return;
    }
    last_day = day;
    Row row;
    row.kind = RowKind::kDay;
    row.day = day;
    row.label = DayLabel(day);
    rows_.push_back(std::move(row));
  };
  if (grouped_) {
    for (const PhiHistoryGroup& group : groups_) {
      header(group.day_start);
      Row row;
      row.kind = RowKind::kGroup;
      row.group = group;
      row.visit = group.latest;
      rows_.push_back(std::move(row));
      const auto it = expanded_.find(group.id);
      if (it != expanded_.end()) {
        for (const PhiHistoryVisit& visit : it->second) {
          AppendVisit(visit, RowKind::kGroupVisit);
        }
      }
    }
  } else {
    for (const PhiHistoryVisit& visit : visits_) {
      header(DayStart(visit.time));
      AppendVisit(visit, RowKind::kVisit);
    }
  }
  LayoutRows();
  Invalidate();
}

void PhiHistoryPage::ExpandGroup(const std::string& group_id) {
  if (expanded_.erase(group_id)) {
    PhiHistoryResults page;
    page.status = PhiHistoryStatus::kOk;
    page.next_cursor = next_cursor_;
    OnVisitsPage(generation_, page);
    return;
  }
  PhiHistoryQuery query;
  query.kind = "groupVisits";
  query.group_id = group_id;
  query.keyword = base::WideToUTF8(Trim(keyword_));
  query.host = host_;
  query.begin = query_begin_;
  query.end = query_end_;
  query.day_starts = day_starts_;
  query.limit = 150;
  const uint64_t generation = generation_;
  PhiHistoryService::Get().Query(
      request_profile_, query,
      [this, generation, group_id](const PhiHistoryResults& page) {
        if (generation != generation_) {
          return;
        }
        if (page.status != PhiHistoryStatus::kOk) {
          SetMessage(StatusMessage(page.status));
          return;
        }
        expanded_[group_id] = page.visits;
        PhiHistoryResults same;
        same.status = PhiHistoryStatus::kOk;
        same.next_cursor = next_cursor_;
        OnVisitsPage(generation_, same);
      });
}

void PhiHistoryPage::LoadArchives() {
  rows_.clear();
  archives_.clear();
  next_cursor_.clear();
  PhiTabArchive* archive = PhiTabArchive::Instance();
  if (!archive || Unavailable()) {
    LayoutChrome();
    LayoutRows();
    Invalidate();
    return;
  }
  double begin = 0, end = 0;
  if (!QueryBounds(&begin, &end)) {
    message_ = PhiStr("history.error.invalidDates");
  }
  const std::wstring needle = Fold(Trim(keyword_));
  std::vector<std::wstring> words;
  for (size_t at = 0; at < needle.size();) {
    const size_t space = needle.find_first_of(L" \t", at);
    const std::wstring word = needle.substr(at, space - at);
    if (!word.empty()) {
      words.push_back(word);
    }
    if (space == std::wstring::npos) {
      break;
    }
    at = space + 1;
  }
  // An entry matches when any of its pages does, and shows whole.
  for (PhiTabArchiveRecord& record : archive->List(ProfileId())) {
    const double at = static_cast<double>(record.archived_at_ms) / 1000.0;
    if ((begin > 0 && at < begin) || at >= end + 1) {
      continue;
    }
    if (source_ == "kiosk" ? !record.from_kiosk
                           : (!source_.empty() &&
                              record.source_space_id != source_)) {
      continue;
    }
    bool match = false;
    for (const PhiTabArchiveRecord::Member& member : record.members) {
      if (!host_.empty() && HostOf(member.url) != host_) {
        continue;
      }
      const std::wstring hay =
          Fold(Wide(member.title) + L" " + Wide(member.url));
      bool all = true;
      for (const std::wstring& word : words) {
        all = all && hay.find(word) != std::wstring::npos;
      }
      match = match || all;
    }
    if (match) {
      archives_.push_back(std::move(record));
    }
  }
  double last_day = -1;
  for (const PhiTabArchiveRecord& record : archives_) {
    const double day =
        DayStart(static_cast<double>(record.archived_at_ms) / 1000.0);
    if (std::fabs(day - last_day) >= 1) {
      last_day = day;
      Row header;
      header.kind = RowKind::kDay;
      header.day = day;
      header.label = DayLabel(day);
      rows_.push_back(std::move(header));
    }
    Row row;
    row.kind = RowKind::kArchive;
    row.archive = record;
    rows_.push_back(std::move(row));
  }
  // Drop selections that left the list.
  std::set<std::string> kept;
  for (const Row& row : rows_) {
    if (selected_.count(row.Key())) {
      kept.insert(row.Key());
    }
  }
  selected_ = std::move(kept);
  LayoutChrome();
  LayoutRows();
  Invalidate();
}

// --- Actions ----------------------------------------------------------------

void PhiHistoryPage::ToggleSelection(const std::string& key) {
  if (key.empty()) {
    return;
  }
  if (selected_.erase(key) == 0) {
    if (selected_.size() >= kMaxSelection) {
      SetMessage(PhiStr("history.message.selectionLimited"));
      return;
    }
    selected_.insert(key);
  }
  anchor_key_ = key;
}

void PhiHistoryPage::SelectAll() {
  selected_.clear();
  for (const Row& row : rows_) {
    if (row.kind == RowKind::kVisit || row.kind == RowKind::kArchive ||
        row.kind == RowKind::kGroupVisit) {
      if (selected_.size() >= kMaxSelection) {
        message_ = PhiStr("history.message.selectionLimited");
        break;
      }
      selected_.insert(row.Key());
    }
  }
  LayoutChrome();
  LayoutRows();
  Invalidate();
}

int PhiHistoryPage::RetentionHorizonDays() const {
  phi_framework::PhiFramework* framework =
      controller_ ? controller_->framework() : nullptr;
  // Without a framework, the Windows default: Forever.
  const int days = framework ? framework->GetHistoryRetentionDays() : 0;
  return days > 0 ? days : kForeverHorizonDays;
}

void PhiHistoryPage::OpenUrl(const std::string& url, bool new_tab) {
  phi_framework::PhiFramework* framework =
      controller_ ? controller_->framework() : nullptr;
  if (!framework || !ActiveBrowser() || url.empty()) {
    return;
  }
  if (!UrlIsSafe(url)) {
    SetMessage(PhiStr("history.error.unsafeURL"));
    return;
  }
  if (new_tab || embedded_) {
    framework->NewTab(ActiveBrowser(), url.c_str());
    if (embedded_ && on_open_) {
      on_open_();  // May destroy this page: touch nothing after it.
    }
  } else {
    // In place: the History tab becomes the page (the Mac's open in place).
    framework->Navigate(ActiveBrowser(), url.c_str());
  }
}

void PhiHistoryPage::OpenSelection() {
  if (tab_ == Tab::kArchives) {
    RestoreSelection(std::string());
    return;
  }
  phi_framework::PhiFramework* framework =
      controller_ ? controller_->framework() : nullptr;
  if (!framework || !ActiveBrowser()) {
    return;
  }
  std::vector<std::pair<std::string, std::string>> pages;  // url, title
  for (const Row& row : rows_) {
    if (selected_.count(row.Key()) && UrlIsSafe(row.Url())) {
      pages.emplace_back(row.Url(), row.kind == RowKind::kGroup
                                        ? row.group.latest.title
                                        : row.visit.title);
    }
  }
  if (pages.empty()) {
    return;
  }
  if (pages.size() > kMaxOpen) {
    SetMessage(PhiStr("history.error.tooMany"));
    return;
  }
  // One batch of background tabs that load when activated (the Mac's
  // restoreTabs(loadInBackground:)); the History tab keeps the focus.
  base::ListValue order;
  for (size_t i = 0; i < pages.size(); ++i) {
    base::DictValue entry;
    entry.Set("key", "h" + std::to_string(i));
    entry.Set("url", pages[i].first);
    entry.Set("title", pages[i].second);
    order.Append(std::move(entry));
  }
  std::string json;
  base::JSONWriter::Write(order, &json);
  const char* result = framework->RestoreTabs(ActiveBrowser(), json.c_str(),
                                              "[]", "[]");
  if (!result || std::string(result) == "{}") {
    SetMessage(PhiStr("history.openFailure.message"));
    return;
  }
  selected_.clear();
  LayoutChrome();
  LayoutRows();
  Invalidate();
  if (embedded_ && on_open_) {
    on_open_();  // The tabs opened behind the Library: it steps aside.
  }
}

void PhiHistoryPage::DeleteSelection(bool confirm) {
  std::vector<std::string> ids;
  for (const Row& row : rows_) {
    if (selected_.count(row.Key()) && row.kind != RowKind::kGroup) {
      ids.push_back(row.Key());
    }
  }
  if (ids.empty()) {
    return;
  }
  const bool archives = tab_ == Tab::kArchives;
  if (confirm &&
      !PhiConfirm(controller_ ? controller_->shell_hwnd() : nullptr,
                  PhiStrF(archives ? "history.delete.confirmTitle.archives"
                                   : "history.delete.confirmTitle.visits",
                          {PhiFormatNumber(
                              static_cast<long long>(ids.size()))})
                      .c_str(),
                  PhiStr("history.delete.confirmMessage"),
                  PhiStr("history.delete.confirmButton"))) {
    return;
  }
  if (archives) {
    if (PhiTabArchive* archive = PhiTabArchive::Instance()) {
      archive->Delete(ids);
    }
    selected_.clear();
    LoadArchives();
    return;
  }
  const uint64_t generation = generation_;
  SetMessage(PhiStr("history.selection.deleting"));
  PhiHistoryService::Get().Delete(
      ProfileId(), ids,
      [this, generation](const PhiHistoryDeletion& result) {
        if (result.status != PhiHistoryStatus::kOk) {
          SetMessage(PhiStrF("history.message.deleteFailed",
                             {StatusMessage(result.status)}));
          return;
        }
        selected_.clear();
        message_.clear();
        if (controller_) {
          PhiShowToast(controller_->shell_hwnd(), QueryPalette(),
                       PhiStrF("history.message.deletedCount",
                               {PhiFormatNumber(static_cast<long long>(
                                   result.deleted.size()))}));
        }
        if (generation == generation_) {
          Reload();  // The deletion voids the query's cursor.
        }
      });
}

void PhiHistoryPage::RestoreSelection(const std::string& space_id_in) {
  PhiTabArchive* archive = PhiTabArchive::Instance();
  if (!archive) {
    return;
  }
  std::vector<std::string> ids;
  std::string source_space;
  for (const Row& row : rows_) {
    if (row.kind == RowKind::kArchive && selected_.count(row.Key())) {
      ids.push_back(row.Key());
      if (source_space.empty()) {
        source_space = row.archive.source_space_id;
      }
    }
  }
  if (ids.empty()) {
    return;
  }
  std::string space_id = space_id_in;
  const std::string profile = ProfileId();
  if (space_id.empty()) {
    space_id = source_space;
  }
  if (!archive->SpaceExists(space_id, profile)) {
    // The source Space was deleted: choose another of the same profile.
    const auto spaces = archive->SpacesOf(profile);
    std::vector<std::wstring> names;
    for (const auto& [id, name] : spaces) {
      names.push_back(Wide(name));
    }
    if (names.empty()) {
      SetMessage(PhiStr("history.error.archiveSpaceMissing"));
      return;
    }
    const int chosen = PhiPromptChoose(
        controller_ ? controller_->shell_hwnd() : nullptr,
        PhiStr("history.restore.chooseSpaceTitle"),
        PhiStr("history.error.archiveSpaceMissing"), names, 0,
        PhiStr("history.restore.confirmButton"),
        PhiStr("history.restore.cancelButton"));
    if (chosen < 0) {
      return;
    }
    space_id = spaces[static_cast<size_t>(chosen)].first;
  }
  archive->Restore(ids, space_id,
                   [this](const std::set<std::string>& restored,
                          const std::string& error) {
                     for (const std::string& id : restored) {
                       selected_.erase(id);
                     }
                     if (!error.empty()) {
                       SetMessage(PhiStr(error.c_str()));
                     }
                     if (visible() && tab_ == Tab::kArchives) {
                       LoadArchives();
                     }
                   });
}

void PhiHistoryPage::ClearHistory(int period, bool include_site_data) {
  PhiHistoryService::Get().Clear(
      ProfileId(), period, include_site_data,
      [this](PhiHistoryStatus status) {
        if (status != PhiHistoryStatus::kOk) {
          SetMessage(PhiStrF("history.message.clearFailed",
                             {StatusMessage(status)}));
          return;
        }
        if (controller_) {
          PhiShowToast(controller_->shell_hwnd(), QueryPalette(),
                       PhiStr("history.message.cleared"));
        }
        Reload();
      });
}

void PhiHistoryPage::ClearHistoryDialog() {
  HWND owner = controller_ ? controller_->shell_hwnd() : nullptr;
  // The time range, then the confirmation with the site data checkbox (the
  // Mac's one sheet holds both; Windows asks in two steps).
  const std::vector<std::wstring> periods = {
      PhiStr("history.clear.lastHour"), PhiStr("history.clear.lastDay"),
      PhiStr("history.clear.lastWeek"), PhiStr("history.clear.fourWeeks"),
      PhiStr("history.clear.allTime")};
  const int period = PhiPromptChoose(
      owner, PhiStr("history.clearHistory.title"),
      PhiStr("history.clearHistory.timeRange"), periods, 0,
      PhiStr("history.clearHistory.confirmButton"),
      PhiStr("history.clearHistory.cancelButton"));
  if (period < 0) {
    return;
  }
  bool include = false;
  const std::wstring message = periods[static_cast<size_t>(period)] + L"\n" +
                               PhiStr("history.delete.confirmMessage") +
                               L"\n" +
                               PhiStr("history.clearHistory.includeSiteDataHint");
  const int chosen = PhiAlertWithCheckbox(
      owner, PhiStr("history.clearHistory.title"), message.c_str(),
      {{PhiStr("history.clearHistory.cancelButton"),
        PhiAlertRole::kSecondary},
       {PhiStr("history.clearHistory.confirmButton"),
        PhiAlertRole::kDestructive}},
      PhiStr("history.clearHistory.includeSiteData"), &include,
      /*default_index=*/-1, /*cancel_index=*/0);
  if (chosen != 1) {
    return;
  }
  ClearHistory(period, include);
}

void PhiHistoryPage::ChooseCustomRange() {
  HWND owner = controller_ ? controller_->shell_hwnd() : nullptr;
  const double today = DayStart(NowSeconds());
  std::wstring start =
      DayInput(range_ == Range::kCustom ? custom_begin_ : today);
  if (!PhiPromptText(owner, PhiStr("history.calendar.title.visits"),
                     PhiStr("history.calendar.startDate"), &start)) {
    return;
  }
  std::wstring end = DayInput(range_ == Range::kCustom ? custom_end_ : today);
  if (!PhiPromptText(owner, PhiStr("history.calendar.title.visits"),
                     PhiStr("history.calendar.endDate"), &end)) {
    return;
  }
  double begin_day = 0, end_day = 0;
  if (!ParseDay(Trim(start), &begin_day) || !ParseDay(Trim(end), &end_day) ||
      end_day < begin_day) {
    SetMessage(PhiStr("history.error.invalidDates"));
    return;
  }
  custom_begin_ = begin_day;
  custom_end_ = end_day;
  range_ = Range::kCustom;
  selected_.clear();
  Reload();
}

void PhiHistoryPage::ChooseSource() {
  PhiTabArchive* archive = PhiTabArchive::Instance();
  if (!archive) {
    return;
  }
  HMENU menu = ::CreatePopupMenu();
  ::AppendMenuW(menu, MF_STRING | (source_.empty() ? MF_CHECKED : 0), 1,
                PhiStr("history.archiveFilter.all"));
  ::AppendMenuW(menu, MF_STRING | (source_ == "kiosk" ? MF_CHECKED : 0), 2,
                PhiStr("history.archiveFilter.kiosk"));
  const auto spaces = archive->SpacesOf(ProfileId());
  if (!spaces.empty()) {
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  }
  for (size_t i = 0; i < spaces.size(); ++i) {
    ::AppendMenuW(
        menu, MF_STRING | (source_ == spaces[i].first ? MF_CHECKED : 0),
        static_cast<UINT>(10 + i), Wide(spaces[i].second).c_str());
  }
  POINT anchor = {source_chip_.left, source_chip_.bottom};
  ::ClientToScreen(hwnd(), &anchor);
  const UINT chosen = static_cast<UINT>(PhiTrackPopupMenu(
      menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, anchor.x, anchor.y,
      0, hwnd(), nullptr));
  ::DestroyMenu(menu);
  if (chosen == 0) {
    return;
  }
  source_ = chosen == 1   ? std::string()
            : chosen == 2 ? std::string("kiosk")
                          : spaces[chosen - 10].first;
  selected_.clear();
  LayoutChrome();
  LoadArchives();
}

void PhiHistoryPage::ShowContext(const PhiHistoryVisit& anchor) {
  context_open_ = true;
  context_anchor_ = anchor;
  context_newer_.clear();
  context_older_.clear();
  context_newer_cursor_.clear();
  context_older_cursor_.clear();
  LoadContext(true);
  LoadContext(false);
  RebuildHits();
  Invalidate();
}

void PhiHistoryPage::LoadContext(bool older) {
  PhiHistoryQuery query;
  query.kind = "context";
  query.anchor_visit_id = context_anchor_.id;
  query.end = query_end_ > 0 ? query_end_ : NowSeconds();
  query.older = older;
  query.cursor = older ? context_older_cursor_ : context_newer_cursor_;
  query.limit = kContextLimit;
  const std::string anchor = context_anchor_.id;
  PhiHistoryService::Get().Query(
      ProfileId(), query, [this, older, anchor](const PhiHistoryResults& page) {
        if (!context_open_ || context_anchor_.id != anchor) {
          return;
        }
        if (page.status != PhiHistoryStatus::kOk) {
          SetMessage(StatusMessage(page.status));
          return;
        }
        auto& list = older ? context_older_ : context_newer_;
        list.insert(list.end(), page.visits.begin(), page.visits.end());
        (older ? context_older_cursor_ : context_newer_cursor_) =
            page.next_cursor;
        Invalidate();
      });
}

void PhiHistoryPage::CloseContext() {
  if (!context_open_) {
    return;
  }
  context_open_ = false;
  context_rows_.clear();
  RebuildHits();
  Invalidate();
}

void PhiHistoryPage::ContextMenu(int index, POINT pt) {
  const Row row = rows_[static_cast<size_t>(index)];
  const std::string key = row.Key();
  if (!key.empty() && !selected_.count(key)) {
    selected_.clear();
    if (row.kind != RowKind::kGroup) {
      selected_.insert(key);
    }
    anchor_key_ = key;
    LayoutChrome();
    RebuildHits();
    Invalidate();
  }
  const bool batch = selected_.size() > 1;
  enum : UINT {
    kOpenNewTab = 1,
    kOpenMany,
    kCopy,
    kOnlyHost,
    kAround,
    kToggleGroup,
    kDelete,
    kRestore
  };
  HMENU menu = ::CreatePopupMenu();
  if (!menu) {
    return;
  }
  const std::string host = HostOf(row.Url());
  if (row.kind == RowKind::kArchive) {
    ::AppendMenuW(menu, MF_STRING, kRestore, PhiStr("history.menu.restore"));
    if (!batch) {
      ::AppendMenuW(menu, MF_STRING, kCopy, PhiStr("history.menu.copyLink"));
    }
  } else if (batch) {
    ::AppendMenuW(menu, MF_STRING, kOpenMany,
                  PhiStrF("history.menu.openSelectedInNewTabs",
                          {PhiFormatNumber(
                              static_cast<long long>(selected_.size()))})
                      .c_str());
  } else {
    ::AppendMenuW(menu, MF_STRING, kOpenNewTab,
                  PhiStr("history.menu.openInNewTab"));
    ::AppendMenuW(menu, MF_STRING, kCopy, PhiStr("history.menu.copyLink"));
    if (!host.empty()) {
      ::AppendMenuW(
          menu, MF_STRING, kOnlyHost,
          PhiStrF("history.menu.showOnlyHost", {Wide(host)}).c_str());
    }
    if (row.kind == RowKind::kGroup) {
      ::AppendMenuW(
          menu, MF_STRING, kToggleGroup,
          expanded_.count(row.group.id)
              ? std::wstring(PhiStr("history.menu.hideVisits")).c_str()
              : PhiStrF("history.menu.showAllVisits",
                        {PhiFormatNumber(
                            static_cast<long long>(row.group.count))})
                    .c_str());
    } else {
      ::AppendMenuW(menu, MF_STRING, kAround,
                    PhiStr("history.menu.showVisitsAround"));
    }
  }
  if (row.kind != RowKind::kGroup || batch) {
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, kDelete, PhiStr("history.menu.delete"));
  }
  POINT screen = pt;
  ::ClientToScreen(hwnd(), &screen);
  const UINT chosen = static_cast<UINT>(PhiTrackPopupMenu(
      menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
      screen.x, screen.y, 0, hwnd(), nullptr));
  ::DestroyMenu(menu);
  switch (chosen) {
    case kOpenNewTab:
      OpenUrl(row.Url(), /*new_tab=*/true);
      break;
    case kOpenMany:
      OpenSelection();
      break;
    case kCopy:
      CopyToClipboard(hwnd(), Wide(row.Url()));
      break;
    case kOnlyHost:
      host_input_ = Wide(host);
      host_ = host;
      host_invalid_ = false;
      if (website_.hwnd) {
        ::SetWindowTextW(website_.hwnd, host_input_.c_str());
      }
      StopTimer(filter_timer_);
      selected_.clear();
      Reload();
      break;
    case kAround:
      ShowContext(row.visit);
      break;
    case kToggleGroup:
      ExpandGroup(row.group.id);
      break;
    case kDelete:
      DeleteSelection(/*confirm=*/true);
      break;
    case kRestore:
      RestoreSelection(std::string());
      break;
    default:
      break;
  }
}

void PhiHistoryPage::ClickRow(int index, POINT pt, bool ctrl, bool shift) {
  const Row& row = rows_[static_cast<size_t>(index)];
  const std::string key = row.Key();
  if (row.kind == RowKind::kGroup) {
    // The disclosure (or the count) expands the group; the rest opens it.
    if (::PtInRect(&row.twisty, pt) || ::PtInRect(&row.check, pt)) {
      ExpandGroup(row.group.id);
    } else {
      OpenUrl(row.Url(), ctrl);
    }
    return;
  }
  const RECT check_hit = {row.check.left - Scaled(6), row.bounds.top,
                          row.check.right + Scaled(6), row.bounds.bottom};
  if (::PtInRect(&check_hit, pt) || ctrl) {
    ToggleSelection(key);
  } else if (shift && !anchor_key_.empty()) {
    int anchor = -1;
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (rows_[i].Key() == anchor_key_) {
        anchor = static_cast<int>(i);
      }
    }
    if (anchor >= 0) {
      for (int i = std::min(anchor, index); i <= std::max(anchor, index);
           ++i) {
        const Row& between = rows_[static_cast<size_t>(i)];
        if (between.kind != RowKind::kDay && between.kind != RowKind::kGroup &&
            selected_.size() < kMaxSelection) {
          selected_.insert(between.Key());
        }
      }
    }
  } else if (!selected_.empty()) {
    // In selection mode a click toggles, as the Mac's checkbox list does.
    ToggleSelection(key);
  } else if (row.kind == RowKind::kArchive) {
    ToggleSelection(key);
  } else {
    OpenUrl(row.Url(), /*new_tab=*/false);
    return;
  }
  LayoutChrome();
  RebuildHits();
  Invalidate();
}

void PhiHistoryPage::OnMouseDown(int hit, POINT pt) {
  ::SetFocus(hwnd());
  const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
  const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
  const int key =
      hit >= 0 && hit < static_cast<int>(hits().size())
          ? hits()[static_cast<size_t>(hit)].key
          : RowAt(pt);
  if (context_open_) {
    if (key == kKeyCtxClose || !::PtInRect(&context_card_, pt)) {
      CloseContext();
    } else if (key == kKeyCtxEarlier) {
      LoadContext(true);
    } else if (key == kKeyCtxLater) {
      LoadContext(false);
    } else if (key >= kKeyCtxRow) {
      const size_t i = static_cast<size_t>(key - kKeyCtxRow);
      if (i < context_rows_.size()) {
        const std::string url = context_rows_[i].second;
        CloseContext();
        OpenUrl(url, ctrl);
      }
    }
    return;
  }
  switch (key) {
    case kKeyTabVisits:
    case kKeyTabArchives: {
      const bool archives = key == kKeyTabArchives;
      if (controller_ && controller_->framework() && ActiveBrowser() &&
          archives != (tab_ == Tab::kArchives)) {
        // The route decides the tab: the Mac's chrome://history/archived.
        // Embedded in the Library there is no History tab to route.
        if (!embedded_) {
          controller_->framework()->Navigate(
              ActiveBrowser(),
              archives ? "chrome://history/archived" : "chrome://history/");
        }
        tab_ = archives ? Tab::kArchives : Tab::kVisits;
        selected_.clear();
        Reload();
      }
      return;
    }
    case kKeyClear:
      ClearHistoryDialog();
      return;
    case kKeyRefresh:
      Reload();
      return;
    case kKeyGroup:
      grouped_ = !grouped_;
      selected_.clear();
      Reload();
      return;
    case kKeySource:
      ChooseSource();
      return;
    case kKeySelOpen:
      OpenSelection();
      return;
    case kKeySelDelete:
      DeleteSelection(/*confirm=*/true);
      return;
    case kKeySelClear:
      selected_.clear();
      LayoutChrome();
      RebuildHits();
      Invalidate();
      return;
    default:
      break;
  }
  if (key <= kKeyChip0 && key > kKeyChip0 - 5) {
    const int index = kKeyChip0 - key;
    if (index == 4) {
      ChooseCustomRange();
    } else {
      range_ = static_cast<Range>(index);
      selected_.clear();
      Reload();
    }
    return;
  }
  const int row = RowAt(pt);
  if (row >= 0 && rows_[static_cast<size_t>(row)].kind != RowKind::kDay) {
    ClickRow(row, pt, ctrl, shift);
  }
}

void PhiHistoryPage::OnWheel(int delta, POINT) {
  const int before = scroll_;
  scroll_ -= delta / 2;
  ClampScroll();
  if (scroll_ == before) {
    return;
  }
  LayoutRows();
  Invalidate();
}

bool PhiHistoryPage::OnKey(WPARAM key) {
  if (key == VK_DELETE && !selected_.empty()) {
    DeleteSelection(/*confirm=*/true);
    return true;
  }
  if (key == 'A' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
    SelectAll();
    return true;
  }
  if (key == VK_F5) {
    Reload();
    return true;
  }
  return PhiPanel::OnKey(key);
}

void PhiHistoryPage::OnEscape() {
  if (context_open_) {
    CloseContext();
  } else if (!selected_.empty()) {
    selected_.clear();
    LayoutChrome();
    RebuildHits();
    Invalidate();
  }
}

void PhiHistoryPage::OnTimerFired(UINT_PTR id) {
  if (id != filter_timer_) {
    return;
  }
  StopTimer(filter_timer_);
  // The fields settled: apply them.
  keyword_ = FieldText(search_.hwnd);
  host_input_ = Trim(FieldText(website_.hwnd));
  host_ = host_input_.empty() ? std::string()
                              : PhiHistoryService::Get().NormalizeHost(
                                    base::WideToUTF8(host_input_));
  host_invalid_ = !host_input_.empty() && host_.empty();
  selected_.clear();
  Reload();
}

LRESULT PhiHistoryPage::OnMessage(UINT message,
                                  WPARAM wparam,
                                  LPARAM lparam,
                                  bool* handled) {
  switch (message) {
    case WM_RBUTTONUP: {
      const POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      const int row = context_open_ ? -1 : RowAt(pt);
      *handled = true;
      if (row >= 0 && rows_[static_cast<size_t>(row)].kind != RowKind::kDay) {
        ContextMenu(row, pt);
      }
      return 0;
    }
    case WM_MBUTTONUP: {
      const POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      const int row = context_open_ ? -1 : RowAt(pt);
      *handled = true;
      if (row >= 0 && rows_[static_cast<size_t>(row)].kind != RowKind::kDay &&
          rows_[static_cast<size_t>(row)].kind != RowKind::kArchive) {
        OpenUrl(rows_[static_cast<size_t>(row)].Url(), /*new_tab=*/true);
      }
      return 0;
    }
    case WM_COMMAND:
      if (HIWORD(wparam) == EN_CHANGE &&
          (LOWORD(wparam) == static_cast<WORD>(kSearchId) ||
           LOWORD(wparam) == static_cast<WORD>(kWebsiteId))) {
        *handled = true;
        StartTimer(filter_timer_, kFilterDelayMs);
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

// --- Paint ------------------------------------------------------------------

const std::vector<unsigned char>* PhiHistoryPage::Favicon(
    const std::string& url,
    int* width,
    int* height) {
  const std::string host = HostOf(url);
  if (host.empty()) {
    return nullptr;
  }
  auto it = favicons_.find(host);
  if (it == favicons_.end()) {
    if (favicon_misses_.count(host) || !controller_ ||
        !controller_->framework() || !ActiveBrowser()) {
      return nullptr;
    }
    int w = 0, h = 0;
    const unsigned char* pixels = controller_->framework()->FaviconForUrlBgra(
        ActiveBrowser(), url.c_str(), &w, &h);
    if (!pixels || w <= 0 || h <= 0) {
      favicon_misses_.insert(host);
      return nullptr;
    }
    // SAFETY: FaviconForUrlBgra reports the size of the buffer it returned.
    const auto span = UNSAFE_BUFFERS(base::span<const unsigned char>(
        pixels, static_cast<size_t>(w) * static_cast<size_t>(h) * 4));
    Icon icon;
    icon.bgra.assign(span.begin(), span.end());
    icon.width = w;
    icon.height = h;
    it = favicons_.emplace(host, std::move(icon)).first;
  }
  *width = it->second.width;
  *height = it->second.height;
  return &it->second.bgra;
}

void PhiHistoryPage::PaintChip(HDC dc,
                               const RECT& bounds,
                               const std::wstring& text,
                               bool on,
                               const PhiPalette& palette) {
  if (::IsRectEmpty(&bounds)) {
    return;
  }
  PhiFillRoundRectAA(dc, bounds, Scaled(6),
                     on ? palette.hover_strong : palette.hover);
  PhiStrokeRoundRectAA(dc, bounds, Scaled(6),
                       on ? palette.accent : palette.border, 1);
  RECT text_rc = bounds;
  HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
  ::SetTextColor(dc, on ? palette.label : palette.label_dim);
  ::DrawTextW(dc, text.c_str(), -1, &text_rc,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
  ::SelectObject(dc, prev);
}

void PhiHistoryPage::PaintHeader(HDC dc,
                                 const PhiPalette& palette,
                                 const RECT& rc) {
  const int pad = Scaled(kPagePad);
  RECT title_rc = {rc.left + pad, rc.top, rc.left + pad + Scaled(110),
                   rc.top + Scaled(kHeaderHeight)};
  HGDIOBJ prev_font = ::SelectObject(dc, fonts().Get(kTitleSize, FW_SEMIBOLD));
  ::SetTextColor(dc, palette.label);
  ::DrawTextW(dc, PhiStr("history.title"), -1, &title_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
  ::SelectObject(dc, prev_font);
  if (Unavailable()) {
    return;
  }
  // The Visits / Archived segments.
  RECT segment = {tab_visits_.left, tab_visits_.top, tab_archives_.right,
                  tab_visits_.bottom};
  PhiFillRoundRectAA(dc, segment, Scaled(6), palette.hover);
  PhiStrokeRoundRectAA(dc, segment, Scaled(6), palette.border, 1);
  for (const auto& [bounds, key, on] :
       {std::tuple{tab_visits_, "history.tab.visits", tab_ == Tab::kVisits},
        std::tuple{tab_archives_, "history.tab.archives",
                   tab_ == Tab::kArchives}}) {
    RECT inner = bounds;
    ::InflateRect(&inner, -Scaled(2), -Scaled(2));
    if (on) {
      PhiFillRoundRectAA(dc, inner, Scaled(5), palette.window_bg);
      PhiStrokeRoundRectAA(dc, inner, Scaled(5), palette.border, 1);
    }
    HGDIOBJ prev = ::SelectObject(
        dc, fonts().Get(kRowSize, on ? FW_SEMIBOLD : FW_NORMAL));
    ::SetTextColor(dc, on ? palette.label : palette.label_dim);
    RECT text_rc = bounds;
    ::DrawTextW(dc, PhiStr(key), -1, &text_rc,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, prev);
  }
  PaintChip(dc, clear_button_, PhiStr("history.clearHistory.openButton"),
            false, palette);
  if (!::IsRectEmpty(&refresh_pill_)) {
    PaintChip(dc, refresh_pill_, PhiStr("history.refreshSuggestion"), true,
              palette);
  }
  for (Field* field : {&search_, &website_}) {
    if (field->hwnd) {
      PhiFillRoundRectAA(dc, field->box, Scaled(6), palette.hover_strong);
      PhiStrokeRoundRectAA(dc, field->box, Scaled(6),
                           field == &website_ && host_invalid_
                               ? RGB(0xD7, 0x3A, 0x3A)
                               : palette.border,
                           1);
      if (field->ground != palette.hover_strong) {
        ::InvalidateRect(field->hwnd, nullptr, FALSE);
      }
    }
  }
  for (int i = 0; i < 5; ++i) {
    std::wstring label = PhiStr(kRangeKeys[i]);
    if (i == 4 && range_ == Range::kCustom) {
      label = DateText(custom_begin_, DATE_SHORTDATE) + L" – " +
              DateText(custom_end_, DATE_SHORTDATE);
    }
    PaintChip(dc, chips_[i], label, static_cast<int>(range_) == i, palette);
  }
  PaintChip(dc, group_chip_, PhiStr("history.options.groupVisits"), grouped_,
            palette);
  if (!::IsRectEmpty(&source_chip_)) {
    std::wstring label = PhiStr("history.archiveFilter.all");
    if (source_ == "kiosk") {
      label = PhiStr("history.archiveFilter.kiosk");
    } else if (!source_.empty() && PhiTabArchive::Instance()) {
      for (const auto& [id, name] :
           PhiTabArchive::Instance()->SpacesOf(ProfileId())) {
        if (id == source_) {
          label = Wide(name);
        }
      }
    }
    PaintChip(dc, source_chip_, label + L" ▾", !source_.empty(), palette);
  }
  if (!selected_.empty()) {
    RECT count_rc = {sel_open_.left - Scaled(160), sel_open_.top,
                     sel_open_.left - Scaled(8), sel_open_.bottom};
    HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kDimSize, FW_SEMIBOLD));
    ::SetTextColor(dc, palette.label);
    ::DrawTextW(dc,
                PhiStrF("history.selection.count",
                        {PhiFormatNumber(
                            static_cast<long long>(selected_.size()))})
                    .c_str(),
                -1, &count_rc,
                DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, prev);
    PaintChip(dc, sel_open_,
              PhiStr(tab_ == Tab::kVisits ? "history.selection.open"
                                          : "history.selection.restore"),
              true, palette);
    PaintChip(dc, sel_delete_, PhiStr("history.delete.confirmButton"), false,
              palette);
    PaintChip(dc, sel_clear_, L"✕", false, palette);
  }
  // A hairline under the filter bar.
  RECT rule = {rc.left + pad,
               rc.top + Scaled(kHeaderHeight) + Scaled(kFilterHeight) - 1,
               rc.right - pad,
               rc.top + Scaled(kHeaderHeight) + Scaled(kFilterHeight)};
  HBRUSH line = ::CreateSolidBrush(palette.separator);
  ::FillRect(dc, &rule, line);
  ::DeleteObject(line);
  if (!message_.empty()) {
    RECT msg_rc = {rc.left + pad, rule.bottom, rc.right - pad,
                   rule.bottom + Scaled(kMessageHeight)};
    HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
    ::SetTextColor(dc, palette.label_dim);
    ::DrawTextW(dc, message_.c_str(), -1, &msg_rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                    DT_END_ELLIPSIS);
    ::SelectObject(dc, prev);
  }
}

void PhiHistoryPage::PaintRow(HDC dc,
                              const Row& row,
                              const PhiPalette& palette) {
  const int mid = (row.bounds.top + row.bounds.bottom) / 2;
  if (row.kind == RowKind::kDay) {
    RECT text_rc = {row.bounds.left + Scaled(4), row.bounds.top + Scaled(6),
                    row.bounds.right, row.bounds.bottom};
    HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kDimSize, FW_SEMIBOLD));
    ::SetTextColor(dc, palette.label_dim);
    ::DrawTextW(dc, row.label.c_str(), -1, &text_rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, prev);
    return;
  }
  const bool is_selected = selected_.count(row.Key()) > 0;
  if (is_selected) {
    PhiFillRoundRectAA(dc, row.bounds, Scaled(kRowRadius),
                       palette.hover_strong);
  }
  // The checkbox (a group row's is its disclosure).
  if (row.kind == RowKind::kGroup) {
    HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kRowSize, FW_NORMAL));
    ::SetTextColor(dc, palette.label_dim);
    RECT twisty = row.check;
    ::DrawTextW(dc, expanded_.count(row.group.id) ? L"▾" : L"▸", -1,
                &twisty, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, prev);
  } else {
    PhiFillRoundRectAA(dc, row.check, Scaled(3),
                       is_selected ? palette.accent : palette.window_bg);
    PhiStrokeRoundRectAA(dc, row.check, Scaled(3),
                         is_selected ? palette.accent : palette.border, 1);
    if (is_selected) {
      HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kDimSize, FW_SEMIBOLD));
      ::SetTextColor(dc, RGB(0xFF, 0xFF, 0xFF));
      RECT tick = row.check;
      ::DrawTextW(dc, L"✓", -1, &tick,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      ::SelectObject(dc, prev);
    }
  }
  int x = row.check.right + Scaled(12);
  // The time.
  const double time =
      row.kind == RowKind::kArchive
          ? static_cast<double>(row.archive.archived_at_ms) / 1000.0
          : (row.kind == RowKind::kGroup ? row.group.latest.time
                                         : row.visit.time);
  RECT time_rc = {x, row.bounds.top, x + Scaled(56), row.bounds.bottom};
  HGDIOBJ prev_font = ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label_tertiary);
  ::DrawTextW(dc, TimeText(time).c_str(), -1, &time_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  x = time_rc.right;
  // Favicon(s) and title(s).
  std::vector<std::string> urls;
  std::wstring title;
  std::wstring trailing;
  if (row.kind == RowKind::kArchive) {
    for (const auto& member : row.archive.members) {
      urls.push_back(member.url);
      title += (title.empty() ? L"" : L"  |  ") +
               Wide(!member.title.empty() ? member.title : member.url);
    }
    std::wstring space = Wide(row.archive.source_space_name);
    PhiTabArchive* archive = PhiTabArchive::Instance();
    if (archive && !archive->SpaceExists(row.archive.source_space_id,
                                         row.archive.source_profile_id)) {
      space = PhiStrF("history.archive.deletedSpaceName", {space});
    }
    trailing = space;
    if (row.archive.from_kiosk) {
      trailing = PhiStr("history.archiveFilter.kiosk") +
                 std::wstring(L" · ") + trailing;
    }
  } else {
    const PhiHistoryVisit& visit =
        row.kind == RowKind::kGroup ? row.group.latest : row.visit;
    urls.push_back(visit.url);
    title = Wide(!visit.title.empty() ? visit.title : visit.url);
    trailing = Wide(HostOf(visit.url));
  }
  const int icon_px = Scaled(kIconSize);
  for (const std::string& url : urls) {
    RECT icon = {x, mid - icon_px / 2, x + icon_px, mid + icon_px / 2};
    int w = 0, h = 0;
    if (const std::vector<unsigned char>* bgra = Favicon(url, &w, &h)) {
      PhiDrawBgra(dc, icon, bgra->data(), w, h);
    } else {
      PhiFillRoundRectAA(dc, icon, Scaled(4), palette.hover);
    }
    x = icon.right + Scaled(6);
  }
  x += Scaled(4);
  const int width = row.bounds.right - x;
  int trailing_w = std::min(Scaled(240), width / 3);
  int count_w = 0;
  if (row.kind == RowKind::kGroup && row.group.count > 1) {
    count_w = Scaled(84);
  }
  RECT title_rc = {x, row.bounds.top,
                   row.bounds.right - trailing_w - count_w - Scaled(12),
                   row.bounds.bottom};
  ::SelectObject(dc, fonts().Get(kRowSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label);
  ::DrawTextW(dc, title.c_str(), -1, &title_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
  if (count_w) {
    RECT pill = {title_rc.right + Scaled(6), mid - Scaled(10),
                 title_rc.right + Scaled(6) + count_w - Scaled(12),
                 mid + Scaled(10)};
    PhiFillRoundRectAA(dc, pill, Scaled(10), palette.hover);
    ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
    ::SetTextColor(dc, palette.label_dim);
    ::DrawTextW(dc,
                PhiStrF("history.list.visitCount",
                        {PhiFormatNumber(
                            static_cast<long long>(row.group.count))})
                    .c_str(),
                -1, &pill,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  }
  RECT trailing_rc = {row.bounds.right - trailing_w, row.bounds.top,
                      row.bounds.right - Scaled(8), row.bounds.bottom};
  ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label_dim);
  ::DrawTextW(dc, trailing.c_str(), -1, &trailing_rc,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                  DT_NOPREFIX);
  ::SelectObject(dc, prev_font);
}

void PhiHistoryPage::PaintContext(HDC dc, const PhiPalette& palette) {
  const RECT body = BodyRect();
  const int width = std::min(Scaled(600), static_cast<int>(
                                              (body.right - body.left) * 9 /
                                              10));
  const int height = std::min(Scaled(520), static_cast<int>(
                                               (body.bottom - body.top) - 20));
  const int left = (body.left + body.right - width) / 2;
  context_card_ = {left, body.top + Scaled(10), left + width,
                   body.top + Scaled(10) + height};
  PhiFillRoundRectAA(dc, context_card_, Scaled(10), palette.window_bg);
  PhiStrokeRoundRectAA(dc, context_card_, Scaled(10), palette.border, 1);
  const int pad = Scaled(16);
  RECT title_rc = {context_card_.left + pad, context_card_.top + Scaled(8),
                   context_card_.right - Scaled(40),
                   context_card_.top + Scaled(32)};
  HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kRowSize, FW_SEMIBOLD));
  ::SetTextColor(dc, palette.label);
  ::DrawTextW(dc, PhiStr("history.context.title"), -1, &title_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  RECT sub_rc = {title_rc.left, title_rc.bottom, title_rc.right,
                 title_rc.bottom + Scaled(18)};
  ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
  ::SetTextColor(dc, palette.label_dim);
  ::DrawTextW(dc, PhiStr("history.context.subtitle"), -1, &sub_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
  context_close_ = {context_card_.right - Scaled(34),
                    context_card_.top + Scaled(10),
                    context_card_.right - Scaled(10),
                    context_card_.top + Scaled(34)};
  RECT close_text = context_close_;
  ::DrawTextW(dc, L"✕", -1, &close_text,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  int y = sub_rc.bottom + Scaled(6);
  const int row_h = Scaled(26);
  context_later_ = {context_card_.left + pad, y, context_card_.right - pad,
                    y + row_h};
  if (!context_newer_cursor_.empty()) {
    RECT text = context_later_;
    ::SetTextColor(dc, palette.accent);
    ::DrawTextW(dc, PhiStr("history.context.showLater"), -1, &text,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    y += row_h;
  } else {
    ::SetRectEmpty(&context_later_);
  }
  // Newest at the top: the newer visits reversed, the anchor, the older.
  std::vector<std::pair<const PhiHistoryVisit*, bool>> list;
  for (auto it = context_newer_.rbegin(); it != context_newer_.rend(); ++it) {
    list.emplace_back(&*it, false);
  }
  list.emplace_back(&context_anchor_, true);
  for (const PhiHistoryVisit& visit : context_older_) {
    list.emplace_back(&visit, false);
  }
  context_rows_.clear();
  const int bottom_limit = context_card_.bottom - Scaled(8) - row_h;
  for (const auto& [visit, anchor] : list) {
    if (y + row_h > bottom_limit) {
      break;
    }
    RECT row = {context_card_.left + Scaled(8), y,
                context_card_.right - Scaled(8), y + row_h};
    if (anchor) {
      PhiFillRoundRectAA(dc, row, Scaled(5), palette.hover_strong);
    }
    RECT time_rc = {row.left + Scaled(8), row.top, row.left + Scaled(64),
                    row.bottom};
    ::SetTextColor(dc, palette.label_tertiary);
    ::DrawTextW(dc, TimeText(visit->time).c_str(), -1, &time_rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RECT text_rc = {time_rc.right, row.top, row.right - Scaled(8), row.bottom};
    ::SetTextColor(dc, palette.label);
    const std::wstring text =
        Wide(!visit->title.empty() ? visit->title : visit->url) + L"  ·  " +
        Wide(HostOf(visit->url));
    ::DrawTextW(dc, text.c_str(), -1, &text_rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                    DT_END_ELLIPSIS);
    context_rows_.emplace_back(row, visit->url);
    y += row_h;
  }
  context_earlier_ = {context_card_.left + pad, y, context_card_.right - pad,
                      y + row_h};
  if (!context_older_cursor_.empty()) {
    RECT text = context_earlier_;
    ::SetTextColor(dc, palette.accent);
    ::DrawTextW(dc, PhiStr("history.context.showEarlier"), -1, &text,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  } else {
    ::SetRectEmpty(&context_earlier_);
  }
  ::SelectObject(dc, prev);
}

void PhiHistoryPage::Paint(HDC dc, const RECT&) {
  if (!controller_) {
    return;
  }
  RECT rc = {};
  ::GetClientRect(hwnd(), &rc);
  const PhiPalette palette = QueryPalette();
  HBRUSH ground = ::CreateSolidBrush(palette.window_bg);
  ::FillRect(dc, &rc, ground);
  ::DeleteObject(ground);
  ::SetBkMode(dc, TRANSPARENT);
  PaintHeader(dc, palette, rc);

  const RECT body = BodyRect();
  if (rows_.empty()) {
    // The empty states: unavailable, loading, nothing, no match.
    const char* title_key = nullptr;
    const char* message_key = nullptr;
    if (Unavailable()) {
      title_key = "history.unavailable.title";
      message_key = "history.unavailable.message";
    } else if (loading_) {
      title_key = nullptr;
    } else if (load_failed_) {
      title_key = "history.loadError.title";
    } else if (!Trim(keyword_).empty() || !host_.empty() ||
               range_ != Range::kAll ||
               (tab_ == Tab::kArchives && !source_.empty())) {
      title_key = "history.noResults.title";
      message_key =
          host_.empty() ? nullptr : "history.noResults.websiteFilterHint";
    } else {
      title_key = tab_ == Tab::kVisits ? "history.empty.title.visits"
                                       : "history.empty.title.archives";
      message_key = tab_ == Tab::kVisits ? "history.empty.message.visits"
                                         : "history.empty.message.archives";
    }
    if (title_key) {
      const int mid = (body.top + body.bottom) / 2;
      RECT title_rc = {body.left, mid - Scaled(24), body.right, mid};
      HGDIOBJ prev = ::SelectObject(dc, fonts().Get(kRowSize + 2, FW_SEMIBOLD));
      ::SetTextColor(dc, palette.label_dim);
      ::DrawTextW(dc, PhiStr(title_key), -1, &title_rc,
                  DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
      if (message_key) {
        RECT msg_rc = {body.left, mid + Scaled(4), body.right,
                       mid + Scaled(28)};
        ::SelectObject(dc, fonts().Get(kDimSize, FW_NORMAL));
        ::SetTextColor(dc, palette.label_tertiary);
        ::DrawTextW(dc, PhiStr(message_key), -1, &msg_rc,
                    DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
      }
      ::SelectObject(dc, prev);
    }
    return;
  }
  HRGN clip = ::CreateRectRgnIndirect(&body);
  ::SelectClipRgn(dc, clip);
  for (const Row& row : rows_) {
    if (row.bounds.bottom < body.top || row.bounds.top > body.bottom) {
      continue;
    }
    PaintRow(dc, row, palette);
  }
  ::SelectClipRgn(dc, nullptr);
  ::DeleteObject(clip);
  if (context_open_) {
    PaintContext(dc, palette);
    RebuildHits();
  }
}

// --- The rig ------------------------------------------------------------------

base::DictValue PhiHistoryPage::StateForTest() const {
  base::DictValue out;
  out.Set("mounted", visible());
  out.Set("hwnd", static_cast<double>(reinterpret_cast<uintptr_t>(hwnd())));
  out.Set("tab", tab_ == Tab::kVisits ? "visits" : "archives");
  out.Set("profileId", ProfileId());
  out.Set("unavailable", Unavailable());
  out.Set("keyword", base::WideToUTF8(keyword_));
  out.Set("host", host_);
  out.Set("hostInvalid", host_invalid_);
  out.Set("range", kRangeNames[static_cast<int>(range_)]);
  out.Set("grouped", grouped_);
  out.Set("source", source_);
  out.Set("loading", loading_);
  out.Set("loadFailed", load_failed_);
  out.Set("nextCursor", next_cursor_);
  // The range the last query asked for (seconds since 1970).
  out.Set("queryBegin", query_begin_);
  out.Set("queryEnd", query_end_);
  out.Set("message", base::WideToUTF8(message_));
  out.Set("newActivity", new_activity_);
  base::ListValue rows;
  int visits = 0, groups = 0, archives = 0, days = 0;
  for (const Row& row : rows_) {
    base::DictValue item;
    switch (row.kind) {
      case RowKind::kDay:
        ++days;
        item.Set("kind", "day");
        item.Set("label", base::WideToUTF8(row.label));
        item.Set("day", row.day);
        break;
      case RowKind::kVisit:
      case RowKind::kGroupVisit:
        ++visits;
        item.Set("kind",
                 row.kind == RowKind::kVisit ? "visit" : "groupVisit");
        item.Set("id", row.visit.id);
        item.Set("url", row.visit.url);
        item.Set("title", row.visit.title);
        item.Set("time", row.visit.time);
        break;
      case RowKind::kGroup:
        ++groups;
        item.Set("kind", "group");
        item.Set("id", row.group.id);
        item.Set("url", row.group.latest.url);
        item.Set("count", row.group.count);
        break;
      case RowKind::kArchive: {
        ++archives;
        item.Set("kind", "archive");
        item.Set("id", row.archive.id);
        item.Set("spaceId", row.archive.source_space_id);
        item.Set("fromKiosk", row.archive.from_kiosk);
        base::ListValue urls;
        for (const auto& member : row.archive.members) {
          urls.Append(member.url);
        }
        item.Set("urls", std::move(urls));
        item.Set("splitLayout", row.archive.split_layout);
        break;
      }
      default:
        continue;
    }
    item.Set("selected", selected_.count(row.Key()) > 0);
    rows.Append(std::move(item));
  }
  out.Set("rows", std::move(rows));
  out.Set("visitRows", visits);
  out.Set("groupRows", groups);
  out.Set("archiveRows", archives);
  out.Set("dayRows", days);
  out.Set("selectedCount", static_cast<int>(selected_.size()));
  base::DictValue context;
  context.Set("open", context_open_);
  context.Set("anchor", context_anchor_.id);
  context.Set("newer", static_cast<int>(context_newer_.size()));
  context.Set("older", static_cast<int>(context_older_.size()));
  out.Set("context", std::move(context));
  return out;
}

bool PhiHistoryPage::ActForTest(const std::string& action,
                                const base::DictValue& params,
                                std::string* error) {
  const auto text = [&](const char* key) {
    const std::string* value = params.FindString(key);
    return value ? *value : std::string();
  };
  if (action == "filter") {
    // {keyword?, host?, range?, begin?, end? (YYYY-MM-DD), grouped?, source?}
    if (params.FindString("keyword")) {
      keyword_ = Wide(text("keyword"));
      if (search_.hwnd) {
        ::SetWindowTextW(search_.hwnd, keyword_.c_str());
      }
    }
    if (params.FindString("host")) {
      host_input_ = Wide(text("host"));
      if (website_.hwnd) {
        ::SetWindowTextW(website_.hwnd, host_input_.c_str());
      }
      host_ = host_input_.empty() ? std::string()
                                  : PhiHistoryService::Get().NormalizeHost(
                                        text("host"));
      host_invalid_ = !host_input_.empty() && host_.empty();
    }
    if (params.FindString("range")) {
      const std::string name = text("range");
      int index = -1;
      for (int i = 0; i < 5; ++i) {
        if (name == kRangeNames[i]) {
          index = i;
        }
      }
      if (index < 0) {
        *error = "invalid_payload";
        return false;
      }
      if (index == 4) {
        if (!ParseDay(Wide(text("begin")), &custom_begin_) ||
            !ParseDay(Wide(text("end")), &custom_end_)) {
          *error = "invalid_payload";
          return false;
        }
      }
      range_ = static_cast<Range>(index);
    }
    if (std::optional<bool> grouped = params.FindBool("grouped")) {
      grouped_ = *grouped;
    }
    if (params.FindString("source")) {
      source_ = text("source");
    }
    StopTimer(filter_timer_);
    selected_.clear();
    LayoutChrome();
    Reload();
    return true;
  }
  if (action == "refresh") {
    Reload();
    return true;
  }
  if (action == "select") {
    // {ids: [...]} or {all: true}; replaces the selection.
    if (params.FindBool("all").value_or(false)) {
      SelectAll();
      return true;
    }
    selected_.clear();
    if (const base::ListValue* ids = params.FindList("ids")) {
      for (const base::Value& id : *ids) {
        if (id.is_string() && selected_.size() < kMaxSelection) {
          selected_.insert(id.GetString());
        }
      }
    }
    LayoutChrome();
    RebuildHits();
    Invalidate();
    return true;
  }
  if (action == "delete") {
    DeleteSelection(/*confirm=*/false);
    return true;
  }
  if (action == "open") {
    OpenSelection();
    return true;
  }
  if (action == "restore") {
    RestoreSelection(text("spaceId"));
    return true;
  }
  if (action == "clear") {
    ClearHistory(params.FindInt("period").value_or(0),
                 params.FindBool("includeSiteData").value_or(false));
    return true;
  }
  if (action == "expand") {
    ExpandGroup(text("groupId"));
    return true;
  }
  if (action == "context") {
    for (const Row& row : rows_) {
      if (row.Key() == text("visitId") && row.kind != RowKind::kArchive) {
        ShowContext(row.visit);
        return true;
      }
    }
    *error = "unknown_visit";
    return false;
  }
  if (action == "closeContext") {
    CloseContext();
    return true;
  }
  *error = "invalid_payload";
  return false;
}

}  // namespace phi_client
