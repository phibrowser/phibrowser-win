// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_archive_popover.h"

#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/memory/raw_ptr_exclusion.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_app_menu.h"
#include "client/phi_dwrite.h"
#include "client/phi_i18n.h"
#include "client/phi_popover.h"
#include "client/phi_shell_window.h"
#include "client/phi_tab_archive.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

// Metrics, in DIP.
constexpr int kPanelWidth = 280;
constexpr int kPanelHeight = 360;
constexpr int kRowHeight = 36;
constexpr int kListPad = 8;  // Horizontal list padding.
constexpr int kIconSize = 16;
constexpr int kIconGap = 10;
constexpr int kBottomBar = 33;

// hits_ keys: row i is i, the footer has its own key.
constexpr int kViewArchiveKey = -1;

// Favicons: a missing host is asked again on this tick, a few times at most
// (the framework fetches it in the background after the first miss).
constexpr UINT kFaviconRetryMs = 500;
constexpr int kFaviconAttempts = 6;

// A failed restore says why in a band above the footer for a moment.
constexpr int kErrorBand = 24;
constexpr UINT kErrorShowMs = 3000;

// Bumped by every Open(): a Restore() callback that outlives its popover
// (or lands on a newer one) recognises it is stale and does nothing.
uint64_t g_generation = 0;

void FillRect(HDC dc, const RECT& r, COLORREF color) {
  HBRUSH brush = ::CreateSolidBrush(color);
  ::FillRect(dc, &r, brush);
  ::DeleteObject(brush);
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
  return rest;
}

// The row's one-line label: the first member's title, else its host, else
// its URL, with " +N" for the other members of a split.
std::wstring RowTitle(const PhiTabArchiveRecord& record) {
  if (record.members.empty()) {
    return std::wstring();
  }
  const PhiTabArchiveRecord::Member& first = record.members.front();
  std::string label = first.title;
  if (label.empty()) {
    label = HostOf(first.url);
  }
  if (label.empty()) {
    label = first.url;
  }
  std::wstring title = base::UTF8ToWide(label);
  if (record.members.size() > 1) {
    title += L" +" + std::to_wstring(record.members.size() - 1);
  }
  return title;
}

class Popover : public PhiPopover {
 public:
  static Popover* instance;

  Popover(phi_framework::PhiFramework* framework,
          BrowserId browser,
          std::string profile_id,
          std::string space_id)
      : framework_(framework),
        browser_id_(browser.value),
        profile_id_(std::move(profile_id)),
        space_id_(std::move(space_id)) {}

  ~Popover() override = default;

  const std::string& space_id() const { return space_id_; }

  bool Open(HWND owner, const RECT& anchor, const PhiPalette& colors) {
    ClassSpec spec;
    spec.name = L"PhiArchivePopover";
    spec.style = CS_DBLCLKS;

    Options options;  // Activating, DWM-rounded, 500 ms opening grace.

    placement_.anchor = anchor;
    placement_.side = PhiPopoverSide::kAbove;
    placement_.gap_dip = 8;
    placement_.flip = false;  // The bottom-bar button always drops upward.
    placement_.monitor_from_owner = true;

    SIZE probe = {1, 1};
    if (!CreatePopover(spec, owner, probe, placement_, options)) {
      return false;
    }
    instance = this;  // Before Show(): activation churn can destroy us.
    SetPalette(PhiFlyoutPalette(colors));
    generation_ = ++g_generation;
    favicon_retry_ = NewTimer();
    error_timer_ = NewTimer();
    if (PhiTabArchive* archive = PhiTabArchive::Instance()) {
      observer_ = archive->AddObserver([this] { Refresh(); });
    }
    Refresh();
    Show();
    return true;
  }

 protected:
  void Paint(HDC dc, const RECT&) override {
    RECT client = {};
    ::GetClientRect(hwnd(), &client);
    PaintPanel(dc, client);
  }

  void OnTimerFired(UINT_PTR id) override {
    if (id == favicon_retry_.id()) {
      favicon_retry_.Stop();
      Invalidate();  // Paint asks again for the visible misses.
    } else if (id == error_timer_.id()) {
      error_timer_.Stop();
      error_key_.clear();
      ResizeToContent();
      UpdateScrollBounds();
      BuildHits();
      Invalidate();
    }
  }

  void OnHover(int hit, int) override {
    hover_row_ = -1;
    hover_footer_ = false;
    if (hit < 0) {
      return;
    }
    const int key = hits_[static_cast<size_t>(hit)].key;
    if (key == kViewArchiveKey) {
      hover_footer_ = true;
      return;
    }
    hover_row_ = key;
  }

