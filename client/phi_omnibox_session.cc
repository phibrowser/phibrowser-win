// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_omnibox_session.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <imm.h>
#include <winhttp.h>
#include <windowsx.h>

#include <algorithm>
#include <cwctype>
#include <iterator>
#include <optional>
#include <utility>

#include "base/auto_reset.h"
#include "base/json/json_reader.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_dwrite.h"
#include "client/phi_floating_omnibox.h"
#include "client/phi_i18n.h"
#include "client/phi_text_size.h"
#include "client/phi_panel.h"
#include "client/phi_shell_menus.h"

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "imm32.lib")

namespace phi_client {

namespace {

// Omnibox suggestion dropdown metrics (DIP).
constexpr int kRowHeight = 36;
constexpr int kMaxRows = 8;
constexpr int kPopupPad = 12;   // The list's total vertical padding.
constexpr int kPopupInset = 6;  // Half of it, above the first row.

// The EDIT class's own window procedure, captured the first time a field is
// subclassed. PROCESS-WIDE on purpose: every address field in every shell
// window is an EDIT, so they all chain to the same base proc, and the value
// is a constant of the class rather than state of any one window. It is a
// plain pointer with no destructor, so it costs nothing at exit.
WNDPROC g_edit_base_proc = nullptr;
// The field whose drawing FieldProc is holding back (LockWindowUpdate), or
// null. One at a time, as the lock itself is.
HWND g_held_field = nullptr;

// Reads the whole text of an EDIT.
std::wstring TextOf(HWND edit) {
  const int len = ::GetWindowTextLengthW(edit);
  std::vector<wchar_t> buffer(static_cast<size_t>(len) + 1, L'\0');
  if (len > 0) {
    ::GetWindowTextW(edit, buffer.data(), len + 1);
  }
  return std::wstring(buffer.data());
}

// Selects all of an EDIT with the caret at the START, so a URL longer than the
// field keeps its host in view, not its tail. EM_SETSEL cannot: the EDIT
// scrolls to the end of a selection whichever way round it is set. Shift+Home
// from the end does it, with the thread's key state put back straight after.
void SelectWholeField(HWND edit) {
  const int length = ::GetWindowTextLengthW(edit);
  ::SendMessageW(edit, EM_SETSEL, length, length);
  BYTE keys[256] = {};
  if (!::GetKeyboardState(keys)) {
    ::SendMessageW(edit, EM_SETSEL, 0, -1);
    return;
  }
  const BYTE shift = keys[VK_SHIFT];
  keys[VK_SHIFT] |= 0x80;
  ::SetKeyboardState(keys);
  // Use the subclass so the native selection gets the same opaque repaint
  // as a physical key press.
  ::SendMessageW(edit, WM_KEYDOWN, VK_HOME, 0);
  keys[VK_SHIFT] = shift;
  ::SetKeyboardState(keys);
}

// The clipboard's Unicode text, or empty.
std::wstring ClipboardText(HWND owner) {
  std::wstring text;
  if (::OpenClipboard(owner)) {
    if (HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
      if (const wchar_t* chars =
              static_cast<const wchar_t*>(::GlobalLock(data))) {
        text = chars;
        ::GlobalUnlock(data);
      }
    }
    ::CloseClipboard();
  }
  return text;
}

bool IsCompleteWebUrl(const std::wstring& text) {
  const std::wstring url = PhiOmniboxTrimTyped(text);
  URL_COMPONENTS parts = {sizeof(parts)};
  parts.dwHostNameLength = static_cast<DWORD>(-1);
  return ::WinHttpCrackUrl(url.c_str(), 0, 0, &parts) &&
         (parts.nScheme == INTERNET_SCHEME_HTTP ||
          parts.nScheme == INTERNET_SCHEME_HTTPS) &&
         parts.dwHostNameLength > 0;
}

RECT ToRect(const SidebarRect& r) {
  return RECT{r.left, r.top, r.right, r.bottom};
}

LRESULT CALLBACK PopupProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  if (msg == WM_NCDESTROY) {
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);  // See ShellWndProc.
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
  }
  auto* self = reinterpret_cast<PhiOmniboxSession*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_PAINT: {
      PAINTSTRUCT ps = {};
      HDC dc = ::BeginPaint(hwnd, &ps);
      if (self) {
        self->PaintPopup(hwnd, dc);
      }
      ::EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE:
      if (self) {
        // The hover wash leaves with the pointer (WM_MOUSELEAVE below).
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
        ::TrackMouseEvent(&track);
        self->PopupHover(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
      }
      return 0;
    case WM_MOUSELEAVE:
      if (self) {
        self->PopupHover(-1, -1);
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (self) {
        self->PopupClick(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
      }
      return 0;
  }
  return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

ATOM EnsurePopupClass() {
  static const ATOM atom = [] {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &PopupProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PhiOmniboxPopup";
    return ::RegisterClassExW(&wc);
  }();
  return atom;
}

}  // namespace

// --- Lifetime ------------------------------------------------------------

PhiOmniboxSession::PhiOmniboxSession(PhiOmniboxShell* shell) : shell_(shell) {}

PhiOmniboxSession::~PhiOmniboxSession() {
  // The EDIT is a child of the shell window and dies with it; the popup is
  // a top-level window of ours, so it goes here.
  if (popup_ && ::IsWindow(popup_)) {
    ::DestroyWindow(popup_);
  }
  popup_ = nullptr;
  if (floating_) {
    // Self-deleting; it must not call back into a session that is going.
    PhiFloatingOmnibox* card = floating_;
    floating_ = nullptr;
    card->Destroy();
  }
  if (brush_) {
    ::DeleteObject(brush_);
  }
}

int PhiOmniboxSession::Scaled(int design_units) const {
  return shell_->OmniboxScaled(design_units);
}

// --- The address field ---------------------------------------------------

void PhiOmniboxSession::EnsureField() {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (field_ || !shell_hwnd) {
    return;
  }
  field_ = ::CreateWindowExW(
      0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL, 0, 0,
      10, 10, shell_hwnd, nullptr, ::GetModuleHandleW(nullptr), nullptr);
  if (!field_) {
    LOG(ERROR) << "[PhiClient] address field CreateWindowEx failed err="
               << ::GetLastError();
    return;
  }
  if (HFONT font = shell_->OmniboxTextFont()) {
    ::SendMessageW(field_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  }
  // The Mac's placeholder, shown by the EDIT itself while empty (and by the
  // capture path, which renders without children).
  ::SendMessageW(field_, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(
                     PhiStr("addressBar.configuration.defaultPlaceholder")));
  AttachField(field_);
  Position();
}

void PhiOmniboxSession::AttachField(HWND edit) {
  if (!edit || !::IsWindow(edit)) {
    return;
  }
  ::SetWindowLongPtrW(edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  WNDPROC previous = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
      edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&FieldProc)));
  if (!g_edit_base_proc) {
    g_edit_base_proc = previous;  // The EDIT class proc — one for all fields.
  }
}

HWND PhiOmniboxSession::FocusedField() const {
  const HWND focus = ::GetFocus();
  if (!focus) {
    return nullptr;
  }
  if (field_ && focus == field_) {
    return field_;
  }
  if (const HWND floating = FloatingField(); floating && focus == floating) {
    return floating;
  }
  const HWND native = shell_->OmniboxNativePageField();
  if (native && focus == native) {
    return native;
  }
  return nullptr;
}

bool PhiOmniboxSession::FieldHasFocus() const {
  return field_ && ::GetFocus() == field_;
}

void PhiOmniboxSession::SetFont(HFONT font) {
  if (field_ && font) {
    ::SendMessageW(field_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  }
}

void PhiOmniboxSession::Position() {
  if (!field_) {
    return;
  }
  // Sits INSIDE the painted field box, vertically centred.
  const RECT target = ToRect(PhiOmniboxTextRect(
      shell_->OmniboxCapsule(),
      /*text_height=*/Scaled(20 + text_size::RowGrowth() / 2),
      // SideAddressBar: text starts 12 in from the pill's leading edge, 8
      // clear before the in-field trailing stack (or the bare trailing edge
      // without one).
      /*leading_inset=*/Scaled(12), /*icon_gap=*/Scaled(8),
      /*trailing_gap=*/Scaled(8), KeywordLeadingAdvance(),
      KeywordTrailingAdvance()));
  // Idempotent, because the paint path calls this too: the in-field
  // accessory set changes with the page — the reader button comes and goes —
  // and with the pointer — the hover-only slots appear on hover — and the
  // EDIT is a real child window, so a stale width paints straight
  // over whatever just appeared beside it. Moving only on a real change
  // keeps that call from feeding itself more paints.
  RECT placed = target;
  const HWND parent = shell_->OmniboxShellWindow();
  RECT current = {};
  if (::GetWindowRect(field_, &current) &&
      ::MapWindowPoints(HWND_DESKTOP, parent,
                        reinterpret_cast<POINT*>(&current), 2) &&
      ::EqualRect(&current, &placed)) {
    return;
  }
  ::MoveWindow(field_, placed.left, placed.top, placed.right - placed.left,
               placed.bottom - placed.top, TRUE);
}

void PhiOmniboxSession::SetFieldVisible(bool visible) {
  if (field_) {
    ::ShowWindow(field_, visible ? SW_SHOW : SW_HIDE);
  }
}


void PhiOmniboxSession::Sync(bool force) {
  if (!field_) {
    return;
  }
  // Never overwrite a half-typed URL: nav state refreshes on every paint and
  // on every framework notification.
  const bool focused = ::GetFocus() == field_;
  UpdateFieldCue(focused);
  if (!force && focused) {
    return;
  }
  // Chromium's own pages read phi:// (the Mac's prefill goes through
  // phiBrandEnsuredUrlString); the fork navigates phi:// back. Only the
  // resting text is shortened: an edit starts from, and commits, the whole URL.
  field_at_rest_ = !focused;
  SetFieldText(focused ? PhiOmniboxBrandUrl(nav_url_)
                       : PhiOmniboxRestingUrl(nav_url_,
                                              shell_->OmniboxShowsUrlPath()));
}

void PhiOmniboxSession::SetFieldText(const std::wstring& text) {
  if (text == TextOf(field_)) {
    return;  // Unchanged; setting it again would fight the caret.
  }
  programmatic_ = true;  // Not the user typing — no autocomplete.
  ::SetWindowTextW(field_, text.c_str());
  programmatic_ = false;
}

void PhiOmniboxSession::OnFieldFocused() {
  UpdateFieldCue(true);
  if (field_at_rest_) {
    field_at_rest_ = false;
    if (!RestorePageDraft(field_)) {
      SetFieldText(PhiOmniboxBrandUrl(nav_url_));
    }
  }
  FocusLookChanged();
}

void PhiOmniboxSession::OnFieldBlurred() {
  // Text the user changed stays until the next Sync, as it always has: an
  // Alt+Tab away and back keeps it.
  if (TextOf(field_) == PhiOmniboxBrandUrl(nav_url_)) {
    Sync(/*force=*/false);
  }
  UpdateFieldCue(false);
  FocusLookChanged();
}

void PhiOmniboxSession::UpdateFieldCue(bool focused) {
  if (!field_ || keyword_field_ == field_ || composing_field_ == field_) {
    return;
  }
  const wchar_t* cue = nav_is_ntp_ && !focused
                           ? L""
                           : PhiStr("addressBar.configuration.defaultPlaceholder");
  ::SendMessageW(field_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
}

void PhiOmniboxSession::FocusLookChanged() {
  // The capsule's leading slot follows the focus: the shell's Not secure cue
  // leaves while the field is edited and returns with the resting text. The
  // EDIT takes or gives back that room, and the box repaints.
  Position();
  if (const HWND shell_hwnd = shell_->OmniboxShellWindow()) {
    RECT field = ToRect(shell_->OmniboxCapsule().field);
    ::InflateRect(&field, Scaled(2), Scaled(2));
    ::InvalidateRect(shell_hwnd, &field, FALSE);
  }
}

void PhiOmniboxSession::CommitField() {
  Commit(field_);
}

void PhiOmniboxSession::ShowFieldMenu(HWND edit, POINT screen) {
  DWORD sel_start = 0;
  DWORD sel_end = 0;
  ::SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_start),
                 reinterpret_cast<LPARAM>(&sel_end));
  const bool has_selection = sel_end > sel_start;
  const bool has_text = ::GetWindowTextLengthW(edit) > 0;
  const bool clipboard_text =
      ::IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE;
  const bool can_undo = ::SendMessageW(edit, EM_CANUNDO, 0, 0) != 0;
  PhiMenuSpec spec = PhiBuildOmniboxFieldMenu(has_selection, has_text,
                                              clipboard_text, can_undo);
  menu_palette_ = shell_->OmniboxPalette();
  PhiPopupMenuRequest request;
  request.owner = shell_->OmniboxShellWindow();
  request.x = screen.x;
  request.y = screen.y;
  request.align = TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON;
  request.palette = &menu_palette_;
  const PhiMenuAction action = PhiRunPopupMenu(spec, request);
  if (!::IsWindow(edit)) {
    return;
  }
  if (action.is("edit.undo")) {
    ::SendMessageW(edit, WM_UNDO, 0, 0);
  } else if (action.is("edit.cut")) {
    ::SendMessageW(edit, WM_CUT, 0, 0);
  } else if (action.is("edit.copy")) {
    ::SendMessageW(edit, WM_COPY, 0, 0);
  } else if (action.is("edit.paste")) {
    ::SendMessageW(edit, WM_PASTE, 0, 0);
  } else if (action.is("edit.delete")) {
    ::SendMessageW(edit, WM_CLEAR, 0, 0);
  } else if (action.is("edit.selectAll")) {
    ::SendMessageW(edit, EM_SETSEL, 0, -1);
  } else if (action.is("edit.pasteAndGo")) {
    // Chrome's and Edge's row: the clipboard replaces the field and goes,
    // without a round trip through the keyboard — sanitized as Chrome's
    // paste is (line breaks folded, javascript: schemes stripped).
    const std::wstring text =
        PhiOmniboxTrimTyped(PhiOmniboxSanitizePaste(ClipboardText(edit)));
    if (text.empty()) {
      return;
    }
    SetFieldText(edit, text, text.size(), text.size());
    ClosePopup(/*stop_query=*/false);
    if (keyword_mode() && edit == keyword_field_) {
      // The search engine chip is up: the clipboard is its query, searched
      // with the chip's engine as Enter would (PHI-2376).
      CommitKeyword(edit);
    } else {
      Commit(edit);
    }
  }
}

void PhiOmniboxSession::PasteInto(HWND edit) {
  // Every paste into the field (WM_PASTE, Ctrl+V, Shift+Insert, the menu)
  // lands sanitized: a pasted "javascript:..." never reaches Enter intact.
  const std::wstring text = PhiOmniboxSanitizePaste(ClipboardText(edit));
  if (!text.empty()) {
    base::AutoReset<bool> pasting(&pasting_, true);
    ::SendMessageW(edit, EM_REPLACESEL, TRUE,
                   reinterpret_cast<LPARAM>(text.c_str()));
  }
}

void PhiOmniboxSession::Commit(HWND edit) {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  if (!edit || !::IsWindow(edit) || !framework ||
      !SubmissionTargetIsCurrent()) {
    return;
  }
  const std::wstring typed = PhiOmniboxTrimTyped(TextOf(edit));
  if (typed.empty()) {
    return;
  }
  if (::GetKeyState(VK_CONTROL) < 0 && ::GetKeyState(VK_MENU) >= 0 &&
      OpensCtrlCommitInBackground() && OpenInBackgroundTab(typed)) {
    DiscardPageDraft(edit);
    new_tab_pending_ = false;
    FinishCommit();
    Sync(/*force=*/true);  // The current page stays: so does its URL.
    return;
  }
  shell_->OmniboxNativePageCommitting();
  // The framework resolves what was typed the way the omnibox would — a bare
  // host becomes a URL, free text becomes a search.
  const BrowserId window = shell_->OmniboxBrowser();
  if (!window.valid()) {
    return;  // No browser attached: nowhere for the text to go.
  }
  DiscardPageDraft(edit);
  BrowserId browser = window;
  if (new_tab_pending_ || shell_->OmniboxBrowserPlaceholding()) {
    // Omnibox new-tab mode — and a placeholder-mode browser, whose strip is
    // EMPTY (Navigate alone would no-op): the tab is born on commit, in the
    // WINDOW (never inside a peek). The fresh tab is active, so Navigate
    // applies the full typed-text resolution to it (NewTab itself loads
    // URLs literally).
    new_tab_pending_ = false;
    PlaceUserNewTab(framework, window, framework->NewTab(window.value, ""));
  } else {
    // The page the field describes: a presented Peek navigates in place and
    // stays up (PHI-1745); the opener behind the card is never the target.
    browser = shell_->OmniboxPageBrowser();
    if (!browser.valid()) {
      return;  // Aimed at a peek that closed meanwhile: dropped.
    }
  }
  if (browser == window) {
    // The typed URL replaces the ORIGIN tab's page, which the reader (or a
    // peek) is covering — leave it, or what arrives loads unseen behind it
    // (the Mac's closeReaderOverlayForAddressBarNavigation).
    shell_->OmniboxLeaveReader();
  }
  framework->Navigate(browser.value, base::WideToUTF8(typed).c_str());
  FinishCommit();  // Keys belong to the page again.
}

bool PhiOmniboxSession::FocusFieldIfVisible() {
  if (!field_ || !::IsWindowVisible(field_)) {
    return false;
  }
  ::SetFocus(field_);
  SelectWholeField(field_);
  return true;
}

void PhiOmniboxSession::StartNewTab() {
  // "New tab behavior = Omnibox": Ctrl+T / the New Tab rows open the
  // floating omnibox over the page instead of a page; the tab is born on
  // commit (the Mac's newBrowserTab → toggleOmniBox(fromAddressBar: false),
  // which closes it again when it is up). The page mode opens the NTP.
  if (shell_->OmniboxNewTabFocusesField()) {
    ShowFloating(/*toggle=*/true);
    return;
  }
  const BrowserId browser = shell_->OmniboxBrowser();
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  if (framework && browser.valid()) {
    PlaceUserNewTab(framework, browser, framework->NewTab(browser.value, ""));
  }
}

void PhiOmniboxSession::PlaceUserNewTab(phi_framework::PhiFramework* framework,
                                        BrowserId window,
                                        int index) {
  // The id first: "Open new tabs at top" moves the tab off `index`.
  TabId opened;
  if (const phi_framework::WindowSnapshotView* view =
          index >= 0 ? framework->Snapshot(window) : nullptr) {
    for (const phi_framework::TabSnapshot& tab :
         phi_framework::ToOwnedSnapshot(*view).tabs) {
      if (tab.index == index) {
        opened = tab.id;
      }
    }
  }
  shell_->OmniboxPlaceOrdinaryNewTab(window, index);
  shell_->OmniboxNoteUserOpenedTab(window, opened);  // An Open Tab step.
}

bool PhiOmniboxSession::StartSplitWithNewTab(TabId anchor) {
  if (!shell_->OmniboxNewTabFocusesField()) {
    return false;
  }
  HideFloating(/*focus_content=*/false);
  ShowFloating(/*toggle=*/false);
  split_anchor_ = floating_ ? anchor : TabId();
  return true;
}

HWND PhiOmniboxSession::FloatingField() const {
  return floating_ ? floating_->field() : nullptr;
}

bool PhiOmniboxSession::floating_visible() const {
  return floating_ && ::IsWindowVisible(floating_->hwnd());
}

void PhiOmniboxSession::ShowFloating(bool toggle, bool new_tab) {
  if (floating_visible()) {
    if (toggle) {
      HideFloating(/*focus_content=*/true);
    } else {
      ::SetFocus(floating_->field());
    }
    return;
  }
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  RECT content = {};
  if (!shell_hwnd || !shell_->OmniboxContentScreenRect(&content)) {
    return;
  }
  ClosePopup(/*stop_query=*/true);
  if (keyword_mode()) {
    ExitKeyword(std::wstring(), /*requery=*/false);
  }
  // The address field gives up its edit: it shows the page again (a
  // focused field skips the refresh that would have, e.g. when the last
  // tab closed under it).
  Sync(/*force=*/true);
  user_text_.clear();
  // A card for the current page grows out of the sidebar address bar when
  // one is on show (the Mac anchors to SideAddressBar); a new-tab card, and
  // a page card with no sidebar bar to anchor to, centres over the page.
  RECT anchor = {};
  RECT window = {};
  const bool anchored =
      !new_tab && shell_->OmniboxSidebarAnchor(&anchor, &window);
  floating_ = PhiFloatingOmnibox::Open(this, shell_hwnd, content,
                                       anchored ? &anchor : nullptr,
                                       anchored ? &window : nullptr);
  // Under the Omnibox behaviour the card IS the new tab: what it commits
  // opens in a fresh one (or births the empty window's first).
  new_tab_pending_ = new_tab && floating_ != nullptr;
  floating_for_page_ = false;
  if (floating_ && !new_tab) {
    FillFloatingWithPage();
  }
}

bool PhiOmniboxSession::OpenLocation(bool anchored_only) {
  if (anchored_only) {
    RECT anchor = {};
    RECT window = {};
    if (!shell_->OmniboxSidebarAnchor(&anchor, &window)) {
      return false;
    }
  }
  ShowFloating(/*toggle=*/false, /*new_tab=*/false);
  return floating_visible();
}

void PhiOmniboxSession::FillFloatingWithPage() {
  const HWND card_field = FloatingField();
  if (!card_field) {
    return;
  }
  floating_for_page_ = true;
  user_text_.clear();
  // The whole URL, as the address field shows it once focused (phi:// for
  // Chromium's own pages); programmatic, so EN_CHANGE starts no query.
  if (!RestorePageDraft(card_field)) {
    SetFieldText(card_field, PhiOmniboxBrandUrl(nav_url_), 0, 0);
  }
  // Typing replaces it; the caret at the start keeps the host in view.
  SelectWholeField(card_field);
  floating_->Relayout();
}

void PhiOmniboxSession::OnOpenLocationInFloating() {
  if (!floating_) {
    return;
  }
  if (floating_for_page_) {
    // Ctrl+L again: the card goes, as a second ⌘L closes the Mac's.
    HideFloating(/*focus_content=*/true);
    return;
  }
  // A new-tab card turns into one for the current page (the Mac's
  // "address-bar-refill"): the new-tab gesture ends, the chip comes down.
  ClosePopup(/*stop_query=*/true);
  if (keyword_mode()) {
    ExitKeyword(std::wstring(), /*requery=*/false);
  }
  new_tab_pending_ = false;
  split_anchor_ = TabId();
  FillFloatingWithPage();
}

void PhiOmniboxSession::OpenFloatingSoon() {
  // Placeholder entry arrives inside Chromium's strip mutation; the card
  // opens a turn later (the Mac's openOmniBoxForEmptyWindowIfConfigured),
  // through the shell's timer space.
  if (const HWND shell_hwnd = shell_->OmniboxShellWindow()) {
    ::SetTimer(shell_hwnd, kFloatingOpenTimer, 0, nullptr);
  }
}

void PhiOmniboxSession::OnFloatingOpenTimer() {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (!shell_hwnd) {
    return;
  }
  ::KillTimer(shell_hwnd, kFloatingOpenTimer);
  // Only for a window the user is looking at, still empty: a window spawned
  // behind another must not pull the focus, and keeps the field as its way
  // in (FocusFieldIfVisible).
  const HWND foreground = ::GetForegroundWindow();
  const bool in_front =
      foreground == shell_hwnd ||
      (foreground && ::GetWindow(foreground, GW_OWNER) == shell_hwnd);
  if (!shell_->OmniboxBrowserPlaceholding() || !::IsWindowVisible(shell_hwnd) ||
      ::IsIconic(shell_hwnd) || !in_front) {
    FocusFieldIfVisible();
    return;
  }
  ShowFloating(/*toggle=*/false);
}

void PhiOmniboxSession::HideFloating(bool focus_content) {
  if (!floating_) {
    return;
  }
  PhiFloatingOmnibox* card = floating_;
  floating_ = nullptr;
  floating_for_page_ = false;
  if (keyword_field_ && keyword_field_ == card->field()) {
    ExitKeyword(std::wstring(), /*requery=*/false);
  }
  ClosePopup(/*stop_query=*/true);
  card->Close();
  if (focus_content) {
    shell_->OmniboxFocusContent();
  }
}

void PhiOmniboxSession::OnFloatingDismissed() {
  // A click outside or another app took the activation: the card is going
  // (PhiPopover dismisses it) and the gesture with it.
  if (floating_) {
    HideFloating(/*focus_content=*/false);
  }
}

void PhiOmniboxSession::OnFloatingDestroyed(PhiFloatingOmnibox* card) {
  if (floating_ == card) {
    floating_ = nullptr;
    floating_for_page_ = false;
    ClosePopup(/*stop_query=*/true);
  }
  if (keyword_field_ && card && keyword_field_ == card->field()) {
    keyword_field_ = nullptr;
    keyword_keyword_.clear();
    keyword_engine_.clear();
    chip_width_px_ = 0;
  }
  if (hint_field_ && card && hint_field_ == card->field()) {
    hint_field_ = nullptr;
    hint_text_.clear();
    hint_width_px_ = 0;
  }
}

PhiPalette PhiOmniboxSession::CardPalette() const {
  PhiPalette palette = PhiFlyoutPalette(shell_->OmniboxPalette());
  palette.card = palette.flyout;
  return palette;
}

void PhiOmniboxSession::FinishCommit() {
  const TabId split_anchor = split_anchor_;
  split_anchor_ = TabId();
  // The floating card goes with the commit (inside its opening grace the
  // focus change alone would not dismiss it), then keys belong to the page.
  HideFloating(/*focus_content=*/false);
  shell_->OmniboxPairSplit(split_anchor);
  shell_->OmniboxFocusContent();
}

bool PhiOmniboxSession::OpensCtrlCommitInBackground() const {
  const HWND native = shell_->OmniboxNativePageField();
  return !shell_->OmniboxBrowserPlaceholding() && !split_anchor_.valid() &&
         !(native && FocusedField() == native);
}

bool PhiOmniboxSession::OpenInBackgroundTab(const std::wstring& text) {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId window = shell_->OmniboxBrowser();
  if (!framework || !window.valid() || text.empty()) {
    return false;
  }
  TabId current;
  if (const phi_framework::WindowSnapshotView* view =
          framework->Snapshot(window)) {
    for (const phi_framework::TabSnapshot& tab :
         phi_framework::ToOwnedSnapshot(*view).tabs) {
      if (tab.active) {
        current = tab.id;
      }
    }
  }
  if (!current.valid()) {
    return false;
  }
  // Born blank and active, so Navigate gives the text the full omnibox
  // resolution (OpenTab loads a URL literally); then the focus goes back.
  const TabId opened = framework->OpenTab(window, "");
  if (!opened.valid()) {
    return false;
  }
  framework->Navigate(window.value, base::WideToUTF8(text).c_str());
  framework->ActivateTabById(window.value, current.value);
  int index = -1;
  if (const phi_framework::WindowSnapshotView* view =
          framework->Snapshot(window)) {
    for (const phi_framework::TabSnapshot& tab :
         phi_framework::ToOwnedSnapshot(*view).tabs) {
      if (tab.id == opened) {
        index = tab.index;
      }
    }
  }
  // An ordinary new tab, placed by "Open new tabs at top" (PHI-2332).
  shell_->OmniboxPlaceOrdinaryNewTab(window, index);
  shell_->OmniboxNoteUserOpenedTab(window, opened);  // An Open Tab step.
  return true;
}

void PhiOmniboxSession::Repaint() {
  if (field_ && ::IsWindow(field_)) {
    // Erase so WM_CTLCOLOREDIT hands the EDIT the current palette's brush.
    ::InvalidateRect(field_, nullptr, TRUE);
  }
}

HBRUSH PhiOmniboxSession::OnCtlColorEdit(HDC edit_dc, HWND edit) {
  if (!field_ || edit != field_) {
    return nullptr;
  }
  // The shell's CurrentPalette, not the host's: incognito overrides to
  // fixed-dark.
  const PhiPalette palette = shell_->OmniboxFieldPalette();
  // In the sidebar the field rests on the 4% wash (8% while hovered,
  // tracking the capsule's brighten); in a top bar it sits bare on the
  // bar's own ground, washing only under the cursor.
  // Comfortable's omnibox is a filled pill like the sidebar's, not a
  // bare top-bar field: without this the EDIT paints the toolbar's
  // white straight over the pill and leaves only its rim showing.
  // Balanced and comfortable wash over the bar's own windowBackground,
  // so the EDIT carries no Space tint there; only performance's
  // sidebar pill blends over the tinted ground (see kFieldBg).
  // The EDIT paints on the field's own fill (windows-native-ui.md §4, the
  // shell's PaintChrome): the control fill at rest, a step darker under
  // the pointer, the card body while focused — in every layout.
  const bool focused = ::GetFocus() == field_;
  const COLORREF bg = focused        ? palette.card
                      : field_hover_ ? PhiBlend(palette.ink, palette.card, 18)
                                     : palette.control_fill;
  ::SetTextColor(edit_dc, palette.label);
  ::SetBkColor(edit_dc, bg);
  if (!brush_ || brush_color_ != bg) {
    if (brush_) {
      ::DeleteObject(brush_);
    }
    brush_ = ::CreateSolidBrush(bg);
    brush_color_ = bg;
  }
  return brush_;
}

bool PhiOmniboxSession::OnShellCommand(WPARAM wparam, LPARAM lparam) {
  if (!field_ || lparam != reinterpret_cast<LPARAM>(field_) ||
      HIWORD(wparam) != EN_CHANGE) {
    return false;
  }
  OnFieldChanged(field_);  // The user typed: autocomplete runs.
  return true;
}

void PhiOmniboxSession::OnFieldChanged(HWND edit) {
  // EN_CHANGE while the user types: run/refresh the autocomplete query.
  // Programmatic sets (Sync, arrowing onto a row) are suppressed.
  // The EDIT has just drawn the change straight to the window, with no
  // alpha (PaintField). Put the opaque pixels back now: the query below can
  // take several frames, and the text would show washed out until it ends.
  RepaintFieldNow(edit);
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  if (programmatic_ || !edit || !framework || ::GetFocus() != edit) {
    return;
  }
  const std::wstring typed = TextOf(edit);
  const BrowserId browser = shell_->OmniboxBrowser();
  // The user's own text now (an inline completion typed over or deleted
  // is gone with it), and the arrows' pick no longer answers it: Enter
  // waits for the rows this text brings, or commits the text.
  user_text_ = typed;
  inline_shown_.clear();
  arrowed_ = false;
  // A pasted complete URL is ready to navigate. Suggestions can still
  // be selected explicitly, but should not replace that destination.
  exact_url_paste_ = pasting_ && IsCompleteWebUrl(typed);
  SavePageDraft(edit, typed);
  const bool prevent_inline = last_edit_deleted_ || exact_url_paste_;
  last_edit_deleted_ = false;
  if (keyword_mode() && edit == keyword_field_) {
    // Behind the chip the text is the engine's query: no suggestions for it
    // (the Mac's handleInputChanged clears them) — and the new-tab gesture
    // stays armed for the commit, so this is not ClosePopup(true).
    HidePopup();
    if (browser.valid()) {
      framework->StopOmniboxQuery(browser.value);
    }
    return;
  }
  if (typed.empty()) {
    ClosePopup(/*stop_query=*/true);
    return;
  }
  if (!browser.valid()) {
    return;
  }
  framework->StartOmniboxQuery(browser.value, base::WideToUTF8(typed).c_str(),
                               prevent_inline);
  // A hint that no longer prefixes what is typed goes now, not when the
  // next row set lands.
  UpdateKeywordHint();
}

// --- Navigation state ----------------------------------------------------

void PhiOmniboxSession::RebuildNavState(
    const phi_framework::NavState* nav,
    BrowserId page_browser,
    const std::vector<phi_framework::TabSnapshot>& tabs) {
  const BrowserId window = shell_->OmniboxBrowser();
  std::vector<std::pair<int, std::string>> current_tabs;
  for (const auto& candidate : tabs) {
    current_tabs.emplace_back(candidate.id.value, candidate.url);
  }
  const bool tabs_changed = current_tabs != live_tabs_;
  live_tabs_ = std::move(current_tabs);
  if (tabs_changed && !rows_.empty()) {
    RefreshLiveTabMatches();
    if (FocusedField() && !user_text_.empty() && !keyword_mode()) {
      if (auto* framework = shell_->OmniboxFramework();
          framework && window.valid()) {
        framework->StartOmniboxQuery(window.value,
                                     base::WideToUTF8(user_text_).c_str(), true);
      }
    }
  }
  const bool peek = page_browser.valid() && page_browser != window;
  TabId tab;
  if (nav) {
    for (const auto& candidate : tabs) {
      if (candidate.active) {
        tab = candidate.id;
        break;
      }
    }
    std::erase_if(page_drafts_, [&](const auto& entry) {
      return entry.first.first == page_browser &&
             std::none_of(tabs.begin(), tabs.end(), [&](const auto& live) {
               return live.id == entry.first.second;
             });
    });
  }
  const bool retargeted = nav_browser_.valid() &&
                         (page_browser != nav_browser_ || tab != nav_tab_);
  const bool peek_transition = peek || nav_peek_;
  if (retargeted) {
    if (window != nav_window_) {
      if (auto* framework = shell_->OmniboxFramework();
          framework && nav_window_.valid()) {
        framework->StopOmniboxQuery(nav_window_.value);
      }
    }
    if (floating_for_page_ || window != nav_window_) {
      HideFloating(/*focus_content=*/false);
    }
    ClosePopup(/*stop_query=*/true);
    if (!floating_) {
      ExitKeyword(std::wstring(), /*requery=*/false);
      user_text_.clear();
    }
  }
  nav_window_ = window;
  nav_browser_ = page_browser;
  nav_tab_ = tab;
  nav_peek_ = peek;
  nav_url_.clear();
  nav_is_ntp_ = nav && PhiOmniboxHidesUrl(nav->url);
  can_go_back_ = can_go_forward_ = nav_loading_ = false;
  if (nav) {
    // The NTP shows the PLACEHOLDER, not its chrome:// url (the Mac's
    // updateDisplayedURL isNTP blank).
    if (!PhiOmniboxHidesUrl(nav->url)) {
      nav_url_ = base::UTF8ToWide(nav->url);
    }
    can_go_back_ = nav->can_go_back;
    can_go_forward_ = nav->can_go_forward;
    nav_loading_ = nav->loading;
  }
  if (favicon_missing_ && popup_ && ::IsWindowVisible(popup_)) {
    // A history row painted its glyph while the favicon was being fetched;
    // the fetch reports as a window change, which lands here.
    ::InvalidateRect(popup_, nullptr, FALSE);
  }
  if (retargeted && field_ && ::GetFocus() == field_) {
    Sync(/*force=*/true);
    if (peek_transition || nav_url_.empty()) {
      shell_->OmniboxFocusContent();
    } else if (!RestorePageDraft(field_)) {
      SelectWholeField(field_);
    }
    return;
  }
  Sync(/*force=*/false);
}

bool PhiOmniboxSession::SubmissionTargetIsCurrent() {
  const BrowserId page = shell_->OmniboxPageBrowser();
  if (page.valid() && page == nav_browser_) {
    if (auto* framework = shell_->OmniboxFramework()) {
      if (const auto* view = framework->Snapshot(page)) {
        TabId active;
        for (const auto& tab : phi_framework::ToOwnedSnapshot(*view).tabs) {
          if (tab.active) {
            active = tab.id;
            break;
          }
        }
        if (active == nav_tab_) {
          return true;
        }
      }
    }
  }
  ClosePopup(/*stop_query=*/true);
  return false;
}

void PhiOmniboxSession::ForgetBrowser(BrowserId browser) {
  std::erase_if(page_drafts_, [&](const auto& entry) {
    return entry.first.first == browser;
  });
}

void PhiOmniboxSession::SavePageDraft(HWND edit, const std::wstring& text) {
  if (!nav_tab_.valid() ||
      (edit != field_ && edit != shell_->OmniboxNativePageField() &&
       !(floating_for_page_ && edit == FloatingField()))) {
    return;
  }
  const bool keyword = keyword_mode() && edit == keyword_field_;
  if (!keyword && text == PhiOmniboxBrandUrl(nav_url_)) {
    DiscardPageDraft(edit);
    return;
  }
  page_drafts_[{nav_browser_, nav_tab_}] =
      {text, exact_url_paste_, keyword ? keyword_keyword_ : std::wstring(),
       keyword ? keyword_engine_ : std::wstring()};
}

void PhiOmniboxSession::RestoreNativeDraft(HWND edit, TabId tab) {
  if (!edit) return;
  const auto found = page_drafts_.find({nav_browser_, tab});
  if (tab == nav_tab_ && found != page_drafts_.end()) {
    RestorePageDraft(edit);
  } else {
    const std::wstring text = found == page_drafts_.end()
                                  ? std::wstring()
                                  : found->second.text;
    SetFieldText(edit, text, text.size(), text.size());
    if (tab == nav_tab_) {
      user_text_ = text;
      exact_url_paste_ = false;
    }
  }
}

bool PhiOmniboxSession::RestorePageDraft(HWND edit) {
  const auto found = page_drafts_.find({nav_browser_, nav_tab_});
  if (found == page_drafts_.end()) {
    return false;
  }
  const PageDraft& draft = found->second;
  user_text_ = draft.text;
  exact_url_paste_ = draft.exact_url_paste;
  if (draft.keyword.empty()) {
    SetFieldText(edit, draft.text, draft.text.size(), draft.text.size());
  } else {
    EnterKeyword(edit, draft.keyword, draft.engine, draft.text);
  }
  return true;
}

void PhiOmniboxSession::DiscardPageDraft(HWND edit) {
  if (edit &&
      (edit == field_ || edit == shell_->OmniboxNativePageField() ||
       (floating_for_page_ && edit == FloatingField()))) {
    page_drafts_.erase({nav_browser_, nav_tab_});
  }
}

std::wstring PhiOmniboxSession::DisplayedUrl() const {
  // What the user actually sees, mid-edit.
  return field_ ? TextOf(field_)
                : PhiOmniboxRestingUrl(nav_url_, shell_->OmniboxShowsUrlPath());
}

void PhiOmniboxSession::SetFieldHover(bool hovered) {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (!hovered) {
    // A leave from one side (EDIT vs shell rim) can land after the enter on
    // the other; trust the cursor, not the message order.
    POINT pt = {};
    if (::GetCursorPos(&pt) && shell_hwnd &&
        ::ScreenToClient(shell_hwnd, &pt)) {
      const RECT field = ToRect(shell_->OmniboxCapsule().field);
      hovered = ::PtInRect(&field, pt) != FALSE;
    }
  }
  if (field_hover_ == hovered) {
    return;
  }
  field_hover_ = hovered;
  if (shell_hwnd) {
    // The capsule's rim: the field plus the wash's antialiased edge.
    RECT field = ToRect(shell_->OmniboxCapsule().field);
    ::InflateRect(&field, Scaled(2), Scaled(2));
    ::InvalidateRect(shell_hwnd, &field, FALSE);
  }
  if (field_) {
    // The EDIT repaints through WM_CTLCOLOREDIT to pick up the new wash.
    ::InvalidateRect(field_, nullptr, TRUE);
  }
}

void PhiOmniboxSession::CopyLinkToClipboard() {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (nav_url_.empty() || !shell_hwnd || !::OpenClipboard(shell_hwnd)) {
    LOG(WARNING) << "copy link: nothing copied (url empty " << nav_url_.empty()
                 << ", clipboard error " << ::GetLastError() << ")";
    return;
  }
  // The Mac's phiBrandEnsuredUrlString: Chromium's own pages travel as
  // phi:// links.
  const std::wstring url = PhiOmniboxBrandUrl(nav_url_);
  ::EmptyClipboard();
  const size_t bytes = (url.size() + 1) * sizeof(wchar_t);
  if (HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes)) {
    if (wchar_t* dest = static_cast<wchar_t*>(::GlobalLock(mem))) {
      std::copy_n(url.c_str(), url.size() + 1, dest);
      ::GlobalUnlock(mem);
      if (!::SetClipboardData(CF_UNICODETEXT, mem)) {
        ::GlobalFree(mem);
      }
    } else {
      ::GlobalFree(mem);
    }
  }
  ::CloseClipboard();
  copy_link_flash_ = true;
  ::SetTimer(shell_hwnd, kCopyLinkTimer, 1000, nullptr);
  ::InvalidateRect(shell_hwnd, nullptr, FALSE);
}

void PhiOmniboxSession::RevertCopyLinkFlash() {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (shell_hwnd) {
    ::KillTimer(shell_hwnd, kCopyLinkTimer);
  }
  copy_link_flash_ = false;
  if (shell_hwnd) {
    ::InvalidateRect(shell_hwnd, nullptr, FALSE);
  }
}

// --- Suggestion dropdown -------------------------------------------------

void PhiOmniboxSession::OnResults(BrowserId browser_id,
                                  const std::string& json) {
  if (browser_id != shell_->OmniboxBrowser() || !FocusedField() ||
      keyword_mode()) {
    // A stale query, the user is no longer typing — or the chip went up
    // while the query's last update was still on its way.
    return;
  }
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  std::wstring input;
  if (root) {
    if (const std::string* text = root->FindString("input")) {
      input = base::UTF8ToWide(*text);
    }
  }
  if (PhiOmniboxTrimTyped(input) != PhiOmniboxTrimTyped(user_text_)) {
    // The last update of a query the user has typed past (the Mac's
    // shouldAcceptResponse): its rows would arm a stale default.
    return;
  }
  // The arrows' pick survives this query's streamed updates
  // (PhiOmniboxArmedRow), by its engine when it named one.
  const int previous = selected_;
  const std::wstring previous_keyword =
      previous >= 0 && previous < static_cast<int>(rows_.size())
          ? rows_[static_cast<size_t>(previous)].keyword
          : std::wstring();
  rows_.clear();
  results_input_ = input;
  hovered_ = -1;
  hovered_delete_ = false;
  if (root) {
    if (const base::ListValue* matches = root->FindList("matches")) {
      for (const base::Value& v : *matches) {
        const base::DictValue* m = v.GetIfDict();
        if (!m || rows_.size() >= static_cast<size_t>(kMaxRows)) {
          continue;
        }
        Row row;
        row.line = m->FindInt("line").value_or(static_cast<int>(rows_.size()));
        if (const std::string* s = m->FindString("type")) {
          row.type = *s;
        }
        if (const std::string* s = m->FindString("contents")) {
          row.contents = PhiOmniboxBrandUrl(base::UTF8ToWide(*s));
        }
        if (const std::string* s = m->FindString("description")) {
          row.description = base::UTF8ToWide(*s);
        }
        if (const std::string* s = m->FindString("fillIntoEdit")) {
          row.fill = PhiOmniboxBrandUrl(base::UTF8ToWide(*s));
        }
        if (const std::string* s = m->FindString("url")) {
          row.url = base::UTF8ToWide(*s);
        }
        if (const std::string* s = m->FindString("keyword")) {
          row.keyword = base::UTF8ToWide(*s);
        }
        if (const std::string* s = m->FindString("engine")) {
          row.engine = base::UTF8ToWide(*s);
        }
        if (const std::string* s = m->FindString("inline")) {
          row.inline_completion = base::UTF8ToWide(*s);
        }
        row.has_tab_match = m->FindBool("hasTabMatch").value_or(false);
        row.is_default = m->FindBool("isDefault").value_or(false);
        row.deletable = m->FindBool("deletable").value_or(false);
        row.swap = m->FindBool("swap").value_or(false);
        if (!row.engine.empty() && row.url.empty()) {
          // The engine-selection hint reads "Search Microsoft Bing —
          // bing.com" (the Mac's suggestionTitle row), not the bare
          // keyword the provider fills in. It is never the default and
          // never forgotten (the Mac's selectionEngine rules).
          row.contents = PhiStrF("addressBar.keywordSearch.suggestionTitle",
                                 {row.engine});
          row.description = row.keyword;
          row.is_default = false;
          row.deletable = false;
          row.swap = false;
        }
        if (PhiOmniboxKeepsRow(row)) {
          rows_.push_back(std::move(row));
        }
      }
    }
  }
  // Chromium may rank a search above the exact navigation for an explicit
  // web address (for example, an .invalid test host). Keep both choices but
  // make the matching navigation the default, without changing its backend
  // line number. Keep the order stable across streamed updates so an
  // arrowed choice remains on the same row.
  if (!exact_url_paste_ && IsCompleteWebUrl(user_text_)) {
    const std::wstring typed = PhiOmniboxTrimTyped(user_text_);
    std::wstring canonical = typed;
    const size_t authority = canonical.find(L"://") + 3;
    const size_t suffix = canonical.find_first_of(L"/?#", authority);
    if (suffix == std::wstring::npos) {
      canonical += L'/';
    } else if (canonical[suffix] != L'/') {
      canonical.insert(suffix, 1, L'/');
    }
    const auto exact = std::find_if(rows_.begin(), rows_.end(),
                                    [&typed, &canonical](const Row& row) {
                                      return row.url == typed || row.url == canonical;
                                    });
    if (exact != rows_.end()) {
      std::rotate(rows_.begin(), exact, std::next(exact));
      for (auto& row : rows_) {
        row.is_default = false;
      }
      rows_.front().is_default = true;
      rows_.front().inline_completion.clear();
    }
  }
  RefreshLiveTabMatches();
  selected_ = exact_url_paste_ && !arrowed_
                  ? -1
                  : PhiOmniboxArmedRow(rows_, previous, previous_keyword,
                                       arrowed_);
  arrowed_ = arrowed_ && selected_ >= 0;
  if (rows_.empty()) {
    ClosePopup(/*stop_query=*/false);
  } else {
    ShowPopup();
    ApplyInline(FocusedField());
  }
  UpdateKeywordHint();
}

void PhiOmniboxSession::RefreshLiveTabMatches() {
  if (std::none_of(rows_.begin(), rows_.end(),
                   [](const Row& row) { return row.has_tab_match; })) {
    return;
  }
  auto* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  std::vector<std::string> urls;
  if (framework && browser.valid()) {
    const char* json = framework->SearchTabsDataJson(browser.value);
    if (json) {
      auto data = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
      if (data) {
        if (const auto* tabs = data->FindList("openTabs")) {
          for (const auto& value : *tabs) {
            const auto* tab = value.GetIfDict();
            const auto* url = tab ? tab->FindString("url") : nullptr;
            if (url) {
              urls.push_back(*url);
            }
          }
        }
      }
    }
  }
  bool changed = false;
  for (auto& row : rows_) {
    if (row.has_tab_match &&
        std::find(urls.begin(), urls.end(), base::WideToUTF8(row.url)) ==
            urls.end()) {
      row.has_tab_match = false;
      changed = true;
    }
  }
  if (changed && popup_) {
    ::InvalidateRect(popup_, nullptr, TRUE);
  }
}

void PhiOmniboxSession::SetFieldText(HWND edit,
                                     const std::wstring& text,
                                     size_t start,
                                     size_t end) {
  programmatic_ = true;  // Not the user typing — no new query.
  ::SetWindowTextW(edit, text.c_str());
  ::SendMessageW(edit, EM_SETSEL, start, end);
  ::SendMessageW(edit, EM_SCROLLCARET, 0, 0);
  programmatic_ = false;
}

void PhiOmniboxSession::ApplyInline(HWND edit) {
  if (!edit || !::IsWindow(edit) || arrowed_ || exact_url_paste_ ||
      (keyword_mode() && edit == keyword_field_)) {
    return;  // An arrowed row's fill or the chip's query is showing.
  }
  if (HIMC imc = ::ImmGetContext(edit)) {
    // Mid-composition the IME owns the text (the Mac skips marked text).
    const LONG composing =
        ::ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
    ::ImmReleaseContext(edit, imc);
    if (composing > 0) {
      return;
    }
  }
  const std::wstring text = TextOf(edit);
  DWORD sel_start = 0;
  DWORD sel_end = 0;
  ::SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_start),
                 reinterpret_cast<LPARAM>(&sel_end));
  if (!PhiOmniboxCanInline(text, sel_start, sel_end, user_text_,
                           inline_shown_)) {
    return;  // The user took the text over (caret moved, selection).
  }
  const std::wstring completion = PhiOmniboxInlineFor(rows_, user_text_);
  const std::wstring target = user_text_ + completion;
  inline_shown_ = completion;
  if (target != text) {
    // The completion selected, so the next keystroke replaces it; a set
    // without one puts the typed text back.
    SetFieldText(edit, target, user_text_.size(), target.size());
  }
}

