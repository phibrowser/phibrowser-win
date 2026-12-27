// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_native_pages_host.h"

#include <algorithm>
#include <array>

#include "client/phi_bookmark_manager.h"
#include "client/phi_history_page.h"
#include "client/phi_new_tab_page.h"
#include "client/phi_shell_window.h"

namespace phi_client {

PhiNativePagesHost::PhiNativePagesHost(PhiNativePagesShell* shell)
    : shell_(shell) {}

PhiNativePagesHost::~PhiNativePagesHost() = default;

void PhiNativePagesHost::Shutdown() {
  bookmark_manager_.reset();
  history_page_.reset();
  for (auto& page : pages_) {
    page.reset();
  }
}

bool PhiNativePagesHost::bookmark_page_mounted() const {
  return bookmark_manager_ && bookmark_manager_->visible();
}

bool PhiNativePagesHost::history_page_mounted() const {
  return history_page_ && history_page_->visible();
}

bool PhiNativePagesHost::PageMounted(int slot) const {
  return pages_[slot] && pages_[slot]->visible();
}

bool PhiNativePagesHost::ntp_mounted() const {
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot)) {
      return true;
    }
  }
  return false;
}

HWND PhiNativePagesHost::PageCovering(const RECT& screen_rect) const {
  const auto covers = [&screen_rect](HWND page) {
    RECT rect = {};
    return page && ::IsWindowVisible(page) && ::GetWindowRect(page, &rect) &&
           rect.left <= screen_rect.left && rect.top <= screen_rect.top &&
           rect.right >= screen_rect.right &&
           rect.bottom >= screen_rect.bottom;
  };
  if (bookmark_page_mounted() && covers(bookmark_manager_->hwnd())) {
    return bookmark_manager_->hwnd();
  }
  if (history_page_mounted() && covers(history_page_->hwnd())) {
    return history_page_->hwnd();
  }
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot) && covers(pages_[slot]->hwnd())) {
      return pages_[slot]->hwnd();
    }
  }
  return nullptr;
}

PhiNewTabPage* PhiNativePagesHost::ActivePage() const {
  const int active = shell_->NativePagesActiveTabId();
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot) &&
        (pages_[slot]->tab_id() == 0 || pages_[slot]->tab_id() == active)) {
      return pages_[slot].get();
    }
  }
  return nullptr;
}

PhiNewTabPage* PhiNativePagesHost::FocusedPage() const {
  const HWND focus = ::GetFocus();
  if (!focus) {
    return nullptr;
  }
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot) &&
        (focus == pages_[slot]->hwnd() || focus == pages_[slot]->field())) {
      return pages_[slot].get();
    }
  }
  return nullptr;
}

void PhiNativePagesHost::RaiseNtp() {
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot)) {
      ::SetWindowPos(pages_[slot]->hwnd(), HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
  }
}

HWND PhiNativePagesHost::ntp_field() const {
  PhiNewTabPage* page = FocusedPage();
  if (!page) {
    page = ActivePage();
  }
  return page ? page->field() : nullptr;
}

bool PhiNativePagesHost::NtpBoxScreenRect(RECT* out) const {
  PhiNewTabPage* page = FocusedPage();
  if (!page) {
    page = ActivePage();
  }
  if (!page || !out) {
    return false;
  }
  *out = page->BoxScreenRect();
  return true;
}

bool PhiNativePagesHost::ntp_wants_focus() const {
  PhiNewTabPage* page = ActivePage();
  return page && page->WantsFocus();
}

void PhiNativePagesHost::FocusNtpField() {
  if (PhiNewTabPage* page = ActivePage()) {
    page->FocusField();
  }
}

bool PhiNativePagesHost::HideNtpControls() {
  PhiNewTabPage* page = ActivePage();
  if (!page) {
    return false;
  }
  page->HideControls();
  return true;
}

// The bookmark route: the Mac's URL-driven mount, refused off the record
// where there is nothing stored to manage.
bool PhiNativePagesHost::WantsBookmarkPage() const {
  return !shell_->NativePagesIncognito() &&
         PhiBookmarkManager::IsManagerUrl(shell_->NativePagesActiveUrl());
}

// The History route (PHI-2287): chrome://history and its Archived Tabs
// path. Off the record it still mounts, to say History is unavailable there
// (the Mac's unavailable state).
bool PhiNativePagesHost::WantsHistoryPage() const {
  return !shell_->NativePagesIsAgent() &&
         !shell_->NativePagesContentFullscreen() &&
         PhiHistoryPage::IsHistoryUrl(shell_->NativePagesActiveUrl());
}