  void OnWheel(int delta, POINT) override {
    scroll_ = std::max(
        0, std::min(max_scroll_, scroll_ - delta * Scaled(kRowHeight) /
                                               WHEEL_DELTA));
    BuildHits();
    Invalidate();
  }

  void OnClick(int hit, POINT) override {
    OnHover(hit, -1);
    if (hover_footer_) {
      OpenFullArchive();
      return;
    }
    if (hover_row_ >= 0 && hover_row_ < static_cast<int>(rows_.size())) {
      RestoreRow(static_cast<size_t>(hover_row_));
    }
  }

  LRESULT OnMessage(UINT message,
                    WPARAM wparam,
                    LPARAM lparam,
                    bool* handled) override {
    if (message == WM_LBUTTONDBLCLK) {
      // The second press of a double-click restores nothing more: the row
      // under it may already be the NEXT entry. Its release, however long
      // the press is held, is swallowed too.
      swallow_release_ = true;
      *handled = true;
      return 0;
    }
    if (message == WM_LBUTTONUP && swallow_release_) {
      swallow_release_ = false;
      *handled = true;
      return 0;
    }
    // That release may land outside the panel and never reach it: a new
    // press, or a lost capture, ends the double-click, so the next click
    // on a row is not swallowed in its place.
    if (message == WM_LBUTTONDOWN || message == WM_CAPTURECHANGED) {
      swallow_release_ = false;
    }
    return PhiPopover::OnMessage(message, wparam, lparam, handled);
  }

  void OnDpiChanged(UINT) override {
    // Placement again, not a resize in place: the panel hangs ABOVE its
    // button. The scroll bounds depend on the scaled row height.
    ResizeToContent();
    UpdateScrollBounds();
    BuildHits();
    Invalidate();
  }

  void ResizeToContent() {
    const int list_height = rows_.empty()
                                ? 120
                                : std::min(kPanelHeight, 6 +
                                    static_cast<int>(rows_.size()) * kRowHeight);
    const int height = std::min(kPanelHeight, list_height + kBottomBar +
        (error_key_.empty() ? 0 : kErrorBand));
    Reposition(placement_, {Scaled(kPanelWidth), Scaled(height)});
  }

  void OnNcDestroy() override {
    favicon_retry_.Stop();
    error_timer_.Stop();
    if (observer_ != 0) {
      if (PhiTabArchive* archive = PhiTabArchive::Instance()) {
        archive->RemoveObserver(observer_);
      }
      observer_ = 0;
    }
    PhiPopover::RecordClose(owner());
    if (instance == this) {
      instance = nullptr;
    }
  }

 private:
  struct FaviconAttempts {
    int count = 0;
    uint64_t next_ms = 0;  // No new ask for this host before this tick.
  };

  struct Icon {
    std::vector<unsigned char> bgra;
    int width = 0;
    int height = 0;
  };

  HFONT TitleFont() { return fonts().Get(13, FW_NORMAL); }
  HFONT SmallFont() { return fonts().Get(11, FW_NORMAL); }
  HFONT GlyphFont() {
    PhiFontDesc desc;
    desc.size = 12;
    desc.face = PhiIconFaceName();
    return fonts().Get(desc);
  }

  // The archive of this profile, kept to the Space the popover was opened
  // for. List() is newest first and leaves pending entries out.
  void Refresh() {
    rows_.clear();
    if (PhiTabArchive* archive = PhiTabArchive::Instance()) {
      for (PhiTabArchiveRecord& record : archive->List(profile_id_)) {
        if (record.source_space_id == space_id_ && !record.members.empty()) {
          rows_.push_back(std::move(record));
        }
      }
    }
    ResizeToContent();
    UpdateScrollBounds();
    BuildHits();
    Invalidate();
  }

  void UpdateScrollBounds() {
    const RECT list = ListRect();
    const int list_h = static_cast<int>(list.bottom - list.top);
    max_scroll_ = std::max(
        0, static_cast<int>(rows_.size()) * Scaled(kRowHeight) - list_h);
    scroll_ = std::min(scroll_, max_scroll_);
  }