void PhiOmniboxSession::RestoreUserText(HWND edit) {
  inline_shown_.clear();
  if (edit && ::IsWindow(edit) && TextOf(edit) != user_text_) {
    SetFieldText(edit, user_text_, user_text_.size(), user_text_.size());
  }
}

void PhiOmniboxSession::ShowPopup() {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  const HWND focused = FocusedField();
  if (!shell_hwnd || !focused) {
    return;
  }
  EnsurePopupClass();
  if (!popup_) {
    popup_ = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                               L"PhiOmniboxPopup", L"", WS_POPUP, 0, 0, 0, 0,
                               shell_hwnd, nullptr,
                               ::GetModuleHandleW(nullptr), this);
    if (popup_) {
      // The flyout look PhiPopover gives its windows: DWM rounds the corners
      // and casts the shadow, so nothing here draws a curve or a square
      // rim inside the rounding.
      const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
      ::DwmSetWindowAttribute(popup_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner,
                              sizeof(corner));
    }
  }
  if (!popup_) {
    return;
  }
  // DWM's hairline follows the palette (a Space or theme switch moves it).
  const COLORREF border = CardPalette().border;
  ::DwmSetWindowAttribute(popup_, DWMWA_BORDER_COLOR, &border, sizeof(border));
  const int height = PhiOmniboxPopupHeight(static_cast<int>(rows_.size()),
                                           Scaled(kRowHeight),
                                           Scaled(kPopupPad));
  RECT anchor = {};
  int left = 0;
  int width = 0;
  int gap = Scaled(6);
  if (floating_ && focused == floating_->field()) {
    // Flush under the floating card and exactly as wide.
    ::GetWindowRect(floating_->hwnd(), &anchor);
    left = anchor.left;
    width = anchor.right - anchor.left;
    gap = 0;
  } else if (focused != field_ && shell_->OmniboxNativePageBox(&anchor)) {
    // Flush under the new-tab page's box and exactly as wide — the Mac's
    // suggestion list grows out of the box itself.
    left = anchor.left;
    width = anchor.right - anchor.left;
  } else if (focused == field_) {
    // Align to the painted capsule, not the inset native EDIT inside it.
    anchor = ToRect(shell_->OmniboxCapsule().field);
    ::MapWindowPoints(shell_->OmniboxShellWindow(), nullptr,
                      reinterpret_cast<POINT*>(&anchor), 2);
    left = anchor.left;
    width = anchor.right - anchor.left;
    gap = Scaled(4);
  } else {
    ::GetWindowRect(focused, &anchor);
    left = anchor.left - Scaled(8);
    width = std::max<int>(anchor.right - anchor.left + Scaled(16), Scaled(320));
  }
  ::SetWindowPos(popup_, HWND_TOP, left, anchor.bottom + gap, width,
                 height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  ::InvalidateRect(popup_, nullptr, TRUE);
}

