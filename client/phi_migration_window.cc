// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_migration_window.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <utility>

#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_dwrite.h"
#include "client/phi_fluent.h"
#include "client/phi_i18n.h"
#include "client/phi_menu_paint.h"
#include "client/phi_pop_animation.h"
#include "client/phi_popup_chrome.h"
#include "client/phi_uia.h"

namespace phi_client {

namespace {

constexpr wchar_t kClassName[] = L"PhiMigrationWindow";

// The import window's frame (phi_import_window.cc): same width, padding and
// footer, so the two Arc doors look alike. The height is the content's, up
// to kMaxHeightDip; past that the list scrolls and the rest stays put.
constexpr int kWidthDip = 520;
constexpr int kMaxHeightDip = 720;
constexpr int kPadDip = 32;
constexpr int kRowDip = 32;
constexpr int kIndentDip = 28;
constexpr int kCheckDip = 18;
constexpr int kDotDip = 12;
constexpr int kGapDip = 16;
constexpr int kButtonHeightDip = 32;
constexpr int kWheelStepDip = 48;
// The list shows at least this many rows before the window stops growing.
constexpr int kMinListRows = 3;
constexpr int kKeyStride = 100000;
constexpr int kRowStride = 1000;

PhiMigrationWindow* g_window = nullptr;

std::wstring W(const std::string& s) {
  return base::UTF8ToWide(s);
}

// Arc's window theme colour ("#rrggbb"), or false.
bool ParseHex(const std::string& hex, COLORREF* out) {
  if (hex.size() != 7 || hex[0] != '#') {
    return false;
  }
  unsigned value = 0;
  for (size_t i = 1; i < 7; ++i) {
    const char c = hex[i];
    value <<= 4;
    if (c >= '0' && c <= '9') {
      value |= static_cast<unsigned>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      value |= static_cast<unsigned>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      value |= static_cast<unsigned>(c - 'A' + 10);
    } else {
      return false;
    }
  }
  *out = RGB((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
  return true;
}

const char* ResultToken(PhiMigrationStartResult result) {
  switch (result) {
    case PhiMigrationStartResult::kStarted:
      return "";
    case PhiMigrationStartResult::kCancelled:
      return "cancelled";
    case PhiMigrationStartResult::kBusy:
      return "busy";
    case PhiMigrationStartResult::kStale:
      return "stale";
    case PhiMigrationStartResult::kUnavailable:
      return "unavailable";
  }
  return "unavailable";
}

const char* TickToken(PhiArcTick tick) {
  switch (tick) {
    case PhiArcTick::kOn:
      return "on";
    case PhiArcTick::kMixed:
      return "mixed";
    case PhiArcTick::kOff:
      return "off";
  }
  return "off";
}

}  // namespace

// --- Lifetime -----------------------------------------------------------------------

// static
void PhiMigrationWindow::Open(Host* host,
                              PhiMigrationSnapshot snapshot,
                              HWND anchor) {
  if (!host) {
    return;
  }
  if (g_window && g_window->alive()) {
    // Invoked again: the list is read afresh, the ticks kept. It now
    // belongs to the window it was invoked from this time: owned by it (so
    // closing the first window does not take it along) and revalidated
    // against it on Start.
    if (anchor && ::IsWindow(anchor) && anchor != g_window->anchor_) {
      ::SetWindowLongPtrW(
          g_window->hwnd(), GWLP_HWNDPARENT,
          reinterpret_cast<LONG_PTR>(::GetAncestor(anchor, GA_ROOT)));
    }
    g_window->anchor_ = anchor;
    g_window->Refresh(std::move(snapshot));
    g_window->plan_changed_ = false;
  } else {
    g_window = new PhiMigrationWindow(host, std::move(snapshot), anchor);
    if (!g_window->OpenWindow()) {
      delete g_window;
      g_window = nullptr;
      return;
    }
  }
  ::ShowWindow(g_window->hwnd(),
               ::IsIconic(g_window->hwnd()) ? SW_RESTORE : SW_SHOW);
  ::SetForegroundWindow(g_window->hwnd());
}

// static
PhiMigrationWindow* PhiMigrationWindow::Current() {
  return g_window && g_window->alive() ? g_window : nullptr;
}

// static
void PhiMigrationWindow::CloseForAccountChange() {
  if (PhiMigrationWindow* window = Current()) {
    ::PostMessageW(window->hwnd(), WM_CLOSE, 0, 0);
  }
}

PhiMigrationWindow::PhiMigrationWindow(Host* host,
                                       PhiMigrationSnapshot snapshot,
                                       HWND anchor)
    : host_(host), snapshot_(std::move(snapshot)), anchor_(anchor) {
  selection_ = PhiArcSelectAll(snapshot_.sidebar);
  Rebuild();
}

PhiMigrationWindow::~PhiMigrationWindow() {
  if (bg_brush_) {
    ::DeleteObject(bg_brush_);
  }
}

bool PhiMigrationWindow::OpenWindow() {
  ClassSpec spec;
  spec.name = kClassName;
  Options options;
  // Owned by the browser window it came from, like the import window: it
  // stays in front of it and has no taskbar button or minimize button.
  options.caption_buttons = kPhiCaptionClose;
  options.dialog_keys = kPhiDialogNone;  // Keys handled in OnKey.
  const RECT bounds = {CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT + 100,
                       CW_USEDEFAULT + 100};
  const HWND owner = anchor_ && ::IsWindow(anchor_)
                         ? ::GetAncestor(anchor_, GA_ROOT)
                         : nullptr;
  if (!CreateSecondary(spec, 0,
                       WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                           WS_CLIPCHILDREN,
                       bounds, owner, PhiStr("app.browserMigration.title"),
                       options)) {
    LOG(ERROR) << "[ArcMigration] CreateWindowEx failed err="
               << ::GetLastError();
    return false;
  }
  DeleteWhenDestroyed();
  OnColorsChanged();
  const SIZE outer = chrome().OuterSize(kWidthDip, kMaxHeightDip);
  ::SetWindowPos(hwnd(), nullptr, 0, 0, outer.cx, outer.cy,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  Layout();
  CenterOn(owner);
  Layout();
  return true;
}

void PhiMigrationWindow::OnNcDestroy() {
  if (g_window == this) {
    g_window = nullptr;
  }
  PhiSecondaryWindow::OnNcDestroy();
}

void PhiMigrationWindow::OnColorsChanged() {
  if (bg_brush_) {
    ::DeleteObject(bg_brush_);
  }
  bg_brush_ = ::CreateSolidBrush(colors().bg);
  if (alive()) {
    Invalidate();
  }
}

void PhiMigrationWindow::OnDpiChanged(UINT old_dpi) {
  PhiSecondaryWindow::OnDpiChanged(old_dpi);
  Layout();
}

LRESULT PhiMigrationWindow::OnWindowMessage(UINT message,
                                            WPARAM wparam,
                                            LPARAM lparam,
                                            bool* handled) {
  if (message == WM_SIZE && alive()) {
    Layout();
  }
  return PhiSecondaryWindow::OnWindowMessage(message, wparam, lparam, handled);
}

void PhiMigrationWindow::OnEscape() {
  Destroy();
}

// --- Model --------------------------------------------------------------------------

void PhiMigrationWindow::Rebuild() {
  rows_ = PhiArcPreviewRows(snapshot_.sidebar, snapshot_.arc_profiles,
                            snapshot_.taken_names, selection_);
  plan_ = PhiPlanArcMigration(snapshot_.sidebar, snapshot_.arc_profiles,
                              snapshot_.taken_names, selection_);
  // A profile an earlier run made is landed into again: show its name, not
  // the de-duplicated name of a new one.
  for (PhiArcPreviewRow& row : rows_) {
    auto recorded = snapshot_.journal.profiles.find(row.profile_directory);
    if (recorded == snapshot_.journal.profiles.end()) {
      continue;
    }
    auto existing = snapshot_.existing_profiles.find(recorded->second.target);
    if (existing == snapshot_.existing_profiles.end()) {
      continue;
    }
    // Not one that now names another profile: the run leaves it alone.
    // The row's Spaces, ticked or not, so the name does not change with
    // the ticks.
    std::set<std::string> arc_spaces;
    for (const PhiArcPreviewRow::Space& space : row.spaces) {
      arc_spaces.insert(space.id);
    }
    auto bound = snapshot_.profile_spaces.find(recorded->second.target);
    if (!PhiArcLooksReassigned(arc_spaces, recorded->second, existing->second,
                               bound == snapshot_.profile_spaces.end()
                                   ? std::vector<std::string>()
                                   : bound->second)) {
      row.display_name = existing->second;
    }
  }
}

std::wstring PhiMigrationWindow::SummaryText() const {
  if (!CanStart()) {
    return std::wstring();
  }
  // A rerun creates only what an earlier run did not.
  const PhiArcJournalCounts counts = PhiArcCountAgainstJournal(
      plan_, snapshot_.journal, snapshot_.existing_profiles,
      snapshot_.existing_spaces, snapshot_.profile_spaces);
  std::wstring text = PhiStrF(
      "app.browserMigration.preview.summary",
      {PhiStrN("app.browserMigration.preview.profileCount",
               static_cast<long long>(counts.profiles_new)),
       PhiStrN("app.browserMigration.preview.spaceCount", counts.spaces_new)});
  if (counts.spaces_already > 0) {
    text += L"\n" + PhiStrN("app.browserMigration.preview.alreadyPresent",
                            counts.spaces_already);
  }
  return text;
}

void PhiMigrationWindow::Refresh(PhiMigrationSnapshot snapshot) {
  snapshot_ = std::move(snapshot);
  selection_ = PhiArcKeepPresent(std::move(selection_), snapshot_.sidebar);
  plan_changed_ = true;
  Rebuild();
  if (alive()) {
    Layout();
    Invalidate();
  }
}

void PhiMigrationWindow::SetProfile(int row) {
  if (row < 0 || row >= static_cast<int>(rows_.size()) ||
      rows_[static_cast<size_t>(row)].no_spaces) {
    return;
  }
  const PhiArcPreviewRow& r = rows_[static_cast<size_t>(row)];
  // The Mac's rule: a mixed or empty box ticks everything, a full one
  // clears everything.
  selection_ = PhiArcSetProfile(std::move(selection_), snapshot_.sidebar,
                                r.profile_directory, r.tick != PhiArcTick::kOn);
  plan_changed_ = false;
  Rebuild();
  Layout();
  Invalidate();
}

void PhiMigrationWindow::SetSpace(int row, int space) {
  if (row < 0 || row >= static_cast<int>(rows_.size())) {
    return;
  }
  const PhiArcPreviewRow& r = rows_[static_cast<size_t>(row)];
  if (space < 0 || space >= static_cast<int>(r.spaces.size()) ||
      r.spaces[static_cast<size_t>(space)].default_bound) {
    return;
  }
  const PhiArcPreviewRow::Space& s = r.spaces[static_cast<size_t>(space)];
  selection_ = PhiArcSetSpace(std::move(selection_), snapshot_.sidebar, s.id,
                              !s.ticked);
  plan_changed_ = false;
  Rebuild();
  Layout();
  Invalidate();
}

void PhiMigrationWindow::PickHistoryLimit() {
  if (starting_) {
    return;
  }
  HMENU menu = ::CreatePopupMenu();
  for (size_t i = 0; i < std::size(kPhiHistoryImportLimits); ++i) {
    const int limit = kPhiHistoryImportLimits[i];
    ::AppendMenuW(
        menu,
        MF_STRING | (limit == selection_.history_limit ? MF_CHECKED : 0),
        i + 1,
        PhiEscapeMenuText(PhiStr(PhiHistoryImportLimitLabelKey(limit)))
            .c_str());
  }
  POINT pt = {history_picker_.left, history_picker_.bottom};
  ::ClientToScreen(hwnd(), &pt);
  const UINT picked = static_cast<UINT>(PhiTrackPopupMenu(
      menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN, pt.x, pt.y, 0,
      hwnd(), nullptr));
  ::DestroyMenu(menu);
  if (picked > 0 && picked <= std::size(kPhiHistoryImportLimits)) {
    SetHistoryLimit(kPhiHistoryImportLimits[picked - 1]);
  }
}

void PhiMigrationWindow::SetHistoryLimit(int limit) {
  if (!PhiHistoryImportLimitValid(limit) ||
      limit == selection_.history_limit) {
    return;
  }
  selection_.history_limit = limit;
  Layout();
  Invalidate();
}

bool PhiMigrationWindow::CanStart() const {
  return !plan_.profiles.empty();
}

PhiMigrationStartResult PhiMigrationWindow::Start() {
  if (!CanStart()) {
    return PhiMigrationStartResult::kUnavailable;
  }
  if (starting_) {
    return PhiMigrationStartResult::kBusy;
  }
  const HWND self = hwnd();
  starting_ = true;
  // Copies: the host may run a confirmation during which this window goes.
  const PhiMigrationStartResult result =
      host_->StartArcMigration(selection_, snapshot_, self, anchor_);
  if (!::IsWindow(self) || Current() != this) {
    return result;
  }
  starting_ = false;
  if (result == PhiMigrationStartResult::kStarted) {
    Destroy();
  }
  return result;
}

std::vector<std::pair<std::wstring, bool>> PhiMigrationWindow::Notices()
    const {
  // Every one that applies, as the old confirmation did.
  std::vector<std::pair<std::wstring, bool>> out;
  if (plan_changed_) {
    out.push_back({PhiStr("app.browserMigration.preview.planChanged"), false});
  }
  if (!CanStart()) {
    out.push_back(
        {PhiStr("app.browserMigration.preview.nothingTicked"), true});
  }
  if (plan_.unknown_profile_spaces > 0) {
    out.push_back({PhiStrF("app.browserMigration.preview.defaultProfileBound",
                           {W(plan_.unknown_profile_target)}),
                   false});
  }
  if (plan_.favorites_left_behind > 0) {
    std::wstring names;
    for (const std::string& name : plan_.left_behind_profiles) {
      names += (names.empty() ? L"" : L", ") + W(name);
    }
    out.push_back({PhiStrN("app.browserMigration.win.favoritesLeftBehind",
                           plan_.favorites_left_behind, {names}),
                   false});
  }
  out.push_back({PhiStr("app.browserMigration.win.windowsNote"), false});
  return out;
}

// --- Items, focus -------------------------------------------------------------------

// static
int PhiMigrationWindow::KeyOf(Control control, int row, int space) {
  return static_cast<int>(control) * kKeyStride + row * kRowStride +
         (space + 1);
}

std::wstring PhiMigrationWindow::ItemName(const Item& item) const {
  const PhiArcPreviewRow& r = rows_[static_cast<size_t>(item.row)];
  if (item.control == Control::kSpace) {
    return W(r.spaces[static_cast<size_t>(item.space)].title);
  }
  if (r.no_spaces) {
    return W(r.display_name) + L" · " +
           PhiStr("app.browserMigration.preview.noSpaces");
  }
  return W(r.display_name);
}

bool PhiMigrationWindow::ItemEnabled(const Item& item) const {
  const PhiArcPreviewRow& r = rows_[static_cast<size_t>(item.row)];
  if (item.control == Control::kSpace) {
    return !r.spaces[static_cast<size_t>(item.space)].default_bound;
  }
  return item.control == Control::kProfile;
}

std::vector<int> PhiMigrationWindow::Focusables() const {
  std::vector<int> keys;
  for (const Item& item : items_) {
    if (ItemEnabled(item)) {
      keys.push_back(KeyOf(item.control, item.row, item.space));
    }
  }
  if (history_picker_.right > history_picker_.left) {
    keys.push_back(KeyOf(Control::kHistoryLimit, 0, -1));
  }
  for (const Button& b : buttons_) {
    if (b.enabled) {
      keys.push_back(KeyOf(b.control, 0, -1));
    }
  }
  return keys;
}

void PhiMigrationWindow::MoveFocus(int key, bool announce) {
  focus_key_ = key;
  ScrollFocusIntoView();
  Layout();
  int index = -1;
  for (size_t i = 0; i < hits().size(); ++i) {
    if (hits()[i].key == focus_key_) {
      index = static_cast<int>(i);
    }
  }
  PhiUiaSetFocusedHit(this, index, announce);
  Invalidate();
}

void PhiMigrationWindow::ScrollFocusIntoView() {
  for (const Item& item : items_) {
    if (KeyOf(item.control, item.row, item.space) != focus_key_) {
      continue;
    }
    const int view = list_rect_.bottom - list_rect_.top;
    if (item.rect.top < scroll_) {
      scroll_ = item.rect.top;
    } else if (item.rect.bottom > scroll_ + view) {
      scroll_ = item.rect.bottom - view;
    }
  }
}

void PhiMigrationWindow::Press(int key) {
  const Control control = static_cast<Control>(key / kKeyStride);
  const int rest = key % kKeyStride;
  const int row = rest / kRowStride;
  const int space = rest % kRowStride - 1;
  switch (control) {
    case Control::kProfile:
      SetProfile(row);
      break;
    case Control::kSpace:
      SetSpace(row, space);
      break;
    case Control::kHistoryLimit:
      PickHistoryLimit();
      break;
    case Control::kStart:
      Start();
      return;  // The window may be gone.
    case Control::kCancel:
      Destroy();
      return;
    case Control::kInfo:
    case Control::kNone:
      break;
  }
}

// --- Layout -------------------------------------------------------------------------

HFONT PhiMigrationWindow::TitleFont() {
  return fonts().Get(20, FW_SEMIBOLD);
}
HFONT PhiMigrationWindow::BodyFont() {
  return fonts().Get(14, FW_NORMAL);
}
HFONT PhiMigrationWindow::SmallFont() {
  return fonts().Get(12, FW_NORMAL);
}
HFONT PhiMigrationWindow::GlyphFont(int size) {
  return fonts().Get(PhiFontDesc{size, FW_NORMAL, PhiIconFaceName()});
}

int PhiMigrationWindow::MeasureHeight(HFONT font,
                                      const std::wstring& text,
                                      int width) {
  if (text.empty()) {
    return 0;
  }
  HDC dc = ::GetDC(hwnd());
  HGDIOBJ old = ::SelectObject(dc, font);
  RECT r = {0, 0, width, 0};
  PhiDrawTextAA(dc, text.c_str(), static_cast<int>(text.size()), &r,
                DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
  ::SelectObject(dc, old);
  ::ReleaseDC(hwnd(), dc);
  return r.bottom - r.top;
}

void PhiMigrationWindow::Layout() {
  if (!alive()) {
    return;
  }
  const RECT content = ContentRect();
  const int left = content.left + Scaled(kPadDip);
  const int right = content.right - Scaled(kPadDip);
  const int width = right - left;
  int y = content.top + Scaled(24);

  const std::wstring heading = PhiStr("app.browserMigration.preview.heading");
  title_rect_ = {left, y, right, y + MeasureHeight(TitleFont(), heading, width)};
  y = title_rect_.bottom + Scaled(8);
  const std::wstring subtitle = PhiStr("app.browserMigration.pick.subtitle");
  subtitle_rect_ = {left, y, right,
                    y + MeasureHeight(BodyFont(), subtitle, width)};
  y = subtitle_rect_.bottom + Scaled(kGapDip);
  banner_rect_ = RECT{};
  if (snapshot_.MigratedBefore(selection_)) {
    const std::wstring banner = PhiStrF(
        "app.browserMigration.preview.alreadyMigratedBanner", {L"Arc"});
    const int h = MeasureHeight(BodyFont(), banner, width - Scaled(24));
    banner_rect_ = {left, y, right, y + h + Scaled(16)};
    y = banner_rect_.bottom + Scaled(kGapDip);
  }
  const int list_top = y;

  // The list, in its own coordinates.
  items_.clear();
  int ly = Scaled(4);
  for (size_t i = 0; i < rows_.size(); ++i) {
    const PhiArcPreviewRow& r = rows_[i];
    const int row = static_cast<int>(i);
    Item profile;
    profile.control = r.no_spaces ? Control::kInfo : Control::kProfile;
    profile.row = row;
    profile.rect = {0, ly, width, ly + Scaled(kRowDip)};
    items_.push_back(profile);
    ly += Scaled(kRowDip);
    for (size_t s = 0; s < r.spaces.size(); ++s) {
      Item space;
      space.control = Control::kSpace;
      space.row = row;
      space.space = static_cast<int>(s);
      space.rect = {0, ly, width, ly + Scaled(kRowDip)};
      items_.push_back(space);
      ly += Scaled(kRowDip);
    }
  }
  list_height_ = ly + Scaled(4);

  // What sits under the list, measured from the bottom up.
  buttons_.clear();
  const int bottom = content.bottom - Scaled(24);
  {
    auto button = [](Control control, const wchar_t* text,
                     PhiPopupButtonRole role, bool enabled) {
      Button b;
      b.control = control;
      b.text = text;
      b.role = static_cast<int>(role);
      b.enabled = enabled;
      return b;
    };
    // Equal-width buttons, primary first, Cancel last (§6 footer).
    std::vector<Button> footer = {
        button(Control::kStart,
               PhiStr("app.browserMigration.preview.startButton"),
               PhiPopupButtonRole::kPrimary, CanStart()),
        button(Control::kCancel,
               PhiStr("app.browserMigration.preview.cancelButton"),
               PhiPopupButtonRole::kSecondary, true)};
    const int gap = Scaled(8);
    const int each = (width - gap) / 2;
    for (size_t i = 0; i < footer.size(); ++i) {
      const int l = left + static_cast<int>(i) * (each + gap);
      footer[i].rect = {l, bottom - Scaled(kButtonHeightDip), l + each,
                        bottom};
    }
    buttons_ = std::move(footer);
  }
  const std::vector<std::pair<std::wstring, bool>> notices = Notices();
  int under = Scaled(kButtonHeightDip) + Scaled(24);
  std::vector<int> notice_h;
  for (const auto& [n, blocker] : notices) {
    notice_h.push_back(MeasureHeight(SmallFont(), n, width));
    under += notice_h.back() + Scaled(8);
  }
  const std::wstring summary = SummaryText();
  const int summary_h = std::max(MeasureHeight(BodyFont(), summary, width),
                                 MeasureHeight(BodyFont(), L"X", width));
  under += Scaled(kGapDip) + summary_h + Scaled(kGapDip);
  // The history choice's line above the summary (PHI-2374).
  under += Scaled(kRowDip) + Scaled(kGapDip) / 2;

  // The window takes the height its content needs, never more than
  // kMaxHeightDip or the work area; the list gets what is left.
  const int fixed = (list_top - content.top) + under;
  if (!fitting_ && !::IsIconic(hwnd())) {
    const RECT room = WorkArea();
    const SIZE frame = chrome().OuterSize(0, 0);
    const int min_list = Scaled(kMinListRows * kRowDip) + Scaled(8);
    const int need = fixed + std::max(list_height_, min_list);
    const int cap = std::min<int>(Scaled(kMaxHeightDip),
                                  room.bottom - room.top - frame.cy);
    const int want = std::min(need, cap) + frame.cy;
    RECT now = {};
    ::GetWindowRect(hwnd(), &now);
    if (want > 0 && now.bottom - now.top != want) {
      fitting_ = true;
      ::SetWindowPos(hwnd(), nullptr, 0, 0, now.right - now.left, want,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      FitToWorkArea();
      fitting_ = false;
      Layout();
      Invalidate();
      return;
    }
  }
  // From the footer up: the notices, then the summary; the list takes what
  // is left, so on a short screen it shrinks (and scrolls) rather than
  // pushing text over the buttons.
  y = bottom - Scaled(kButtonHeightDip) - Scaled(16);
  notices_.assign(notices.size(), {});
  for (size_t i = notices.size(); i-- > 0;) {
    notices_[i] = {notices[i].first, RECT{left, y - notice_h[i], right, y},
                   notices[i].second};
    y -= notice_h[i] + Scaled(8);
  }
  y -= Scaled(kGapDip) - Scaled(8);
  summary_rect_ = {left, y - summary_h, right, y};
  y = summary_rect_.top - Scaled(kGapDip) / 2;
  history_line_ = {left, y - Scaled(kRowDip), right, y};
  {
    const std::wstring value =
        PhiStr(PhiHistoryImportLimitLabelKey(selection_.history_limit));
    HDC dc = ::GetDC(hwnd());
    HGDIOBJ old = ::SelectObject(dc, SmallFont());
    SIZE size = {};
    ::GetTextExtentPoint32W(dc, value.c_str(), static_cast<int>(value.size()),
                            &size);
    ::SelectObject(dc, old);
    ::ReleaseDC(hwnd(), dc);
    const int pill_w = std::min<int>(Scaled(200), size.cx + Scaled(10 + 24));
    const int mid = (history_line_.top + history_line_.bottom) / 2;
    history_picker_ = {right - pill_w, mid - Scaled(14), right,
                       mid + Scaled(14)};
  }
  y = history_line_.top - Scaled(kGapDip);
  list_rect_ = {left, list_top, right, std::max<int>(list_top, y)};
  const int view = list_rect_.bottom - list_rect_.top;
  scroll_ = std::clamp(scroll_, 0, std::max(0, list_height_ - view));

  // Focus survives rebuilds by key; a key that is gone drops it.
  const std::vector<int> focusable = Focusables();
  if (focus_key_ &&
      std::find(focusable.begin(), focusable.end(), focus_key_) ==
          focusable.end()) {
    focus_key_ = 0;
  }

  ClearHits();
  for (const Button& b : buttons_) {
    std::wstring name = b.text;
    if (b.control == Control::kStart && !b.enabled) {
      name += L": ";
      name += PhiStr("app.browserMigration.preview.nothingTicked");
    }
    AddHit(b.rect, KeyOf(b.control, 0, -1), name, PhiHitRole::kButton, false,
           b.enabled);
  }
  for (const Item& item : items_) {
    RECT r = item.rect;
    ::OffsetRect(&r, list_rect_.left, list_rect_.top - scroll_);
    RECT visible = {};
    if (!::IntersectRect(&visible, &r, &list_rect_)) {
      continue;
    }
    const PhiArcPreviewRow& row = rows_[static_cast<size_t>(item.row)];
    const int key = KeyOf(item.control, item.row, item.space);
    if (item.control == Control::kInfo) {
      AddHit(visible, key, ItemName(item), PhiHitRole::kText);
    } else if (item.control == Control::kProfile) {
      AddHit(visible, key, ItemName(item), PhiHitRole::kToggle,
             row.tick == PhiArcTick::kOn, true,
             row.tick == PhiArcTick::kMixed);
    } else {
      const PhiArcPreviewRow::Space& s =
          row.spaces[static_cast<size_t>(item.space)];
      AddHit(visible, key, ItemName(item), PhiHitRole::kToggle, s.ticked,
             !s.default_bound);
    }
  }
  AddHit(history_picker_, KeyOf(Control::kHistoryLimit, 0, -1),
         std::wstring(PhiStr("oobe.importBrowserData.windows.historyLimit")) +
             L": " +
             PhiStr(PhiHistoryImportLimitLabelKey(selection_.history_limit)),
         PhiHitRole::kButton, false, !starting_);
  for (const Notice& notice : notices_) {
    AddHit(notice.rect, 0, notice.text, PhiHitRole::kText);
  }
  int focus_index = -1;
  for (size_t i = 0; focus_key_ && i < hits().size(); ++i) {
    if (hits()[i].key == focus_key_) {
      focus_index = static_cast<int>(i);
    }
  }
  PhiUiaSetFocusedHit(this, focus_index, /*announce=*/false);
}

// --- Paint ---------------------------------------------------------------------------

void PhiMigrationWindow::Paint(HDC dc, const RECT&) {
  RECT client = {};
  ::GetClientRect(hwnd(), &client);
  ::FillRect(dc, &client, bg_brush_);
  ::SetBkMode(dc, TRANSPARENT);
  const PhiPopupColors& c = colors();
  auto text = [&](HFONT font, COLORREF ink, const std::wstring& s, RECT r,
                  UINT format) {
    if (s.empty()) {
      return;
    }
    HGDIOBJ old = ::SelectObject(dc, font);
    ::SetTextColor(dc, ink);
    PhiDrawTextAA(dc, s.c_str(), static_cast<int>(s.size()), &r,
                  format | DT_NOPREFIX);
    ::SelectObject(dc, old);
  };
  const int hovered_key =
      hovered() >= 0 && static_cast<size_t>(hovered()) < hits().size() &&
              hits()[static_cast<size_t>(hovered())].enabled
          ? hits()[static_cast<size_t>(hovered())].key
          : -1;

  text(TitleFont(), c.label_strong,
       PhiStr("app.browserMigration.preview.heading"), title_rect_,
       DT_WORDBREAK);
  text(BodyFont(), c.secondary, PhiStr("app.browserMigration.pick.subtitle"),
       subtitle_rect_, DT_WORDBREAK);
  if (banner_rect_.bottom > banner_rect_.top) {
    PhiPopupStrokeRounded(dc, banner_rect_, PhiPopupBlend(c.accent, c.bg, 24),
                          c.card_border, Scaled(4));
    RECT inner = banner_rect_;
    ::InflateRect(&inner, -Scaled(12), -Scaled(8));
    text(BodyFont(), c.label,
         PhiStrF("app.browserMigration.preview.alreadyMigratedBanner",
                 {L"Arc"}),
         inner, DT_WORDBREAK);
  }

  // The list well.
  PhiPopupStrokeRounded(dc, list_rect_, c.card, c.card_border, Scaled(4));
  const int saved = ::SaveDC(dc);
  ::IntersectClipRect(dc, list_rect_.left + 1, list_rect_.top + 1,
                      list_rect_.right - 1, list_rect_.bottom - 1);
  for (const Item& item : items_) {
    RECT r = item.rect;
    ::OffsetRect(&r, list_rect_.left, list_rect_.top - scroll_);
    if (r.bottom <= list_rect_.top || r.top >= list_rect_.bottom) {
      continue;
    }
    const int key = KeyOf(item.control, item.row, item.space);
    const bool enabled = ItemEnabled(item);
    if (hovered_key == key && enabled) {
      RECT wash = r;
      ::InflateRect(&wash, -Scaled(4), -Scaled(1));
      PhiFillRoundRectAA(dc, wash, Scaled(4), PhiPopupBlend(c.ink, c.card, 10));
    }
    if (keyboard_ && focus_key_ == key) {
      RECT ring = r;
      ::InflateRect(&ring, -Scaled(3), -Scaled(1));
      PhiStrokeRoundRectAA(dc, ring, Scaled(4), c.label_strong, Scaled(2));
    }
    const PhiArcPreviewRow& row = rows_[static_cast<size_t>(item.row)];
    int x = r.left + Scaled(12) +
            (item.control == Control::kSpace ? Scaled(kIndentDip) : 0);
    const int cy = (r.top + r.bottom) / 2;
    const COLORREF ink = enabled || item.control == Control::kInfo
                             ? c.label
                             : c.tertiary;
    if (item.control != Control::kInfo) {
      // The WinUI CheckBox (as content blocking's): 18 square, radius 4;
      // accent with a white check when on, a white dash when mixed, a
      // stroked box when off; greyed when it cannot be changed.
      bool on = false;
      bool mixed = false;
      if (item.control == Control::kProfile) {
        on = row.tick == PhiArcTick::kOn;
        mixed = row.tick == PhiArcTick::kMixed;
      } else {
        on = row.spaces[static_cast<size_t>(item.space)].ticked;
      }
      RECT box = {x, cy - Scaled(kCheckDip) / 2, x + Scaled(kCheckDip),
                  cy + Scaled(kCheckDip) / 2};
      const bool hot = hovered_key == key && enabled;
      if (on || mixed) {
        const COLORREF fill = !enabled ? PhiPopupBlend(c.ink, c.card, 90)
                              : hot    ? c.accent_hover
                                       : c.accent;
        PhiFillRoundRectAA(dc, box, Scaled(4), fill);
        text(GlyphFont(12), RGB(0xFF, 0xFF, 0xFF),
             mixed ? fluent::kRemove : fluent::kCheckMark, box,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      } else {
        PhiFillRoundRectAA(dc, box, Scaled(4),
                           hot ? PhiPopupBlend(c.ink, c.card, 14) : c.card);
        PhiStrokeRoundRectAA(dc, box, Scaled(4),
                             PhiPopupBlend(c.ink, c.card, enabled ? 140 : 70),
                             1);
      }
      x = box.right + Scaled(10);
    }
    if (item.control == Control::kSpace) {
      const PhiArcPreviewRow::Space& s =
          row.spaces[static_cast<size_t>(item.space)];
      if (!s.icon_emoji.empty()) {
        RECT icon = {x, r.top, x + Scaled(20), r.bottom};
        text(BodyFont(), ink, W(s.icon_emoji), icon,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x = icon.right + Scaled(6);
      }
      COLORREF theme = 0;
      int name_right = r.right - Scaled(12);
      if (ParseHex(s.color_hex, &theme)) {
        RECT dot = {r.right - Scaled(12) - Scaled(kDotDip),
                    cy - Scaled(kDotDip) / 2, r.right - Scaled(12),
                    cy + Scaled(kDotDip) / 2};
        PhiFillEllipseAA(dc, dot, theme);
        name_right = dot.left - Scaled(8);
      }
      text(BodyFont(), ink, W(s.title), RECT{x, r.top, name_right, r.bottom},
           DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    } else {
      const std::wstring name = W(row.display_name);
      RECT name_rect = {x, r.top, r.right - Scaled(12), r.bottom};
      if (row.no_spaces) {
        const std::wstring tag = PhiStr("app.browserMigration.preview.noSpaces");
        HDC mdc = dc;
        HGDIOBJ old = ::SelectObject(mdc, SmallFont());
        SIZE size = {};
        ::GetTextExtentPoint32W(mdc, tag.c_str(), static_cast<int>(tag.size()),
                                &size);
        ::SelectObject(mdc, old);
        RECT tag_rect = {r.right - Scaled(12) - size.cx, r.top,
                         r.right - Scaled(12), r.bottom};
        text(SmallFont(), c.tertiary, tag, tag_rect,
             DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        name_rect.right = tag_rect.left - Scaled(8);
      }
      text(fonts().Get(14, FW_SEMIBOLD), row.no_spaces ? c.tertiary : ink, name,
           name_rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
  }
  ::RestoreDC(dc, saved);
  // A thin thumb when the list scrolls.
  const int view = list_rect_.bottom - list_rect_.top;
  if (list_height_ > view && view > 0) {
    const int thumb_h = std::max(Scaled(24), view * view / list_height_);
    const int thumb_y = list_rect_.top + (view - thumb_h) * scroll_ /
                                             std::max(1, list_height_ - view);
    RECT thumb = {list_rect_.right - Scaled(6), thumb_y,
                  list_rect_.right - Scaled(2), thumb_y + thumb_h};
    PhiFillRoundRectAA(dc, thumb, Scaled(2), PhiPopupBlend(c.ink, c.card, 90));
  }

  {
    RECT label = history_line_;
    label.right = history_picker_.left - Scaled(12);
    text(BodyFont(), c.label,
         PhiStr("oobe.importBrowserData.windows.historyLimit"), label,
         DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    const int key = KeyOf(Control::kHistoryLimit, 0, -1);
    PhiPopupStrokeRounded(dc, history_picker_,
                          hovered_key == key ? c.button_hover : c.button,
                          c.card_border, Scaled(6));
    RECT value = history_picker_;
    value.left += Scaled(10);
    value.right -= Scaled(24);
    text(SmallFont(), c.label,
         PhiStr(PhiHistoryImportLimitLabelKey(selection_.history_limit)),
         value, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    RECT chevron = history_picker_;
    chevron.left = chevron.right - Scaled(22);
    text(GlyphFont(8), c.secondary, fluent::kChevronDown, chevron,
         DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    if (keyboard_ && focus_key_ == key) {
      RECT ring = history_picker_;
      ::InflateRect(&ring, Scaled(2), Scaled(2));
      PhiStrokeRoundRectAA(dc, ring, Scaled(6), c.label_strong, Scaled(2));
    }
  }
  text(BodyFont(), c.label,
       SummaryText(), summary_rect_, DT_WORDBREAK);
  for (const Notice& notice : notices_) {
    text(SmallFont(), notice.blocker ? c.error : c.secondary, notice.text,
         notice.rect, DT_WORDBREAK);
  }
  for (const Button& b : buttons_) {
    const int key = KeyOf(b.control, 0, -1);
    PhiPopupPaintButton(dc, b.rect, b.text,
                        static_cast<PhiPopupButtonRole>(b.role),
                        hovered_key == key, false, b.enabled, c, BodyFont(),
                        dpi());
    if (keyboard_ && focus_key_ == key) {
      RECT ring = b.rect;
      ::InflateRect(&ring, Scaled(2), Scaled(2));
      PhiStrokeRoundRectAA(dc, ring, Scaled(6), c.label_strong, Scaled(2));
    }
  }
  PaintBand(dc);
}

// --- Input ---------------------------------------------------------------------------

void PhiMigrationWindow::OnHover(int, int) {
  Invalidate();
}

void PhiMigrationWindow::OnClick(int hit, POINT) {
  if (hit < 0 || static_cast<size_t>(hit) >= hits().size() ||
      !hits()[static_cast<size_t>(hit)].enabled) {
    return;
  }
  const int key = hits()[static_cast<size_t>(hit)].key;
  if (!key) {
    return;
  }
  keyboard_ = false;
  focus_key_ = key;
  Press(key);
}

void PhiMigrationWindow::OnWheel(int delta, POINT client_pt) {
  if (!::PtInRect(&list_rect_, client_pt)) {
    return;
  }
  scroll_ -= delta * Scaled(kWheelStepDip) / WHEEL_DELTA;
  Layout();
  Invalidate();
}

bool PhiMigrationWindow::OnKey(WPARAM virtual_key) {
  const std::vector<int> keys = Focusables();
  if (keys.empty()) {
    return PhiSecondaryWindow::OnKey(virtual_key);
  }
  const auto at = std::find(keys.begin(), keys.end(), focus_key_);
  const int index =
      at == keys.end() ? -1 : static_cast<int>(at - keys.begin());
  auto is_list = [](int key) {
    const Control control = static_cast<Control>(key / kKeyStride);
    return control == Control::kProfile || control == Control::kSpace;
  };
  switch (virtual_key) {
    case VK_TAB: {
      keyboard_ = true;
      const bool back = ::GetKeyState(VK_SHIFT) < 0;
      // Tab stops: the list (its focused row, else its first), then each
      // button.
      std::vector<int> stops;
      int list_stop = -1;
      for (int key : keys) {
        if (is_list(key)) {
          if (list_stop < 0 || key == focus_key_) {
            list_stop = key;
          }
        }
      }
      if (list_stop >= 0) {
        stops.push_back(list_stop);
      }
      for (int key : keys) {
        if (!is_list(key)) {
          stops.push_back(key);
        }
      }
      int current = -1;
      for (size_t i = 0; i < stops.size(); ++i) {
        if (stops[i] == focus_key_) {
          current = static_cast<int>(i);
        }
      }
      const int n = static_cast<int>(stops.size());
      const int next = current < 0 ? (back ? n - 1 : 0)
                                   : (current + (back ? n - 1 : 1)) % n;
      MoveFocus(stops[static_cast<size_t>(next)], /*announce=*/true);
      return true;
    }
    case VK_UP:
    case VK_DOWN: {
      keyboard_ = true;
      std::vector<int> list;
      for (int key : keys) {
        if (is_list(key)) {
          list.push_back(key);
        }
      }
      if (list.empty()) {
        return true;
      }
      const auto it = std::find(list.begin(), list.end(), focus_key_);
      int i = it == list.end() ? -1 : static_cast<int>(it - list.begin());
      i = i < 0 ? 0
                : std::clamp(i + (virtual_key == VK_DOWN ? 1 : -1), 0,
                             static_cast<int>(list.size()) - 1);
      MoveFocus(list[static_cast<size_t>(i)], /*announce=*/true);
      return true;
    }
    case VK_SPACE:
      if (index >= 0) {
        keyboard_ = true;
        Press(focus_key_);
        return true;
      }
      return false;
    case VK_RETURN:
      // A focused button is pressed. On a list row Enter does nothing (Space
      // ticks it): a keyboard user going down the list must not start the
      // run by accident. With nothing focused it is the default button.
      if (index >= 0 && !is_list(focus_key_)) {
        Press(focus_key_);
      } else if (index < 0 && CanStart()) {
        Start();
      }
      return true;
    default:
      break;
  }
  return PhiSecondaryWindow::OnKey(virtual_key);
}

// --- Harness -------------------------------------------------------------------------

std::string PhiMigrationWindow::StateJson() const {
  base::DictValue state;
  base::ListValue rows;
  for (const PhiArcPreviewRow& r : rows_) {
    base::DictValue row;
    row.Set("profile", r.profile_directory);
    row.Set("name", r.display_name);
    row.Set("tick", TickToken(r.tick));
    row.Set("noSpaces", r.no_spaces);
    base::ListValue spaces;
    for (const PhiArcPreviewRow::Space& s : r.spaces) {
      base::DictValue space;
      space.Set("id", s.id);
      space.Set("title", s.title);
      space.Set("ticked", s.ticked);
      space.Set("defaultBound", s.default_bound);
      spaces.Append(std::move(space));
    }
    row.Set("spaces", std::move(spaces));
    rows.Append(std::move(row));
  }
  state.Set("rows", std::move(rows));
  base::DictValue summary;
  summary.Set("profiles", static_cast<int>(plan_.profiles.size()));
  summary.Set("spaces", plan_.space_count);
  summary.Set("favorites", plan_.favorite_count);
  summary.Set("favoritesLeftBehind", plan_.favorites_left_behind);
  state.Set("summary", std::move(summary));
  state.Set("canStart", CanStart());
  state.Set("historyLimit",
            PhiHistoryImportLimitToken(selection_.history_limit));
  state.Set("migratedBefore", snapshot_.MigratedBefore(selection_));
  const PhiArcJournalCounts counts = PhiArcCountAgainstJournal(
      plan_, snapshot_.journal, snapshot_.existing_profiles,
      snapshot_.existing_spaces, snapshot_.profile_spaces);
  state.Set("toCreateProfiles", counts.profiles_new);
  state.Set("toCreateSpaces", counts.spaces_new);
  state.Set("alreadyMigratedSpaces", counts.spaces_already);
  base::ListValue notices;
  if (plan_changed_) {
    notices.Append("planChanged");
  }
  if (!CanStart()) {
    notices.Append("nothingTicked");
  }
  if (plan_.unknown_profile_spaces > 0) {
    notices.Append("defaultProfileBound");
  }
  if (plan_.favorites_left_behind > 0) {
    notices.Append("favoritesLeftBehind");
  }
  state.Set("notices", std::move(notices));
  std::string focus;
  for (const PhiHit& hit : hits()) {
    if (focus_key_ && hit.key == focus_key_) {
      focus = base::WideToUTF8(hit.name);
    }
  }
  state.Set("focus", focus);
  std::string json;
  base::JSONWriter::Write(state, &json);
  return json;
}

std::string PhiMigrationWindow::Drive(const std::string& action,
                                      const std::string& value) {
  if (action == "cancel") {
    Destroy();
    return std::string();
  }
  if (action == "profile") {
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (rows_[i].profile_directory == value) {
        if (rows_[i].no_spaces) {
          return "disabled";
        }
        SetProfile(static_cast<int>(i));
        return std::string();
      }
    }
    return "invalid_value";
  }
  if (action == "space") {
    for (size_t i = 0; i < rows_.size(); ++i) {
      for (size_t s = 0; s < rows_[i].spaces.size(); ++s) {
        if (rows_[i].spaces[s].id == value) {
          if (rows_[i].spaces[s].default_bound) {
            return "disabled";
          }
          SetSpace(static_cast<int>(i), static_cast<int>(s));
          return std::string();
        }
      }
    }
    return "invalid_value";
  }
  if (action == "history") {
    const std::optional<int> limit = PhiHistoryImportLimitFromToken(value);
    if (!limit) {
      return "invalid_value";
    }
    SetHistoryLimit(*limit);
    return std::string();
  }
  if (action == "start") {
    if (!CanStart()) {
      return "disabled";
    }
    return ResultToken(Start());
  }
  return "unknown_action";
}

}  // namespace phi_client