  // THE layout pass: every visible row and the footer link, into the
  // base's hit list. Re-run whenever the rows or the scroll offset move.
  void BuildHits() {
    ClearHits();
    const RECT list = ListRect();
    for (size_t i = 0; i < rows_.size(); ++i) {
      const RECT row = RowRect(static_cast<int>(i));
      RECT visible = row;
      visible.top = std::max(row.top, list.top);
      visible.bottom = std::min(row.bottom, list.bottom);
      if (visible.bottom <= visible.top) {
        continue;
      }
      AddHit(visible, static_cast<int>(i), RowTitle(rows_[i]),
             PhiHitRole::kListItem, false, rows_[i].id != restoring_id_);
    }
    AddHit(FooterRect(), kViewArchiveKey,
           PhiStr("app.historyMenu.viewArchive"), PhiHitRole::kButton);
  }

  RECT ListRect() const {
    RECT rc;
    ::GetClientRect(hwnd(), &rc);
    rc.top += Scaled(6);
    rc.bottom -= Scaled(kBottomBar);
    if (!error_key_.empty()) {
      rc.bottom -= Scaled(kErrorBand);
    }
    return rc;
  }

  RECT RowRect(int index) const {
    const RECT list = ListRect();
    const int top = list.top + index * Scaled(kRowHeight) - scroll_;
    return {list.left + Scaled(kListPad), top,
            list.right - Scaled(kListPad), top + Scaled(kRowHeight)};
  }

  RECT FooterRect() {
    RECT rc;
    ::GetClientRect(hwnd(), &rc);
    RECT measure = {0, 0, 0, 0};
    HDC dc = ::GetDC(hwnd());
    HGDIOBJ old = ::SelectObject(dc, SmallFont());
    PhiDrawTextAA(dc, PhiStr("app.historyMenu.viewArchive"), -1, &measure,
                  DT_CALCRECT | DT_SINGLELINE);
    ::SelectObject(dc, old);
    ::ReleaseDC(hwnd(), dc);
    const int w = measure.right + Scaled(8 + 4 + 10 + 8);
    const int h = measure.bottom + Scaled(8);
    const int mid = rc.bottom - Scaled(kBottomBar) / 2;
    return {rc.right - Scaled(12) - w, mid - h / 2, rc.right - Scaled(12),
            mid + h / 2};
  }

  // The cached favicon for `url`'s host, asking the framework on a miss.
  // The framework's pointer only lives until its next call: copy it out.
  const Icon* Favicon(const std::string& url) {
    const std::string host = HostOf(url);
    if (host.empty()) {
      return nullptr;
    }
    if (auto it = favicons_.find(host); it != favicons_.end()) {
      return &it->second;
    }
    // One ask per host per retry tick, however many rows share it and
    // however often the panel repaints, so the budget spans real time.
    FaviconAttempts& attempts = favicon_attempts_[host];
    const uint64_t now = ::GetTickCount64();
    if (!framework_ || attempts.count >= kFaviconAttempts ||
        now < attempts.next_ms) {
      return nullptr;
    }
    ++attempts.count;
    attempts.next_ms = now + kFaviconRetryMs / 2;  // The tick may run early.
    int w = 0, h = 0;
    const unsigned char* pixels =
        framework_->FaviconForUrlBgra(browser_id_, url.c_str(), &w, &h);
    if (!pixels || w <= 0 || h <= 0) {
      if (attempts.count < kFaviconAttempts && !favicon_retry_.running()) {
        favicon_retry_.Start(kFaviconRetryMs);
      }
      return nullptr;
    }
    // SAFETY: FaviconForUrlBgra reports the size of the buffer it returned.
    const auto span = UNSAFE_BUFFERS(base::span<const unsigned char>(
        pixels, static_cast<size_t>(w) * static_cast<size_t>(h) * 4));
    Icon icon;
    icon.bgra.assign(span.begin(), span.end());
    icon.width = w;
    icon.height = h;
    return &favicons_.emplace(host, std::move(icon)).first->second;
  }