// The new-tab route outside a split: the ACTIVE tab sits on a new-tab URL
// — or the browser has no tabs at all (placeholder mode), where the page's
// omnibox is the way back in.
bool PhiNativePagesHost::WantsNtp() const {
  if (shell_->NativePagesIsAgent() || shell_->NativePagesContentFullscreen()) {
    return false;
  }
  if (shell_->NativePagesPlaceholding()) {
    return true;
  }
  return PhiNewTabPage::IsNewTabUrl(shell_->NativePagesActiveUrl());
}

std::array<PhiNativePagesHost::Placement, PhiNativePagesHost::kSlots>
PhiNativePagesHost::ComputePlacements() const {
  std::array<Placement, kSlots> out;
  if (shell_->NativePagesIsAgent() || shell_->NativePagesContentFullscreen()) {
    return out;
  }
  const std::vector<NativePane> panes = shell_->NativePagesSplitPanes();
  if (panes.empty()) {
    // The one page over the card, keyed by the active tab's URL. A tab the
    // Sidecar's web page draws gets no page (kWeb) or only a blank cover
    // while that page loads (kWebLoading); the placeholder has no tab.
    out[0].wanted = WantsNtp();
    if (out[0].wanted && !shell_->NativePagesPlaceholding()) {
      const NtpRoute route =
          shell_->NativePagesNtpRoute(shell_->NativePagesActiveTabId());
      out[0].wanted = route != NtpRoute::kWeb;
      out[0].cover = route == NtpRoute::kWebLoading;
    }
    return out;
  }
  // A page per new-tab pane, over that pane; a web pane keeps Chromium's
  // content. Both panes may be new tabs — that is the "split of two new
  // tabs" the sidebar can form, and it shows as two pages side by side.
  const int count = std::min<int>(kSlots, static_cast<int>(panes.size()));
  for (int slot = 0; slot < count; ++slot) {
    if (!PhiNewTabPage::IsNewTabUrl(panes[slot].url)) {
      continue;
    }
    // A pane the Sidecar's web page draws is its own document, as on the
    // Mac; it needs a page here only as the cover while that page loads.
    const NtpRoute route = shell_->NativePagesNtpRoute(panes[slot].tab_id);
    if (route == NtpRoute::kWeb) {
      continue;
    }
    out[slot].cover = route == NtpRoute::kWebLoading;
    out[slot].wanted = true;
    out[slot].tab_id = panes[slot].tab_id;
    out[slot].pane = true;
    out[slot].rect = panes[slot].rect;
  }
  return out;
}

void PhiNativePagesHost::SyncBookmarkPage() {
  if (!WantsBookmarkPage()) {
    if (bookmark_manager_) {
      bookmark_manager_->Hide();
    }
    return;
  }
  if (!bookmark_manager_) {
    bookmark_manager_ =
        std::make_unique<PhiBookmarkManager>(shell_->NativePagesOwner());
  }
  if (bookmark_manager_->visible()) {
    bookmark_manager_->Reposition();
    bookmark_manager_->Refresh();
  } else {
    bookmark_manager_->Show();
  }
}

void PhiNativePagesHost::SyncHistoryPage() {
  if (!WantsHistoryPage()) {
    if (history_page_) {
      history_page_->Hide();
    }
    return;
  }
  if (!history_page_) {
    history_page_ = std::make_unique<PhiHistoryPage>(shell_->NativePagesOwner());
  }
  history_page_->Show(
      PhiHistoryPage::IsArchiveUrl(shell_->NativePagesActiveUrl()),
        shell_->NativePagesActiveTabId());
  ::UpdateWindow(history_page_->hwnd());
}