void PhiOmniboxSession::HidePopup() {
  rows_.clear();
  results_input_.clear();
  selected_ = -1;
  hovered_ = -1;
  hovered_delete_ = false;
  arrowed_ = false;
  inline_shown_.clear();
  if (popup_ && ::IsWindow(popup_)) {
    ::ShowWindow(popup_, SW_HIDE);
  }
  UpdateKeywordHint();  // No rows, no hint.
}

void PhiOmniboxSession::ClosePopup(bool stop_query) {
  HidePopup();
  if (stop_query) {
    exact_url_paste_ = false;
  }
  if (stop_query && !floating_) {
    // The gesture was abandoned. Not while the floating card is up: the
    // card IS the gesture, and it ends only when the card goes (HideFloating
    // and OnFloatingDestroyed clear floating_ before they get here). Emptying
    // the card's text or a focus blip inside its opening grace closes the
    // list too, and must not turn a new-tab card into one that navigates
    // the current tab — the Mac fixes the target when the omnibox opens
    // (OmniBoxViewModel.opennedFromCurrentTab) and keeps it until a reset.
    new_tab_pending_ = false;
    split_anchor_ = TabId();
  }
  const BrowserId browser = shell_->OmniboxBrowser();
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  if (stop_query && framework && browser.valid()) {
    framework->StopOmniboxQuery(browser.value);
  }
}