  void PaintEmpty(HDC dc, const RECT& list) {
    const PhiPalette& p = palette();
    const int mid = (list.top + list.bottom) / 2;
    HGDIOBJ old = ::SelectObject(dc, TitleFont());
    ::SetTextColor(dc, p.label);
    RECT title = {list.left + Scaled(16), mid - Scaled(20),
                  list.right - Scaled(16), mid};
    PhiDrawTextAA(dc, PhiStr("history.empty.title.archives"), -1, &title,
                  DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    ::SelectObject(dc, SmallFont());
    ::SetTextColor(dc, p.label_dim);
    RECT message = {list.left + Scaled(16), mid + Scaled(4),
                    list.right - Scaled(16), list.bottom};
    PhiDrawTextAA(dc, PhiStr("history.empty.message.archives"), -1, &message,
                  DT_CENTER | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    ::SelectObject(dc, old);
  }

  void PaintRow(HDC dc, size_t i, const RECT& row) {
    const PhiPalette& p = palette();
    const PhiTabArchiveRecord& record = rows_[i];
    if (hover_row_ == static_cast<int>(i)) {
      PhiFillRoundRectAA(dc, row, Scaled(6), p.hover_strong);
    }
    const int mid = (row.top + row.bottom) / 2;
    const int icon_px = Scaled(kIconSize);
    const RECT icon = {row.left + Scaled(8), mid - icon_px / 2,
                       row.left + Scaled(8) + icon_px,
                       mid - icon_px / 2 + icon_px};
    if (const Icon* favicon = Favicon(record.members.front().url)) {
      PhiDrawBgra(dc, icon, favicon->bgra.data(), favicon->width,
                  favicon->height);
    } else {
      PhiFillRoundRectAA(dc, icon, Scaled(4), p.hover);
    }

    RECT text = {icon.right + Scaled(kIconGap), row.top,
                 row.right - Scaled(8), row.bottom};
    HGDIOBJ old = ::SelectObject(dc, SmallFont());
    if (record.from_kiosk) {
      const wchar_t* kiosk = PhiStr("history.archiveFilter.kiosk");
      RECT measure = {0, 0, 0, 0};
      PhiDrawTextAA(dc, kiosk, -1, &measure, DT_CALCRECT | DT_SINGLELINE);
      RECT tag = {text.right - measure.right, row.top, text.right,
                  row.bottom};
      ::SetTextColor(dc, p.label_dim);
      PhiDrawTextAA(dc, kiosk, -1, &tag,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      text.right = tag.left - Scaled(8);
    }
    ::SelectObject(dc, TitleFont());
    ::SetTextColor(dc, record.id == restoring_id_ ? p.label_tertiary : p.label);
    const std::wstring title = RowTitle(record);
    PhiDrawTextAA(dc, title.c_str(), -1, &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    ::SelectObject(dc, old);
  }

  void PaintPanel(HDC dc, const RECT& client) {
    const PhiPalette& p = palette();
    FillRect(dc, client, p.window_bg);
    ::SetBkMode(dc, TRANSPARENT);

    const RECT list = ListRect();
    if (rows_.empty()) {
      PaintEmpty(dc, list);
    }
    const int saved = ::SaveDC(dc);
    ::IntersectClipRect(dc, list.left, list.top, list.right, list.bottom);
    for (size_t i = 0; i < rows_.size(); ++i) {
      const RECT row = RowRect(static_cast<int>(i));
      if (row.bottom <= list.top || row.top >= list.bottom) {
        continue;
      }
      PaintRow(dc, i, row);
    }
    ::RestoreDC(dc, saved);

    if (!error_key_.empty()) {
      RECT band = {client.left + Scaled(16), list.bottom,
                   client.right - Scaled(16), list.bottom + Scaled(kErrorBand)};
      HGDIOBJ old = ::SelectObject(dc, SmallFont());
      ::SetTextColor(dc, p.error);
      PhiDrawTextAA(dc, PhiStr(error_key_.c_str()), -1, &band,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
      ::SelectObject(dc, old);
    }

    // Bottom bar: divider + trailing "View Archive ›".
    RECT bar = client;
    bar.top = client.bottom - Scaled(kBottomBar);
    FillRect(dc, bar, p.window_bg);
    RECT divider = {bar.left, bar.top, bar.right, bar.top + 1};
    FillRect(dc, divider, PhiBlend(p.label, p.window_bg, 26));
    const RECT button = FooterRect();
    if (hover_footer_) {
      PhiFillRoundRectAA(dc, button, Scaled(6),
                         PhiBlend(p.accent, p.window_bg, 15));
    }
    HGDIOBJ old = ::SelectObject(dc, SmallFont());
    ::SetTextColor(dc, p.accent);
    RECT text = {button.left + Scaled(8), button.top,
                 button.right - Scaled(18), button.bottom};
    PhiDrawTextAA(dc, PhiStr("app.historyMenu.viewArchive"), -1, &text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    ::SelectObject(dc, GlyphFont());
    RECT chevron = {text.right, button.top, button.right, button.bottom};
    PhiDrawTextAA(dc, L"", 1, &chevron,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    ::SelectObject(dc, old);

    // Hairline border, Windows 10 only (DWM draws it along the curve on 11).
    if (dwm_rounded()) {
      return;
    }
    HPEN pen = ::CreatePen(PS_SOLID, 1, p.border);
    HGDIOBJ old_pen = ::SelectObject(dc, pen);
    HGDIOBJ old_brush = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
    ::Rectangle(dc, client.left, client.top, client.right, client.bottom);
    ::SelectObject(dc, old_brush);
    ::SelectObject(dc, old_pen);
    ::DeleteObject(pen);
  }

  // Restores one entry into the Space the popover lists. The archive
  // removes the record and notifies (Refresh() drops the row) BEFORE `done`
  // runs, and `done` may run inside Restore() itself.
  void RestoreRow(size_t index) {
    // A double-click's second press and release never get here (see
    // OnMessage), so the row under them is never restored by mistake.
    PhiTabArchive* archive = PhiTabArchive::Instance();
    if (!archive || !restoring_id_.empty()) {
      return;
    }
    const std::string id = rows_[index].id;  // A copy: rows_ is rebuilt.
    restoring_id_ = id;
    error_key_.clear();
    error_timer_.Stop();
    UpdateScrollBounds();
    BuildHits();
    Invalidate();
    const uint64_t generation = generation_;
    archive->Restore(
        {id}, space_id_,
        [generation, id](const std::set<std::string>& restored,
                         const std::string& error) {
          Popover* self = instance;
          if (!self || self->generation_ != generation) {
            return;
          }
          self->OnRestored(restored.count(id) > 0 && error.empty(), error);
        });
  }

  void OnRestored(bool ok, const std::string& error) {
    restoring_id_.clear();
    if (!ok) {
      error_key_ = error.empty() ? "history.error.unavailable" : error;
      error_timer_.Start(kErrorShowMs);
    }
    ResizeToContent();
    UpdateScrollBounds();
    BuildHits();
    Invalidate();
  }

  // Opening the History page refocuses and destroys this panel: resolve
  // the shell's menu first, dismiss, then run the command without touching
  // a member again.
  void OpenFullArchive() {
    PhiShellWindow* shell = PhiShellWindow::FromHwnd(owner());
    PhiAppMenu* bar = shell ? shell->app_menu() : nullptr;
    Dismiss();
    if (bar) {
      bar->OnCommand(kCmdViewArchive);
    }
  }

  // Not rewritten to raw_ptr: the popover lives strictly inside the
  // framework's lifetime (owned popup of the shell window).
  RAW_PTR_EXCLUSION phi_framework::PhiFramework* framework_;
  int64_t browser_id_;
  std::string profile_id_;
  std::string space_id_;
  Placement placement_;
  Timer favicon_retry_;
  Timer error_timer_;
  uint64_t generation_ = 0;
  std::string restoring_id_;   // The entry whose Restore() is in flight.
  bool swallow_release_ = false;  // A double-click's second release.
  std::string error_key_;      // A history.error.* key while shown.
  int observer_ = 0;
  std::vector<PhiTabArchiveRecord> rows_;
  std::map<std::string, Icon> favicons_;            // By host.
  std::map<std::string, FaviconAttempts> favicon_attempts_;  // By host.
  int scroll_ = 0;
  int max_scroll_ = 0;
  int hover_row_ = -1;
  bool hover_footer_ = false;
};

Popover* Popover::instance = nullptr;

}  // namespace

void PhiArchivePopover::Toggle(HWND owner,
                               const RECT& anchor_screen,
                               const PhiPalette& palette,
                               phi_framework::PhiFramework* framework,
                               BrowserId browser,
                               const std::string& profile_id,
                               const std::string& space_id) {
  if (Popover::instance) {
    Popover::instance->Dismiss();
    return;
  }
  // The click that dismissed the popover (deactivating it) must not
  // immediately reopen it.
  if (PhiPopover::ShouldSuppressReopen(owner)) {
    return;
  }
  Popover* popover = new Popover(framework, browser, profile_id, space_id);
  popover->DeleteWhenDestroyed();
  if (!popover->Open(owner, anchor_screen, palette)) {
    delete popover;
  }
}

void PhiArchivePopover::NoteActiveSpace(HWND owner,
                                        const std::string& space_id) {
  // Restoring into the Space that left would switch the window back to it.
  Popover* popover = Popover::instance;
  if (popover && popover->owner() == owner &&
      popover->space_id() != space_id) {
    popover->Dismiss();
  }
}

}  // namespace phi_client