void PhiNativePagesHost::SyncNtpSlot(int slot, const Placement& want) {
  std::unique_ptr<PhiNewTabPage>& page = pages_[slot];
  if (!want.wanted) {
    if (PageMounted(slot)) {
      const HWND focus = ::GetFocus();
      const bool had_focus =
          (focus && (focus == page->hwnd() || focus == page->field())) ||
          shell_->NativePagesSidebarTookKeyboard();
      page->Hide();
      if (had_focus) {
        // Never leave the keyboard on a hidden field.
        shell_->NativePagesFocusContent();
      }
    }
    return;
  }
  if (!page) {
    page = std::make_unique<PhiNewTabPage>(shell_->NativePagesOwner());
  }
  // The unsplit placement uses zero as a layout sentinel. The page still
  // needs the actual tab identity so its field can restore the right draft.
  const int page_tab = want.tab_id ? want.tab_id : shell_->NativePagesActiveTabId();
  page->SetPlacement(page_tab, want.pane ? &want.rect : nullptr);
  page->SetSidecarCover(want.cover);
  const bool active = want.tab_id == 0 ||
                      want.tab_id == shell_->NativePagesActiveTabId();
  // An empty window under the Omnibox behaviour: the page is only the
  // blank ground under the floating omnibox (NativePagesBlankPlaceholder) —
  // controls hidden, never focused.
  // A cover over the loading Sidecar page is the same blank ground.
  const bool blank = want.cover ||
                     (!want.pane && shell_->NativePagesPlaceholding() &&
                      shell_->NativePagesBlankPlaceholder());
  if (page->visible() && blank) {
    if (page->controls_hidden()) {
      page->Refresh();  // A palette ramp repaints it with the chrome.
    } else {
      page->HideControls();
      if (want.cover && active) {
        // The field that just hid may have held the keyboard.
        FocusContentIfIdle();
      }
    }
    return;
  }
  if (page->visible()) {
    // Controls blanked by a commit come back once that navigation is no
    // longer the active tab's business: another tab is active, or the load
    // ended and this tab is still a new tab (a new-tab URL typed in, a
    // navigation that never left).
    if (page->controls_hidden() &&
        !(active && shell_->NativePagesCommitPending())) {
      page->Reset();
      if (active) {
        FocusNtpIfIdle();
      }
    } else {
      page->Refresh();  // A palette ramp repaints it with the chrome.
    }
    return;
  }
  page->Show();
  if (blank) {
    page->HideControls();
  }
  // Painted now, not on a later WM_PAINT: the shell sits on a translucent
  // backdrop, so a page shown but not yet painted lets the desktop through
  // the pane for a frame (switching to a new-tab tab blinked).
  ::UpdateWindow(page->hwnd());
  if (const HWND shell = shell_->NativePagesShellWindow()) {
    // The corner caps go back on top of the page, as they ride the browser.
    shell_->NativePagesRaiseCaps();
    // viewDidAppear focuses the omnibox — in the window the user is in, and
    // only the ACTIVE pane's: a background window mounting its page must
    // not pull the focus over, and the other pane's page must not pull it
    // off the active pane.
    if (active && !blank && ::GetForegroundWindow() == shell) {
      FocusNtpIfIdle();
    } else if (active && want.cover && ::GetForegroundWindow() == shell) {
      // The keyboard goes to the Sidecar page under the cover, not to a
      // field: its early-key capture keeps what is typed before it loads,
      // and nothing has to move when the cover lifts.
      FocusContentIfIdle();
    }
  }
}

void PhiNativePagesHost::SyncNtp() {
  if (shell_->NativePagesSwapPending()) {
    // A Space switch is mid-slide: the page arrives (or leaves) with the
    // content, when the slide's completion re-runs this — the Mac reveals
    // the target Space's content, native page included, on completion.
    return;
  }
  const std::array<Placement, kSlots> want = ComputePlacements();
  for (int slot = 0; slot < kSlots; ++slot) {
    SyncNtpSlot(slot, want[slot]);
  }
}

void PhiNativePagesHost::MountNtpForReveal() {
  const std::array<Placement, kSlots> want = ComputePlacements();
  for (int slot = 0; slot < kSlots; ++slot) {
    if (!want[slot].wanted) {
      continue;
    }
    SyncNtpSlot(slot, want[slot]);
    if (PageMounted(slot)) {
      // Painted now: a GDI paint made in this turn lands before the window
      // shows that follow it, an invalidation left to WM_PAINT does not.
      ::UpdateWindow(pages_[slot]->hwnd());
    }
  }
}

void PhiNativePagesHost::Sync() {
  SyncBookmarkPage();
  SyncHistoryPage();
  SyncNtp();
}