void PhiOmniboxSession::MoveSelection(int delta) {
  if (rows_.empty()) {
    return;
  }
  selected_ =
      PhiOmniboxNextSelection(selected_, delta, static_cast<int>(rows_.size()));
  arrowed_ = selected_ >= 0;
  const HWND focused = FocusedField();
  if (selected_ >= 0 && focused) {
    const Row& row = rows_[static_cast<size_t>(selected_)];
    if (!row.fill.empty()) {
      // The row's fillIntoEdit lands in the field, caret at the end — the
      // omnibox arrow behavior (the Mac's temporary text).
      inline_shown_.clear();
      SetFieldText(focused, row.fill, row.fill.size(), row.fill.size());
    }
  } else if (focused) {
    // Back up to the field: what the user typed, without a completion.
    RestoreUserText(focused);
  }
  if (popup_) {
    ::InvalidateRect(popup_, nullptr, TRUE);
  }
  UpdateKeywordHint();
}

void PhiOmniboxSession::CommitSelection() {
  CommitRow(selected_, ::GetKeyState(VK_CONTROL) < 0);
}

void PhiOmniboxSession::CommitRow(int index, bool ctrl) {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  if (index < 0 || index >= static_cast<int>(rows_.size()) || !framework ||
      !SubmissionTargetIsCurrent()) {
    return;
  }
  const Row& row = rows_[static_cast<size_t>(index)];
  if (!row.engine.empty() && row.url.empty()) {
    // The "Search X" row has nowhere to go: Enter and a click open the
    // engine's site (the Mac's b0a536db); Tab alone raises the chip.
    OpenEngineSite(row);
    return;
  }
  if (ctrl && !row.has_tab_match && OpensCtrlCommitInBackground()) {
    const std::wstring& url = row.url.empty() ? row.fill : row.url;
    if (!url.empty() && OpenInBackgroundTab(url)) {
      DiscardPageDraft(FocusedField());
      new_tab_pending_ = false;
      ClosePopup(/*stop_query=*/true);
      FinishCommit();
      Sync(/*force=*/true);  // The current page stays: so does its URL.
      return;
    }
  }
  const int line = row.line;
  // The framework opens it with Chromium's own semantics (fixup, shortcuts
  // learning) in the tab PhiOmniboxOpenFor names: the row's open tab only
  // while Ctrl is held (the Mac's Hold-to-switch), a FRESH tab in omnibox
  // new-tab mode and in a placeholder browser (its strip is empty), else
  // the current tab.
  const bool new_tab =
      new_tab_pending_ || shell_->OmniboxBrowserPlaceholding();
  new_tab_pending_ = false;
  const PhiOmniboxOpen open = PhiOmniboxOpenFor(row, ctrl, new_tab);
  const BrowserId browser = shell_->OmniboxBrowser();
  if (!browser.valid()) {
    return;
  }
  DiscardPageDraft(FocusedField());
  if (open == PhiOmniboxOpen::kCurrentTab) {
    const BrowserId page = shell_->OmniboxPageBrowser();
    if (!page.valid()) {
      ClosePopup(/*stop_query=*/true);
      return;  // Aimed at a peek that closed meanwhile: dropped.
    }
    if (page != browser) {
      // Chromium opens a CURRENT_TAB match in the browser the query ran in
      // — the opener behind the card. The presented peek's page takes the
      // row's destination directly instead (the Mac's rule); as any native
      // navigation, the match skips Chromium's shortcut learning.
      const std::wstring& url = row.url.empty() ? row.fill : row.url;
      framework->Navigate(page.value, base::WideToUTF8(url).c_str());
      ClosePopup(/*stop_query=*/true);
      FinishCommit();
      return;
    }
    // The match replaces the page the reader covers (as Commit).
    shell_->OmniboxLeaveReader();
  }
  using Disposition = phi_framework::PhiFramework::OmniboxDisposition;
  const bool opened = framework->OpenOmniboxMatch(
      browser.value, line,
      open == PhiOmniboxOpen::kSwitchToTab ? Disposition::kSwitchToTab
      : open == PhiOmniboxOpen::kNewTab    ? Disposition::kNewForegroundTab
                                           : Disposition::kCurrentTab);
  if (opened && open == PhiOmniboxOpen::kNewTab) {
    // As Commit: a tab born on commit is an ordinary new tab, placed by
    // "Open new tabs at top" (PHI-2332). Chromium opened it in the
    // foreground, so it is the window's active tab.
    int index = -1;
    TabId opened_tab;
    if (const phi_framework::WindowSnapshotView* view =
            framework->Snapshot(browser)) {
      for (const phi_framework::TabSnapshot& tab :
           phi_framework::ToOwnedSnapshot(*view).tabs) {
        if (tab.active) {
          index = tab.index;
          opened_tab = tab.id;
        }
      }
    }
    shell_->OmniboxPlaceOrdinaryNewTab(browser, index);
    shell_->OmniboxNoteUserOpenedTab(browser, opened_tab);  // Open Tab step.
  }
  ClosePopup(/*stop_query=*/false);
  FinishCommit();
}

void PhiOmniboxSession::DeleteRow(int index) {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  if (index < 0 || index >= static_cast<int>(rows_.size()) ||
      !rows_[static_cast<size_t>(index)].deletable || !framework ||
      !browser.valid()) {
    return;
  }
  // No local removal: Chromium drops the match and the running query
  // reports the shorter set, with the arrows' pick kept by place (the
  // Mac's deleteSuggestion).
  framework->DeleteOmniboxMatch(browser.value,
                                rows_[static_cast<size_t>(index)].line);
}

RECT PhiOmniboxSession::RowDeleteRect(int row) const {
  RECT rc = {};
  if (!popup_ || row < 0 || row >= static_cast<int>(rows_.size()) ||
      !rows_[static_cast<size_t>(row)].deletable || row != hovered_) {
    // Only under the pointer, not on the arrows' pick (Mac 00e3ad2d).
    return RECT{};
  }
  ::GetClientRect(popup_, &rc);
  const int top = rc.top + Scaled(kPopupInset) + row * Scaled(kRowHeight);
  const int size = Scaled(24);
  const int right = rc.right - Scaled(10);
  const int y = top + (Scaled(kRowHeight) - size) / 2;
  return RECT{right - size, y, right, y + size};
}

int PhiOmniboxSession::RowAtY(int y) const {
  return PhiOmniboxRowAtY(y, static_cast<int>(rows_.size()), Scaled(kRowHeight),
                          Scaled(kPopupInset));
}

void PhiOmniboxSession::PopupHover(int x, int y) {
  // The pointer only LIGHTS a row; it never arms it. Enter commits what the
  // field shows unless the arrows picked a row, so a cursor resting over the
  // list cannot redirect a typed URL.
  const int row = y < 0 ? -1 : RowAtY(y);
  const bool changed = row != hovered_;
  hovered_ = row;
  const RECT remove = RowDeleteRect(row);
  const POINT pt = {x, y};
  const bool over_delete = row >= 0 && ::PtInRect(&remove, pt) != FALSE;
  if ((changed || over_delete != hovered_delete_) && popup_) {
    hovered_delete_ = over_delete;
    ::InvalidateRect(popup_, nullptr, TRUE);
  }
}

void PhiOmniboxSession::PopupClick(int x, int y) {
  // A click on a row's × forgets it; anywhere else opens the row under it,
  // whatever the arrows had armed — in its open tab with Ctrl held.
  const int row = RowAtY(y);
  const RECT remove = RowDeleteRect(row);
  if (row >= 0 && ::PtInRect(&remove, POINT{x, y})) {
    DeleteRow(row);
    return;
  }
  CommitRow(row, ::GetKeyState(VK_CONTROL) < 0);
}