void PhiNativePagesHost::SyncIfRouteChanged() {
  const HWND shell = shell_->NativePagesShellWindow();
  if (!shell) {
    return;
  }
  const bool mounted = bookmark_page_mounted();
  bool post = mounted != WantsBookmarkPage();
  post = post || history_page_mounted() != WantsHistoryPage();
  if (history_page_mounted() && WantsHistoryPage()) {
    // Visits <-> Archived Tabs is a route change too.
    history_page_->Show(
        PhiHistoryPage::IsArchiveUrl(shell_->NativePagesActiveUrl()),
        shell_->NativePagesActiveTabId());
  }
  const std::array<Placement, kSlots> want = ComputePlacements();
  const int active = shell_->NativePagesActiveTabId();
  for (int slot = 0; slot < kSlots; ++slot) {
    const bool up = PageMounted(slot);
    if (up != want[slot].wanted) {
      post = true;
      continue;
    }
    if (!up) {
      continue;
    }
    PhiNewTabPage* page = pages_[slot].get();
    if (page->tab_id() != want[slot].tab_id) {
      post = true;  // The pane changed hands (a swap): remount for it.
      continue;
    }
    if (want[slot].cover && !page->controls_hidden()) {
      post = true;  // A native page turns into the Sidecar page's cover.
    }
    // A page blanked by a commit whose navigation is over (or belongs to
    // another tab now) needs the sync too, to bring its controls back.
    const bool this_active = page->tab_id() == 0 || page->tab_id() == active;
    if (page->controls_hidden() && !want[slot].cover &&
        !(this_active && shell_->NativePagesCommitPending())) {
      post = true;
    }
    // In place: the pane Chromium laid out, and the palette.
    page->SetPlacement(want[slot].tab_id,
                       want[slot].pane ? &want[slot].rect : nullptr);
    page->Refresh();  // Palette ramps repaint it with the chrome.
  }
  if (post) {
    ::PostMessageW(shell, kMsgPhiSyncNativePages, 0, 0);
  }
}

void PhiNativePagesHost::Reposition() {
  if (bookmark_page_mounted()) {
    bookmark_manager_->Reposition();
  }
  if (history_page_mounted()) {
    history_page_->Reposition();
  }
  if (!ntp_mounted()) {
    return;
  }
  // Chromium may have moved the panes (a divider drag) with no route
  // change: re-read where each mounted page's pane is now.
  const std::array<Placement, kSlots> want = ComputePlacements();
  for (int slot = 0; slot < kSlots; ++slot) {
    if (!PageMounted(slot)) {
      continue;
    }
    PhiNewTabPage* page = pages_[slot].get();
    if (want[slot].wanted && want[slot].tab_id == page->tab_id()) {
      page->SetPlacement(want[slot].tab_id,
                         want[slot].pane ? &want[slot].rect : nullptr);
    }
    page->Reposition();
  }
}

void PhiNativePagesHost::Refresh() {
  if (history_page_mounted()) {
    history_page_->Refresh();
  }
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot)) {
      pages_[slot]->Refresh();
    }
  }
}

void PhiNativePagesHost::ApplyTextSize() {
  for (int slot = 0; slot < kSlots; ++slot) {
    if (PageMounted(slot)) pages_[slot]->ApplyTextSize();
  }
}

void PhiNativePagesHost::FocusNtpIfIdle() {
  const HWND shell = shell_->NativePagesShellWindow();
  PhiNewTabPage* page = ActivePage();
  if (!page || !shell || ::GetForegroundWindow() != shell) {
    return;
  }
  const HWND focus = ::GetFocus();
  if (focus && focus != shell &&
      focus != shell_->NativePagesContentWindow() &&
      focus != page->hwnd() && focus != page->field()) {
    return;  // The user is in another control (the address field, a panel).
  }
  page->FocusField();
}

void PhiNativePagesHost::FocusContentIfIdle() {
  const HWND shell = shell_->NativePagesShellWindow();
  if (!shell || ::GetForegroundWindow() != shell) {
    return;
  }
  const HWND focus = ::GetFocus();
  const bool on_page = [&] {
    for (int slot = 0; slot < kSlots; ++slot) {
      if (pages_[slot] && (focus == pages_[slot]->hwnd() ||
                           focus == pages_[slot]->field())) {
        return true;
      }
    }
    return false;
  }();
  if (focus && focus != shell && !on_page) {
    return;  // The user is in another control (the address field, a panel).
  }
  shell_->NativePagesFocusContent();
}

void PhiNativePagesHost::ResetNtp() {
  if (PhiNewTabPage* page = ActivePage()) {
    page->Reset();
    FocusNtpIfIdle();
    return;
  }
  SyncNtp();
}

}  // namespace phi_client