void PhiOmniboxSession::PaintPopup(HWND popup, HDC dc) {
  RECT rc = {};
  ::GetClientRect(popup, &rc);
  const PhiPalette palette = CardPalette();
  HBRUSH bg = ::CreateSolidBrush(palette.card);
  ::FillRect(dc, &rc, bg);
  ::DeleteObject(bg);
  // No rim here: DWM draws the rounded border and shadow (ShowPopup).
  ::SetBkMode(dc, TRANSPARENT);
  HFONT text_font = shell_->OmniboxTextFont();
  HFONT icon_font = shell_->OmniboxIconFont();
  HFONT hint_font = shell_->OmniboxHintFont();
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  favicon_missing_ = false;
  for (size_t i = 0; i < rows_.size(); ++i) {
    const Row& row = rows_[i];
    const int index = static_cast<int>(i);
    RECT r = {rc.left + Scaled(6),
              rc.top + Scaled(kPopupInset) + index * Scaled(kRowHeight),
              rc.right - Scaled(6), 0};
    r.bottom = r.top + Scaled(kRowHeight);
    // Neutral selection: the emphasized ink wash, never the accent fill.
    // The selected row carries a 3 dip accent bar on its leading edge so
    // Enter's target stays clear beside the hover wash.
    const COLORREF row_bg = index == selected_  ? palette.hover_strong
                            : index == hovered_ ? palette.hover
                                                : palette.card;
    if (row_bg != palette.card) {
      PhiFillRoundRectAA(dc, r, Scaled(6), row_bg);
    }
    if (index == selected_) {
      RECT bar = {r.left, r.top + Scaled(6), r.left + Scaled(3),
                  r.bottom - Scaled(6)};
      PhiFillRoundRectAA(dc, bar, Scaled(1), palette.accent);
    }
    RECT glyph_rc = {r.left + Scaled(4), r.top, r.left + Scaled(28), r.bottom};
    // A history row shows its page's favicon (the Mac's faviconPageURL);
    // the fetch is async, so a miss paints the glyph and repaints on
    // arrival (RebuildNavState).
    bool drew_favicon = false;
    const bool history = row.type.find("history") != std::string::npos;
    if (history && framework && browser.valid() && !row.url.empty()) {
      int width = 0;
      int height = 0;
      const unsigned char* pixels = framework->FaviconForUrlBgra(
          browser.value, base::WideToUTF8(row.url).c_str(), &width, &height);
      if (pixels && width > 0 && height > 0) {
        const int size = Scaled(16);
        const int x = (glyph_rc.left + glyph_rc.right - size) / 2;
        const int y = (glyph_rc.top + glyph_rc.bottom - size) / 2;
        drew_favicon =
            PhiDrawBgra(dc, RECT{x, y, x + size, y + size}, pixels, width,
                        height);
      } else {
        favicon_missing_ = true;
      }
    }
    if (!drew_favicon) {
      // Type glyph: search rows a magnifier, bookmarks a star, history a
      // clock, everything else a globe.
      const wchar_t glyph =
          row.type.find("search") != std::string::npos     ? L'\uE721'
          : row.type.find("bookmark") != std::string::npos ? L'\uE734'
          : history                                        ? L'\uE81C'
                                                           : L'\uE774';
      HGDIOBJ glyph_font = icon_font ? ::SelectObject(dc, icon_font) : nullptr;
      ::SetTextColor(dc, palette.label_dim);
      const wchar_t glyph_text[2] = {glyph, L'\0'};
      PhiDrawTextAA(dc, glyph_text, 1, &glyph_rc,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      if (glyph_font) {
        ::SelectObject(dc, glyph_font);
      }
    }
    RECT text_rc = {glyph_rc.right + Scaled(6), r.top, r.right - Scaled(8),
                    r.bottom};
    // The trailing stack, right to left: the × of a hovered deletable row
    // (the Mac's delete button), then "Hold Ctrl to switch →" on a row that has
    // an open tab (the Mac's SwitchToTabView).
    const RECT remove = RowDeleteRect(index);
    if (remove.right > remove.left) {
      if (hovered_delete_ && index == hovered_) {
        PhiFillCapsuleAA(dc, remove, PhiBlend(palette.ink, row_bg, 24));
      }
      HGDIOBJ previous = icon_font ? ::SelectObject(dc, icon_font) : nullptr;
      ::SetTextColor(dc, palette.label_dim);
      RECT glyph = remove;
      PhiDrawTextAA(dc, L"\uE711", 1, &glyph,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      if (previous) {
        ::SelectObject(dc, previous);
      }
      text_rc.right = remove.left - Scaled(6);
    }
    if (row.has_tab_match) {
      const wchar_t* hint =
          PhiStr(split_anchor_.valid()
                     ? "addressBar.suggestions.addOpenTabToSplitHintCtrl"
                     : "addressBar.suggestions.switchToOpenTabHintCtrl");
      HGDIOBJ previous = hint_font ? ::SelectObject(dc, hint_font) : nullptr;
      RECT measure = text_rc;
      PhiDrawTextAA(dc, hint, -1, &measure,
                    DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
      // At most half the row: the row's own text keeps the rest.
      const int width =
          std::min<int>(measure.right - measure.left,
                        (text_rc.right - text_rc.left) / 2);
      RECT hint_rc = {text_rc.right - width, r.top, text_rc.right, r.bottom};
      ::SetTextColor(dc, PhiBlend(palette.label_dim, row_bg, 190));
      PhiDrawTextAA(dc, hint, -1, &hint_rc,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
      if (previous) {
        ::SelectObject(dc, previous);
      }
      text_rc.right = hint_rc.left - Scaled(8);
    }
    // Chromium's swap_contents_and_description: some rows (a navigation
    // suggestion's title) read description first.
    const std::wstring& title = row.swap ? row.description : row.contents;
    const std::wstring& subtitle = row.swap ? row.contents : row.description;
    HGDIOBJ prev_font = text_font ? ::SelectObject(dc, text_font) : nullptr;
    ::SetTextColor(dc, palette.label);
    RECT measure = text_rc;
    PhiDrawTextAA(dc, title.c_str(), -1, &measure,
                  DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    // A long title gives way to its subtitle only down to the subtitle's
    // preferred width, at most 120 pt (the Mac's PHI-2420-era rule), so the
    // URL stays readable beside it instead of being squeezed out.
    const std::wstring desc =
        subtitle.empty() ? std::wstring() : L"\u2014 " + subtitle;
    LONG subtitle_reserve = 0;
    if (!desc.empty()) {
      RECT desc_measure = text_rc;
      PhiDrawTextAA(dc, desc.c_str(), -1, &desc_measure,
                    DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
      subtitle_reserve = std::min<LONG>(
          desc_measure.right - desc_measure.left, Scaled(120)) + Scaled(8);
    }
    RECT contents_rc = text_rc;
    contents_rc.right = std::min(
        std::max(text_rc.left, text_rc.right - subtitle_reserve),
        static_cast<LONG>(text_rc.left + (measure.right - measure.left)));
    PhiDrawTextAA(dc, title.c_str(), -1, &contents_rc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    if (!subtitle.empty() && contents_rc.right + Scaled(16) < text_rc.right) {
      RECT desc_rc = {contents_rc.right + Scaled(8), r.top, text_rc.right,
                      r.bottom};
      ::SetTextColor(dc, palette.label_dim);
      PhiDrawTextAA(dc, desc.c_str(), -1, &desc_rc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                        DT_NOPREFIX);
    }
    if (prev_font) {
      ::SelectObject(dc, prev_font);
    }
  }
}

// --- Keyword search ------------------------------------------------------

int PhiOmniboxSession::KeywordLeadingAdvance() const {
  return ChipAdvance(field_);
}

int PhiOmniboxSession::KeywordTrailingAdvance() const {
  return HintAdvance(field_);
}

int PhiOmniboxSession::ChipAdvance(HWND field) const {
  return field && field == keyword_field_ && chip_width_px_ > 0
             ? chip_width_px_ + Scaled(8)
             : 0;
}

int PhiOmniboxSession::HintAdvance(HWND field) const {
  return field && field == hint_field_ && hint_width_px_ > 0
             ? hint_width_px_ + Scaled(8)
             : 0;
}

bool PhiOmniboxSession::IsChipField(HWND edit) const {
  // The fields with room for the chip: the shell's capsule and the
  // floating card (the new-tab page's box has nowhere to draw it).
  return edit && (edit == field_ || edit == FloatingField());
}

void PhiOmniboxSession::RelayoutChip(HWND edit) {
  if (!edit) {
    return;
  }
  if (edit == field_) {
    Position();
    InvalidateCapsule();
  } else if (floating_ && edit == floating_->field()) {
    floating_->Relayout();
  }
}

bool PhiOmniboxSession::ResultsCurrent(const std::wstring& typed) const {
  return !results_input_.empty() &&
         PhiOmniboxTrimTyped(results_input_) == PhiOmniboxTrimTyped(typed);
}

bool PhiOmniboxSession::SpaceShortcutEnabled() const {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  return framework && browser.valid() &&
         framework->KeywordSpaceShortcutEnabled(browser.value);
}

int PhiOmniboxSession::MeasureText(HFONT font,
                                   const std::wstring& text) const {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (!shell_hwnd || text.empty()) {
    return 0;
  }
  HDC dc = ::GetDC(shell_hwnd);
  if (!dc) {
    return 0;
  }
  HGDIOBJ previous = font ? ::SelectObject(dc, font) : nullptr;
  SIZE extent = {};
  ::GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()),
                          &extent);
  if (previous) {
    ::SelectObject(dc, previous);
  }
  ::ReleaseDC(shell_hwnd, dc);
  return extent.cx;
}

void PhiOmniboxSession::InvalidateCapsule() {
  const HWND shell_hwnd = shell_->OmniboxShellWindow();
  if (shell_hwnd) {
    RECT field = ToRect(shell_->OmniboxCapsule().field);
    ::InflateRect(&field, Scaled(2), Scaled(2));
    ::InvalidateRect(shell_hwnd, &field, FALSE);
  }
  if (field_ && ::IsWindow(field_)) {
    ::InvalidateRect(field_, nullptr, TRUE);
  }
}

bool PhiOmniboxSession::AcceptKeyword(int row) {
  // The chip lives in the shell's capsule or the floating card: only
  // those fields enter keyword search.
  const HWND edit = FocusedField();
  if (keyword_mode() || !IsChipField(edit) || row < 0 ||
      row >= static_cast<int>(rows_.size())) {
    return false;
  }
  const Row& picked = rows_[static_cast<size_t>(row)];
  if (picked.engine.empty() || picked.keyword.empty()) {
    return false;
  }
  // A row that already carried a query ("bing.com maps") keeps it as the
  // text; the selection hint starts the query empty.
  const std::wstring query = picked.url.empty() ? std::wstring()
                                                : picked.contents;
  EnterKeyword(edit, picked.keyword, picked.engine, query);
  SavePageDraft(edit, query);
  return true;
}

void PhiOmniboxSession::EnterKeyword(HWND edit,
                                      std::wstring keyword,
                                      std::wstring engine,
                                      const std::wstring& query) {
  keyword_field_ = edit;
  keyword_keyword_ = std::move(keyword);
  keyword_engine_ = std::move(engine);
  // The Mac badge: 10 of padding either side of the 13/600 label, at most
  // 160 wide.
  chip_width_px_ =
      Scaled(20) + std::min(MeasureText(shell_->OmniboxChipFont(),
                                        keyword_engine_),
                            Scaled(140));
  const HWND hinted = hint_field_;
  hint_field_ = nullptr;
  hint_text_.clear();
  hint_width_px_ = 0;
  HidePopup();
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  if (framework && browser.valid()) {
    framework->StopOmniboxQuery(browser.value);
  }
  programmatic_ = true;
  ::SetWindowTextW(edit, query.c_str());
  ::SendMessageW(edit, EM_SETSEL, query.size(), query.size());
  programmatic_ = false;
  // Beside the chip the empty field asks for the query, not for a URL.
  ::SendMessageW(edit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(
                     PhiStr("addressBar.keywordSearch.queryPlaceholder")));
  if (hinted != edit) {
    RelayoutChip(hinted);
  }
  RelayoutChip(edit);
}

void PhiOmniboxSession::ExitKeyword(const std::wstring& text, bool requery) {
  if (!keyword_mode()) {
    return;
  }
  // Backspace passes keyword_keyword_ itself: copy before it is cleared.
  const std::wstring restore = text;
  const HWND edit = keyword_field_;
  keyword_field_ = nullptr;
  keyword_keyword_.clear();
  keyword_engine_.clear();
  chip_width_px_ = 0;
  if (edit && ::IsWindow(edit)) {
    ::SendMessageW(edit, EM_SETCUEBANNER, TRUE,
                   reinterpret_cast<LPARAM>(PhiStr(
                       "addressBar.configuration.defaultPlaceholder")));
    // Unsuppressed, the EDIT's EN_CHANGE runs autocomplete on `text` —
    // the keyword's hint comes back with it.
    programmatic_ = !requery;
    ::SetWindowTextW(edit, restore.c_str());
    ::SendMessageW(edit, EM_SETSEL, restore.size(), restore.size());
    programmatic_ = false;
  }
  RelayoutChip(edit);
}

void PhiOmniboxSession::CommitKeyword(HWND edit) {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  if (!edit || !::IsWindow(edit) || !framework || !browser.valid() ||
      !SubmissionTargetIsCurrent()) {
    return;
  }
  const std::wstring query = PhiOmniboxTrimTyped(TextOf(edit));
  if (query.empty()) {
    return;  // Nothing to search yet (the Mac's guard).
  }
  const std::string url = framework->KeywordSearchUrl(
      browser.value, base::WideToUTF8(keyword_keyword_).c_str(),
      base::WideToUTF8(query).c_str());
  if (url.empty()) {
    // The engine went away or cannot take a query any more — the Mac beeps.
    ::MessageBeep(MB_OK);
    return;
  }
  DiscardPageDraft(edit);
  NavigateCommitted(framework, browser, url);
}

void PhiOmniboxSession::OpenEngineSite(const PhiOmniboxRow& row) {
  phi_framework::PhiFramework* framework = shell_->OmniboxFramework();
  const BrowserId browser = shell_->OmniboxBrowser();
  if (!framework || !browser.valid() || row.keyword.empty()) {
    return;
  }
  // The framework needs search terms to build any URL; the keyword itself
  // serves, since only the scheme and host survive.
  const std::string keyword = base::WideToUTF8(row.keyword);
  const std::string site = PhiOmniboxEngineSite(
      framework->KeywordSearchUrl(browser.value, keyword.c_str(),
                                  keyword.c_str()));
  if (site.empty()) {
    ::MessageBeep(MB_OK);  // As the Mac: no site to open.
    return;
  }
  DiscardPageDraft(FocusedField());
  ClosePopup(/*stop_query=*/false);
  NavigateCommitted(framework, browser, site);
}

void PhiOmniboxSession::NavigateCommitted(
    phi_framework::PhiFramework* framework,
    BrowserId browser,
    const std::string& url) {
  shell_->OmniboxNativePageCommitting();
  // As Commit: `browser` is the WINDOW's, where a new tab is born; otherwise
  // the page the field describes — a presented peek navigates in place.
  BrowserId target = browser;
  if (new_tab_pending_ || shell_->OmniboxBrowserPlaceholding()) {
    new_tab_pending_ = false;  // As Commit: the tab is born on commit.
    PlaceUserNewTab(framework, browser, framework->NewTab(browser.value, ""));
  } else {
    target = shell_->OmniboxPageBrowser();
    if (!target.valid()) {
      // Aimed at a peek that closed meanwhile: dropped, the chip with it.
      ExitKeyword(std::wstring(), /*requery=*/false);
      Sync(/*force=*/true);
      return;
    }
  }
  if (target == browser) {
    shell_->OmniboxLeaveReader();
  }
  framework->Navigate(target.value, url.c_str());
  // The chip (if up) comes down with the commit; the URL fills the field
  // once the navigation reports, as after any commit.
  ExitKeyword(std::wstring(), /*requery=*/false);
  Sync(/*force=*/true);
  FinishCommit();
}

void PhiOmniboxSession::UpdateKeywordHint() {
  std::wstring text;
  int width = 0;
  // The hint (and the chip) belong to the shell's own field or the
  // floating card; the new-tab page's box has no room to draw them in.
  const HWND focused = FocusedField();
  if (!keyword_mode() && IsChipField(focused) && !rows_.empty()) {
    // What the user typed — not an inline completion or an arrowed row's
    // fill (the Mac reads state.inputText, never the field editor).
    const std::wstring& typed = user_text_;
    const bool current = ResultsCurrent(typed);
    const int hint = PhiOmniboxKeywordHintRow(rows_, selected_, typed, current);
    if (hint >= 0) {
      const bool space =
          PhiOmniboxSpaceKeywordRow(rows_, arrowed_ ? selected_ : -1, typed,
                                    current, SpaceShortcutEnabled()) >= 0;
      text = PhiStrF(space ? "addressBar.keywordSearch.tabOrSpaceHint"
                           : "addressBar.keywordSearch.tabHint",
                     {rows_[static_cast<size_t>(hint)].engine});
      // Never more than a third of the box: the text keeps its room.
      int box = 0;
      if (focused == field_) {
        const SidebarRect field = shell_->OmniboxCapsule().field;
        box = field.right - field.left;
      } else {
        RECT card = {};
        ::GetClientRect(floating_->hwnd(), &card);
        box = card.right - card.left;
      }
      width = std::min(MeasureText(shell_->OmniboxHintFont(), text), box / 3);
    }
  }
  const HWND hinted = text.empty() ? nullptr : focused;
  if (text == hint_text_ && width == hint_width_px_ && hinted == hint_field_) {
    return;
  }
  const HWND previous = hint_field_;
  hint_text_ = std::move(text);
  hint_width_px_ = width;
  hint_field_ = hinted;
  if (previous && previous != hinted) {
    RelayoutChip(previous);
  }
  RelayoutChip(hinted);
}

void PhiOmniboxSession::PaintKeyword(HDC dc) {
  if (!field_ || !dc ||
      (keyword_field_ != field_ && hint_field_ != field_)) {
    return;
  }
  const PhiOmniboxCapsule capsule = shell_->OmniboxCapsule();
  if (capsule.field.right <= capsule.field.left) {
    return;
  }
  // Where the text would start and stop WITHOUT the two: the chip sits at
  // the start, the hint ends at the stop, and the EDIT runs between.
  const SidebarRect text = PhiOmniboxTextRect(
      capsule, Scaled(20), Scaled(12), Scaled(8), Scaled(8));
  PaintKeywordIn(dc,
                 RECT{text.left, capsule.field.top, text.right,
                      capsule.field.bottom},
                 shell_->OmniboxFieldPalette(), field_);
}

void PhiOmniboxSession::PaintKeywordIn(HDC dc,
                                       const RECT& text,
                                       const PhiPalette& palette,
                                       HWND edit) {
  const bool chip = keyword_mode() && edit == keyword_field_;
  const bool hint = !hint_text_.empty() && edit == hint_field_;
  if (!dc || !edit || (!chip && !hint)) {
    return;
  }
  const int previous_mode = ::SetBkMode(dc, TRANSPARENT);
  if (chip) {
    // The Mac badge: a 24-tall accent capsule carrying the engine's name in
    // the 13/600 face, legible ink on the accent.
    const int half = Scaled(12);
    const int mid = (text.top + text.bottom) / 2;
    const RECT badge = {text.left, mid - half, text.left + chip_width_px_,
                        mid + half};
    // A seeded engine wears its brand (the Mac's brandColor), with white
    // ink; every other engine the accent.
    const int brand = PhiOmniboxKeywordBrand(keyword_keyword_);
    PhiFillCapsuleAA(dc, badge,
                     brand >= 0 ? RGB((brand >> 16) & 0xFF,
                                      (brand >> 8) & 0xFF, brand & 0xFF)
                                : palette.accent);
    RECT label = {badge.left + Scaled(10), badge.top, badge.right - Scaled(10),
                  badge.bottom};
    HFONT font = shell_->OmniboxChipFont();
    HGDIOBJ previous = font ? ::SelectObject(dc, font) : nullptr;
    ::SetTextColor(dc, brand >= 0 ? RGB(0xFF, 0xFF, 0xFF) : palette.on_accent);
    PhiDrawTextAA(dc, keyword_engine_.c_str(), -1, &label,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    if (previous) {
      ::SelectObject(dc, previous);
    }
  }
  if (hint) {
    RECT hint_rc = {text.right - hint_width_px_, text.top, text.right,
                    text.bottom};
    HFONT font = shell_->OmniboxHintFont();
    HGDIOBJ previous = font ? ::SelectObject(dc, font) : nullptr;
    ::SetTextColor(dc, palette.label_dim);
    PhiDrawTextAA(dc, hint_text_.c_str(), -1, &hint_rc,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                      DT_NOPREFIX);
    if (previous) {
      ::SelectObject(dc, previous);
    }
  }
  ::SetBkMode(dc, previous_mode);
}

namespace {

// Where Ctrl+Backspace stops: back over the spaces before the caret, then
// over one run of letters and digits, or of anything else.
DWORD PreviousWordStart(const std::wstring& text, DWORD caret) {
  DWORD at = std::min<DWORD>(caret, static_cast<DWORD>(text.size()));
  while (at > 0 && ::iswspace(text[at - 1])) {
    --at;
  }
  if (at == 0) {
    return 0;
  }
  const bool word = ::IsCharAlphaNumericW(text[at - 1]) != FALSE;
  while (at > 0 && !::iswspace(text[at - 1]) &&
         (::IsCharAlphaNumericW(text[at - 1]) != FALSE) == word) {
    --at;
  }
  return at;
}

}  // namespace

// static
void PhiOmniboxSession::RepaintFieldNow(HWND field) {
  if (field && ::IsWindow(field)) {
    ::RedrawWindow(field, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
  }
}

// static
void PhiOmniboxSession::DeleteWordBack(HWND field) {
  DWORD start = 0;
  DWORD end = 0;
  ::SendMessageW(field, EM_GETSEL, reinterpret_cast<WPARAM>(&start),
                 reinterpret_cast<LPARAM>(&end));
  if (start == end) {
    start = PreviousWordStart(TextOf(field), end);
    if (start == end) {
      return;
    }
    ::SendMessageW(field, EM_SETSEL, start, end);
  }
  // As typing would: undoable, and EN_CHANGE reruns the query.
  ::SendMessageW(field, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L""));
}

bool PhiOmniboxSession::PaintField(HWND field) {
  RECT rc = {};
  ::GetClientRect(field, &rc);
  if (rc.right <= 0 || rc.bottom <= 0) {
    return false;
  }
  if (!field_surface_ || field_surface_->width() != rc.right ||
      field_surface_->height() != rc.bottom) {
    field_surface_ = std::make_unique<PhiLayerSurface>(rc.right, rc.bottom);
  }
  if (!field_surface_->valid()) {
    return false;
  }
  PAINTSTRUCT ps = {};
  HDC dc = ::BeginPaint(field, &ps);
  const HDC buffer = field_surface_->dc();
  const HBRUSH background = reinterpret_cast<HBRUSH>(::SendMessageW(
      ::GetParent(field), WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(buffer),
      reinterpret_cast<LPARAM>(field)));
  ::FillRect(buffer, &rc,
              background ? background : ::GetSysColorBrush(COLOR_WINDOW));
  // Let the native EDIT draw selection, scrolling, cue text and IME using
  // its parent's palette. Supply opaque alpha: zero-alpha GDI glyphs get
  // washed out when the shell's DWM frame extends beneath the address row.
  ::CallWindowProcW(g_edit_base_proc, field, WM_PRINTCLIENT,
                    reinterpret_cast<WPARAM>(buffer),
                    PRF_CLIENT | PRF_ERASEBKGND);
  ::GdiFlush();
  // SAFETY: PhiLayerSurface owns a tightly packed, top-down 32-bit DIB.
  auto pixels = UNSAFE_BUFFERS(base::span<uint32_t>(
      static_cast<uint32_t*>(field_surface_->bits()),
      field_surface_->byte_size() / 4));
  for (auto& pixel : pixels) {
    pixel |= 0xFF000000u;
  }
  ::BitBlt(dc, 0, 0, rc.right, rc.bottom, buffer, 0, 0, SRCCOPY);
  ::EndPaint(field, &ps);
  return true;
}

// static
bool PhiUrlWordAt(std::wstring_view text, int at, int* start, int* end) {
  const int size = static_cast<int>(text.size());
  if (size == 0) {
    return false;
  }
  at = std::clamp(at, 0, size - 1);
  const auto type_of = [&](int i) {
    WORD type = 0;
    ::GetStringTypeW(CT_CTYPE1, &text[static_cast<size_t>(i)], 1, &type);
    return type;
  };
  const auto digit = [&](int i) {
    return i >= 0 && i < size && (type_of(i) & C1_DIGIT) != 0;
  };
  const auto letter = [&](int i) {
    return i >= 0 && i < size && (type_of(i) & C1_ALPHA) != 0;
  };
  // 0 a space, 1 a word character, 2 punctuation. A dot stays inside a
  // number and an apostrophe inside a word; an underscore joins.
  const auto kind = [&](int i) {
    const wchar_t c = text[static_cast<size_t>(i)];
    const WORD type = type_of(i);
    if (type & (C1_SPACE | C1_BLANK | C1_CNTRL)) {
      return 0;
    }
    if (c == L'_' || (type & (C1_ALPHA | C1_DIGIT))) {
      return 1;
    }
    if ((c == L'.' || c == 0xFF0E) && digit(i - 1) && digit(i + 1)) {
      return 1;
    }
    if ((c == L'\'' || c == 0x2019) && letter(i - 1) && letter(i + 1)) {
      return 1;
    }
    // Anything else that is not punctuation rides with its neighbours (an
    // emoji's surrogates, a combining accent).
    return (type & C1_PUNCT) ? 2 : 1;
  };
  const int what = kind(at);
  int lo = at;
  int hi = at + 1;
  if (what == 2) {
    // One punctuation mark is its own word; a run of the same one goes
    // together ("://" is ":" then "//").
    const wchar_t c = text[static_cast<size_t>(at)];
    while (lo > 0 && text[static_cast<size_t>(lo - 1)] == c) {
      --lo;
    }
    while (hi < size && text[static_cast<size_t>(hi)] == c) {
      ++hi;
    }
  } else {
    while (lo > 0 && kind(lo - 1) == what) {
      --lo;
    }
    while (hi < size && kind(hi) == what) {
      ++hi;
    }
  }
  *start = lo;
  *end = hi;
  return true;
}

bool PhiOmniboxSession::IsAddressField(HWND hwnd) {
  return hwnd && ::IsWindow(hwnd) &&
         ::GetWindowLongPtrW(hwnd, GWLP_WNDPROC) ==
             reinterpret_cast<LONG_PTR>(&FieldProc);
}

LRESULT CALLBACK PhiOmniboxSession::FieldProc(HWND hwnd,
                                              UINT msg,
                                              WPARAM wparam,
                                              LPARAM lparam) {
  if (msg == WM_NCDESTROY) {
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);  // See ShellWndProc.
    return ::CallWindowProcW(g_edit_base_proc, hwnd, msg, wparam, lparam);
  }
  auto* self = reinterpret_cast<PhiOmniboxSession*>(
      ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && self->shell_->OmniboxShellDestroying()) {
    // The field dies with the shell; its WM_KILLFOCUS would still reach the
    // framework for a window that is going.
    return ::CallWindowProcW(g_edit_base_proc, hwnd, msg, wparam, lparam);
  }
  switch (msg) {
    case WM_PAINT:
      if (self && self->PaintField(hwnd)) {
        return 0;
      }
      break;
    case WM_ERASEBKGND:
      if (self) {
        return 1;  // PaintField supplies the complete opaque background.
      }
      break;
    case WM_IME_STARTCOMPOSITION:
      // The EDIT is still empty while an IME composes into it, so it would
      // keep drawing the placeholder under the composition.
      if (self && !self->composing_field_ &&
          ::GetWindowTextLengthW(hwnd) == 0) {
        wchar_t cue[256] = {};
        if (::SendMessageW(hwnd, EM_GETCUEBANNER,
                           reinterpret_cast<WPARAM>(cue), std::size(cue))) {
          self->composing_field_ = hwnd;
          self->composing_cue_ = cue;
          ::SendMessageW(hwnd, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(L""));
        }
      }
      break;
    case WM_IME_COMPOSITION:
      // The result of a composition. Left to the EDIT it comes back as one
      // WM_CHAR per character, each a change of its own: the field showed
      // the text growing and a completion offered for its first letter.
      // Typed in one piece here instead. Not for Korean, where the EDIT
      // itself keeps the syllable being composed in its text.
      if (self && (lparam & GCS_RESULTSTR) &&
          PRIMARYLANGID(LOWORD(reinterpret_cast<uintptr_t>(
              ::GetKeyboardLayout(0)))) != LANG_KOREAN) {
        std::wstring committed;
        if (HIMC context = ::ImmGetContext(hwnd)) {
          const LONG bytes = ::ImmGetCompositionStringW(
              context, GCS_RESULTSTR, nullptr, 0);
          if (bytes > 0) {
            committed.resize(bytes / sizeof(wchar_t));
            ::ImmGetCompositionStringW(context, GCS_RESULTSTR,
                                       committed.data(), bytes);
          }
          ::ImmReleaseContext(hwnd, context);
        }
        if (!committed.empty()) {
          self->last_edit_deleted_ = false;
          ::SendMessageW(hwnd, EM_REPLACESEL, TRUE,
                         reinterpret_cast<LPARAM>(committed.c_str()));
          lparam &= ~(GCS_RESULTSTR | GCS_RESULTCLAUSE | GCS_RESULTREADSTR |
                      GCS_RESULTREADCLAUSE);
          if (lparam == 0) {
            return 0;
          }
        }
      }
      break;
    case WM_IME_ENDCOMPOSITION:
      if (self && self->composing_field_ == hwnd) {
        self->composing_field_ = nullptr;
        ::SendMessageW(hwnd, EM_SETCUEBANNER, TRUE,
                       reinterpret_cast<LPARAM>(self->composing_cue_.c_str()));
        if (hwnd == self->field_) {
          self->UpdateFieldCue(::GetFocus() == hwnd);
        }
      }
      break;
    case WM_KEYDOWN:
      if (wparam == VK_RETURN) {
        if (self) {
          if (self->keyword_mode() && hwnd == self->keyword_field_) {
            self->CommitKeyword(hwnd);
          } else if (self->selected_ >= 0 &&
                     (self->arrowed_ ||
                      (!self->exact_url_paste_ &&
                       self->ResultsCurrent(self->user_text_)))) {
            // The arrows' pick, or the default row of rows that answer
            // what is typed (the Mac's selectSuggestion) — Chromium opens
            // it, inline completion included. Rows of a text the user has
            // typed past are stale: the text itself commits instead.
            self->CommitSelection();
          } else {
            // stop_query=false: the omnibox-new-tab pending flag must
            // survive into the commit (the query dies with focus anyway).
            self->ClosePopup(/*stop_query=*/false);
            self->Commit(hwnd);
          }
        }
        return 0;
      }
      if (wparam == VK_ESCAPE) {
        if (self) {
          if (self->keyword_mode() && hwnd == self->keyword_field_) {
            // The chip comes down and the query with it; the next Escape
            // reverts the field as usual.
            self->ExitKeyword(std::wstring(), /*requery=*/true);
            self->DiscardPageDraft(hwnd);
            return 0;
          }
          if (hwnd == self->FloatingField()) {
            // The floating card goes whole on Escape (the Mac's
            // handleKeyDown), and with it the new-tab gesture.
            self->DiscardPageDraft(hwnd);
            self->HideFloating(/*focus_content=*/true);
            return 0;
          }
          if (self->popup_ && ::IsWindowVisible(self->popup_)) {
            // First Escape drops an inline completion or an arrowed row's
            // text and closes the list; the second reverts the field.
            self->RestoreUserText(hwnd);
            self->ClosePopup(/*stop_query=*/true);
            return 0;
          }
          if (hwnd != self->field_) {
            // The new-tab page's omnibox has no URL to revert to: Escape
            // clears what was typed and keeps the caret.
            ::SetWindowTextW(hwnd, L"");
            return 0;
          }
          self->DiscardPageDraft(hwnd);
          self->Sync(/*force=*/true);
          self->shell_->OmniboxFocusContent();
        }
        return 0;
      }
      if ((wparam == VK_DOWN || wparam == VK_UP) && self &&
          !self->rows_.empty()) {
        self->MoveSelection(wparam == VK_DOWN ? 1 : -1);
        return 0;
      }
      if (wparam == VK_TAB && self && self->IsChipField(hwnd) &&
          ::GetKeyState(VK_CONTROL) >= 0) {
        // Tab picks the hinted engine (the Mac's
        // omniBoxTextFieldDidReceiveTabEvent); behind the chip it is inert.
        // Either way the EDIT never sees it — it has no tab stop to go to.
        if (!self->keyword_mode()) {
          const std::wstring typed = self->user_text_;
          self->AcceptKeyword(PhiOmniboxKeywordHintRow(
              self->rows_, self->selected_, typed,
              self->ResultsCurrent(typed)));
        }
        return 0;
      }
      if (wparam == VK_DELETE && self) {
        if (::GetKeyState(VK_SHIFT) < 0 && ::GetKeyState(VK_CONTROL) >= 0 &&
            self->selected_ >= 0 &&
            self->selected_ < static_cast<int>(self->rows_.size()) &&
            self->rows_[static_cast<size_t>(self->selected_)].deletable) {
          // Shift+Delete on an armed row Chromium can forget removes it
          // (Chrome's own chord), instead of the EDIT's cut.
          self->DeleteRow(self->selected_);
          return 0;
        }
        self->last_edit_deleted_ = true;
      }
      if (self && hwnd == self->FloatingField() &&
          self->shell_->OmniboxClosesFloating(static_cast<UINT>(wparam))) {
        // Ctrl+T again or Ctrl+W closes the floating card, never the tab
        // under it (the Mac's toggleOmniBox / handleCloseTab).
        self->HideFloating(/*focus_content=*/true);
        return 0;
      }
      if (self && hwnd == self->FloatingField() &&
          self->shell_->OmniboxOpensLocation(static_cast<UINT>(wparam))) {
        // Ctrl+L inside the card: the window's accelerators cannot see an
        // owned popup's keys, so the card answers it itself.
        self->OnOpenLocationInFloating();
        return 0;
      }
      if (wparam == VK_INSERT && self && ::GetKeyState(VK_SHIFT) < 0 &&
          ::GetKeyState(VK_CONTROL) >= 0) {
        self->PasteInto(hwnd);  // Shift+Insert: the EDIT's own paste.
        return 0;
      }
      break;
    case WM_CHAR:
      // These keys are handled above; letting them reach the EDIT would
      // only produce the "unhandled character" beep.
      // (Ctrl+Enter arrives as a line feed.)
      if (wparam == VK_RETURN || wparam == VK_ESCAPE || wparam == VK_TAB ||
          wparam == 0x0A || wparam == 0x0C || wparam == 0x14 ||
          wparam == 0x17) {  // ^L ^T ^W
        return 0;
      }
      if (self) {
        // Backspace (and the 0x7F of Ctrl+Backspace) removes text: the
        // query it starts asks for no inline completion, or what was just
        // deleted would come straight back. Anything else typed may
        // complete again.
        self->last_edit_deleted_ =
            wparam == VK_BACK || wparam == 0x7F || wparam == 0x18;  // ^X
      }
      if ((wparam == VK_BACK || wparam == 0x7F) && self &&
          self->keyword_mode() &&
          hwnd == self->keyword_field_ && ::GetWindowTextLengthW(hwnd) == 0) {
        // Backspace on an empty query takes the chip off and puts the
        // keyword back (the Mac's exitKeywordSearchIfEmpty). At the CHAR
        // stage, not the key-down: TranslateMessage has already queued
        // this character by the time the key-down is dispatched, and the
        // EDIT deletes on it — handled there, it would eat the restored
        // keyword's last letter.
        self->ExitKeyword(self->keyword_keyword_, /*requery=*/true);
        return 0;
      }
      if (wparam == 0x7F) {
        // Ctrl+Backspace. A stock EDIT types the DEL character it arrives
        // as; it deletes the word before the caret, as in every browser.
        DeleteWordBack(hwnd);
        return 0;
      }
      if (wparam == L' ' && self && self->IsChipField(hwnd) &&
          !self->keyword_mode() && ::GetKeyState(VK_CONTROL) >= 0 &&
          ::GetKeyState(VK_MENU) >= 0) {
        // Space at the end of the text, nothing selected: picks the armed
        // engine row (the Mac's handleKeywordSearchSpaceKeyDown). Anywhere
        // else it is a space.
        DWORD sel_start = 0;
        DWORD sel_end = 0;
        ::SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_start),
                       reinterpret_cast<LPARAM>(&sel_end));
        const std::wstring typed = TextOf(hwnd);
        if (sel_start == sel_end && sel_end == typed.size() &&
            // Only a row the ARROWS armed: the default row is armed on its
            // own now, and "bing.com foo" + Space must stay a space.
            self->AcceptKeyword(PhiOmniboxSpaceKeywordRow(
                self->rows_, self->arrowed_ ? self->selected_ : -1, typed,
                self->ResultsCurrent(typed), self->SpaceShortcutEnabled()))) {
          return 0;
        }
      }
      if (wparam == 0x16 && self) {
        self->PasteInto(hwnd);  // Ctrl+V pastes inside the EDIT, not by
        return 0;               // WM_PASTE: sanitize it here too.
      }
      break;
    case WM_PASTE:
      if (self) {
        self->last_edit_deleted_ = false;
        self->PasteInto(hwnd);
        return 0;
      }
      break;
    case WM_CUT:
    case WM_CLEAR:
      if (self) {
        self->last_edit_deleted_ = true;
      }
      break;
    case WM_KILLFOCUS:
      // The user left the field: the dropdown has nothing to complete, and
      // a chip left standing would search the next thing typed.
      if (self) {
        self->ClosePopup(/*stop_query=*/true);
        if (self->keyword_mode() && hwnd == self->keyword_field_) {
          self->ExitKeyword(std::wstring(), /*requery=*/false);
          self->Sync(/*force=*/true);
        }
        if (hwnd == self->field_) {
          self->OnFieldBlurred();
        }
      }
      break;
    case WM_MOUSEMOVE:
      // The capsule's hover brighten while the cursor rides the EDIT (the
      // child swallows the shell's mouse moves over the text area). The
      // new-tab page's field has no capsule.
      if (self && hwnd == self->field_ && !self->field_hover_) {
        self->SetFieldHover(true);
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
        ::TrackMouseEvent(&track);
      }
      break;
    case WM_MOUSELEAVE:
      if (self && hwnd == self->field_) {
        self->SetFieldHover(false);
      }
      break;
    case WM_SETFOCUS: {
      if (self && (hwnd == self->field_ || hwnd == self->FloatingField())) {
        // The hosted Chromium widget is a child and does not receive the
        // activation change when a native address field takes the keyboard.
        // Deactivate it so its page observes blur and dismisses its UI.
        auto* framework = self->shell_->OmniboxFramework();
        const BrowserId browser = self->shell_->OmniboxBrowser();
        if (framework && browser.valid()) {
          framework->FocusBrowserWindow(browser.value, false);
        }
      }
      if (self && hwnd == self->field_) {
        self->OnFieldFocused();
      }
      const LRESULT result =
          ::CallWindowProcW(g_edit_base_proc, hwnd, msg, wparam, lparam);
      SelectWholeField(hwnd);  // Typing replaces the whole URL.
      if (self && !self->rows_.empty()) {
        // A matching tab in another window may have changed while this
        // draft was out of focus, without a local strip rebuild.
        self->RefreshLiveTabMatches();
      }
      if (self && hwnd == self->shell_->OmniboxNativePageField() &&
          !self->user_text_.empty() && !self->keyword_mode()) {
        auto* framework = self->shell_->OmniboxFramework();
        const BrowserId browser = self->shell_->OmniboxBrowser();
        if (framework && browser.valid()) {
          framework->StartOmniboxQuery(
              browser.value, base::WideToUTF8(self->user_text_).c_str(), true);
        }
      }
      ::InvalidateRect(hwnd, nullptr, FALSE);
      return result;
    }
    case WM_CONTEXTMENU:
      if (self) {
        self->shell_->OmniboxFieldPressed();
        if (hwnd == self->field_ && self->field_at_rest_) {
          // The stock menu would have focused the EDIT, and Copy must find
          // the whole URL rather than the resting text.
          ::SetFocus(hwnd);
        }
        // The EDIT's stock menu is replaced by the Fluent flyout (§3.5).
        // Shift+F10 / the menu key arrive with (-1, -1): anchor those on
        // the caret's field.
        POINT screen = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (screen.x == -1 && screen.y == -1) {
          RECT rc = {};
          ::GetWindowRect(hwnd, &rc);
          screen = {rc.left + (rc.right - rc.left) / 3, rc.bottom};
        }
        self->ShowFieldMenu(hwnd, screen);
        return 0;
      }
      break;
    case WM_LBUTTONDBLCLK: {
      // A double-click selects one part of an address, as Chromium's own
      // field does (the Mac's `1ecc82b3`): the EDIT would take the whole
      // run between two spaces, which in a URL is all of it.
      const LRESULT result =
          ::CallWindowProcW(g_edit_base_proc, hwnd, msg, wparam, lparam);
      const int length = ::GetWindowTextLengthW(hwnd);
      if (length > 0 && !(self && self->composing_field_)) {
        std::wstring text(static_cast<size_t>(length) + 1, L'\0');
        text.resize(static_cast<size_t>(::GetWindowTextW(
            hwnd, text.data(), length + 1)));
        const int at = LOWORD(::SendMessageW(hwnd, EM_CHARFROMPOS, 0, lparam));
        int start = 0;
        int end = 0;
        if (PhiUrlWordAt(text, at, &start, &end)) {
          ::SendMessageW(hwnd, EM_SETSEL, static_cast<WPARAM>(start),
                         static_cast<LPARAM>(end));
        }
      }
      return result;
    }
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
      // A single-line field has nothing to scroll with the wheel, and the
      // default would hand it up to the shell and on to the page behind the
      // field (behind the floating card too).
      return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
      // A press on the field is a press on the shell's chrome that the
      // shell's own click handler never sees (the EDIT is a child window):
      // the extension popup closes on it as on any other chrome press.
      if (self) {
        self->shell_->OmniboxFieldPressed();
        if (msg == WM_LBUTTONDOWN && hwnd == self->field_ &&
            self->field_at_rest_ &&
            self->OpenLocation(/*anchored_only=*/true)) {
          // The sidebar address bar pops out: the press opens the floating
          // omnibox over it for the current page (the Mac's
          // SideAddressBar.mouseDown → openLocationBar). The EDIT never sees
          // the press, so it takes neither focus nor the capture.
          return 0;
        }
        if (msg == WM_LBUTTONDOWN && hwnd == self->field_ &&
            self->field_at_rest_) {
          // The press that starts an edit selects the whole URL, as the Mac's
          // omnibox opens: the EDIT would drop the caret wherever the pointer
          // falls in a text the user has not seen yet.
          ::SetFocus(hwnd);
          return 0;
        }
      }
      break;
  }
  // EDIT also draws directly while editing/selecting. Repaint that output
  // through the opaque buffer after the native operation has completed.
  const bool repaint = self &&
      (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_SETTEXT ||
       msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK ||
       (msg == WM_MOUSEMOVE && (wparam & MK_LBUTTON)) ||
       msg == WM_KILLFOCUS || msg == EM_SETSEL || msg == EM_REPLACESEL ||
       msg == EM_UNDO || msg == WM_PASTE || msg == WM_CUT || msg == WM_CLEAR ||
       msg == WM_UNDO || msg == WM_IME_COMPOSITION ||
       msg == WM_IME_ENDCOMPOSITION);
  // An edit from the keyboard draws once per change, and an IME's result
  // arrives as several: each showed alpha-less, washed-out text for a frame
  // or more while its query ran. The window takes no drawing until the
  // whole operation is over; then one opaque repaint shows the result.
  const bool hold =
      repaint && !g_held_field && ::IsWindowVisible(hwnd) &&
      (msg == WM_CHAR || msg == WM_KEYDOWN || msg == EM_REPLACESEL ||
       msg == EM_UNDO || msg == WM_PASTE || msg == WM_CUT || msg == WM_CLEAR ||
       msg == WM_UNDO || msg == WM_IME_COMPOSITION) &&
      ::LockWindowUpdate(hwnd);
  if (hold) {
    g_held_field = hwnd;
  }
  const LRESULT result =
      ::CallWindowProcW(g_edit_base_proc, hwnd, msg, wparam, lparam);
  if (hold) {
    g_held_field = nullptr;
    ::LockWindowUpdate(nullptr);
  }
  if (repaint) {
    // At once, not when the queue drains: until then the window shows the
    // EDIT's own alpha-less drawing.
    RepaintFieldNow(hwnd);
  }
  return result;
}

}  // namespace phi_client
