// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_keyboard_accelerators.h"

#include <array>
#include <cwchar>
#include <iterator>

namespace phi_client {
PhiKeyboardCommandQueue::PhiKeyboardCommandQueue() = default;
PhiKeyboardCommandQueue::~PhiKeyboardCommandQueue() = default;
}  // namespace phi_client

#if defined(_WIN32)

#include "client/phi_app_menu.h"
#include "client/phi_library.h"
#include "client/phi_page_screenshot.h"
#include "client/phi_preferences.h"
#include "client/phi_screenshot_editor.h"
#include "client/phi_tab_switcher.h"
#include "client/phi_shell_window.h"

#include <imm.h>

namespace phi_client {

namespace {
// The one accelerator service, reachable from the static hook. The client
// creates exactly one for the process lifetime.
PhiKeyboardAccelerators* g_accelerators = nullptr;

// The FIXED shortcuts: Quit (the Mac locks ⌘Q the same way), F5, the app
// menu's keys and the Ctrl+1..9 Space switch. IsReservedCommand says which
// of these fire even while a page has focus.
// Edit keys (Ctrl+C/V/X/Z/A...) stay with the web content and the text
// fields: Ctrl+Z / Ctrl+Shift+Z reach Clear All Tabs' Undo / Redo only when
// neither takes them (page-first, and never with a text field focused);
// everything a user can rebind — Open File, Print, Find, zoom, View Source, DevTools,
// Back / Forward / Home, Settings and the rest — lives in the preferences'
// rebindable table, not here.
constexpr PhiKeyboardAccelerators::Accelerator kAccelerators[] = {
    {'Q', true, true, false, kCmdQuit},
    {VK_F5, false, false, false, kCmdReload},
    // F11 deliberately unbound — see the menu bar's IDC_FULLSCREEN note.
    // The numeric keypad's zoom twins; Ctrl++ / Ctrl+- themselves are the
    // rebindable zoomIn / zoomOut rows.
    {VK_ADD, true, false, false, kCmdZoomIn},
    {VK_SUBTRACT, true, false, false, kCmdZoomOut},
    // The app menu (docs/windows-native-ui.md §3.3): F10, Alt+F, Alt+E
    // (Chrome's and Edge's mnemonics). The solo Alt tap posts the same
    // command from OnKey.
    {VK_F10, false, false, false, kCmdShowAppMenu},
    {'F', false, false, true, kCmdShowAppMenu},
    {'E', false, false, true, kCmdShowAppMenu},
    // Ctrl+Tab / Ctrl+Shift+Tab are the switcher's REBINDABLE rows (the
    // Mac's Show Tab Switcher), matched in OnKey with the rest.
    // Ctrl+1..9 switches Spaces (the Mac's ⌃1..⌃9; the Spaces menu and
    // the pips' hover cards advertise these).
    {'1', true, false, false, kCmdSpace1},
    {'2', true, false, false, kCmdSpace2},
    {'3', true, false, false, kCmdSpace3},
    {'4', true, false, false, kCmdSpace4},
    {'5', true, false, false, kCmdSpace5},
    {'6', true, false, false, kCmdSpace6},
    {'7', true, false, false, kCmdSpace7},
    {'8', true, false, false, kCmdSpace8},
    {'9', true, false, false, kCmdSpace9},
    // The Mac's Edit ▸ Undo / Redo (⌘Z / ⇧⌘Z): the window's Undo history.
    {'Z', true, false, false, kCmdUndoClearTabs},
    {'Z', true, true, false, kCmdRedoClearTabs},
    // Windows' own Redo chord as well (PHI-2360).
    {'Y', true, false, false, kCmdRedoClearTabs},
};

// A native text field (the address field, an inline rename, the find bar)
// has the keyboard: it keeps its own Undo, as the Mac's NSTextView does.
bool TextFieldFocused() {
  const HWND focus = ::GetFocus();
  if (!focus) {
    return false;
  }
  wchar_t name[32] = {};
  ::GetClassNameW(focus, name, static_cast<int>(std::size(name)));
  return ::_wcsicmp(name, L"Edit") == 0 ||
         ::_wcsnicmp(name, L"RichEdit", 8) == 0;
}

// An address field with no typing left to undo gives Ctrl+Z to the window's
// history, so a tab closed just before can still be reopened after the
// page's close moved focus into the omnibox (the Mac's PHI-2490). A classic
// EDIT has no redo of its own (a second Undo undoes the undo), so Redo
// always goes to the window; an IME composition keeps the key.
bool OmniboxHasNothingToReplay(bool redo) {
  const HWND focus = ::GetFocus();
  if (!PhiOmniboxSession::IsAddressField(focus)) {
    return false;
  }
  if (HIMC context = ::ImmGetContext(focus)) {
    const bool composing =
        ::ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0) > 0;
    ::ImmReleaseContext(focus, context);
    if (composing) {
      return false;
    }
  }
  return redo || ::SendMessageW(focus, EM_CANUNDO, 0, 0) == 0;
}

bool IsClearTabsHistoryCommand(UINT command) {
  return command == kCmdUndoClearTabs || command == kCmdRedoClearTabs;
}

// AltGr reaches the app as LEFT Ctrl + RIGHT Alt, so Polish AltGr+N (ń) or
// US-International AltGr+R (®) reads as the Ctrl+Alt+N / Ctrl+Alt+R chords.
// True when Right Alt is down and the focused thread's layout types
// something for `vk` at that shift state: the key is text, not a chord.
// A layout with no AltGr plane (US) answers 0, so Ctrl+Alt chords still
// work there, and Left Ctrl + Left Alt never asks.
bool IsAltGrCharacter(UINT vk, LPARAM lparam, bool shift) {
  if ((::GetKeyState(VK_RMENU) & 0x8000) == 0) {
    return false;
  }
  const HWND focus = ::GetFocus();
  const HKL layout = ::GetKeyboardLayout(
      focus ? ::GetWindowThreadProcessId(focus, nullptr) : 0);
  std::array<BYTE, 256> keys = {};
  keys[VK_CONTROL] = keys[VK_LCONTROL] = 0x80;
  keys[VK_MENU] = keys[VK_RMENU] = 0x80;
  if (shift) {
    keys[VK_SHIFT] = 0x80;
  }
  std::array<wchar_t, 4> out = {};
  // Flag bit 2 (Windows 10 1607+): translate without touching the
  // keyboard state, so a pending dead key the user typed is not consumed.
  const int produced = ::ToUnicodeEx(
      vk, static_cast<UINT>((lparam >> 16) & 0xFF), keys.data(), out.data(),
      static_cast<int>(out.size()), 0x4, layout);
  // -1 is an AltGr dead key (still text); a control character is not.
  return produced < 0 || (produced > 0 && out[0] >= 0x20);
}
}  // namespace

PhiKeyboardAccelerators::PhiKeyboardAccelerators(
    const PhiPreferences& preferences,
    Host& host)
    : preferences_(preferences), host_(host) {
  g_accelerators = this;
}

PhiKeyboardAccelerators::~PhiKeyboardAccelerators() {
  if (hook_) {
    ::UnhookWindowsHookEx(hook_);
    hook_ = nullptr;
  }
  g_accelerators = nullptr;
}

// static
void PhiKeyboardAccelerators::NoteAltChord() {
  if (g_accelerators) {
    g_accelerators->alt_solo_ = false;
  }
}

bool PhiKeyboardAccelerators::Install() {
  if (hook_) {
    return true;
  }
  hook_ = ::SetWindowsHookExW(WH_KEYBOARD, &PhiKeyboardAccelerators::HookProc,
                              nullptr, ::GetCurrentThreadId());
  return hook_ != nullptr;
}

// static
UINT PhiKeyboardAccelerators::MatchFixedAccelerator(UINT vk,
                                                    bool ctrl,
                                                    bool shift,
                                                    bool alt) {
  for (const Accelerator& accel : kAccelerators) {
    if (accel.vk == vk && accel.ctrl == ctrl && accel.shift == shift &&
        accel.alt == alt) {
      return accel.command;
    }
  }
  return 0;
}

// static
bool PhiKeyboardAccelerators::IsReservedCommand(UINT command) {
  switch (command) {
    case kCmdNewTab:
    case kCmdNewWindow:
    case kCmdNewIncognitoWindow:
    case kCmdNewIncognitoSpace:
    case kCmdReopenClosedTab:
    case kCmdCloseTab:
    case kCmdCloseWindow:
    case kCmdQuit:
    case kCmdShowAppMenu:
    case kCmdNextSpace:
    case kCmdPreviousSpace:
    // The sidebar toggle (default Ctrl+S) must work on any page: web apps
    // such as Google Docs and Sheets take Ctrl+S for their own save, so a
    // page-first chord never got back to Phi there (PHI-2239).
    case kCmdToggleSidebar:
    // Chrome reserves its tab cycling from pages (Ctrl+Tab, Ctrl+PageDown);
    // the commands that took those chords over keep that, on any chord.
    case kCmdNextTab:
    case kCmdPreviousTab:
    case kCmdTabSwitcherForward:
    case kCmdTabSwitcherBackward:
      return true;
    default:
      return command >= kCmdSpace1 && command <= kCmdSpace9;
  }
}

// static
bool PhiKeyboardAccelerators::IsChromiumReservedChord(UINT vk,
                                                      bool ctrl,
                                                      bool shift,
                                                      bool alt) {
  if (alt) {
    return vk == VK_F4 && !ctrl && !shift;
  }
  if (!ctrl) {
    return false;
  }
  switch (vk) {
    case 'N':
    case 'T':
    case 'W':
    case VK_TAB:
      return true;
    case VK_F4:
    case VK_PRIOR:
    case VK_NEXT:
      return !shift;
    default:
      return false;
  }
}

bool PhiKeyboardAccelerators::OnUnhandledPageKey(UINT vk,
                                                 bool ctrl,
                                                 bool shift,
                                                 bool alt) {
  const HWND shell = host_.FocusedShellHwnd();
  if (!shell) {
    return false;
  }
  UINT command = preferences_.MatchRebindableChord(vk, ctrl, shift, alt);
  if (!command) {
    command = MatchFixedAccelerator(vk, ctrl, shift, alt);
  }
  if (command == kCmdToggleSidebar && !TakeSidebarTogglePress()) {
    return true;  // A repeat of the held chord: ours, and it does nothing.
  }
  if (command) {
    PhiAppMenu::PostAccelerator(shell, command,
                                host_.FocusedPeekBrowser(shell));
    return true;
  }
  // A default chord the user moved a shortcut away from stays dead.
  return preferences_.IsDisplacedDefaultChord(vk, ctrl, shift, alt);
}

bool PhiKeyboardAccelerators::RunPageMenuCommand(std::string_view command) {
  UINT id = 0;
  if (command == "folio.save") {
    id = kCmdSaveToFolio;
  } else if (command == "capture.area") {
    id = kCmdCaptureArea;
  } else if (command == "capture.page") {
    id = kCmdCaptureFullPage;
  } else {
    return false;
  }
  // The menu was opened on the focused window's page; the command re-checks
  // that page (an http(s) page, not off the record for Folio) as it does for
  // its shortcut.
  const HWND shell = host_.FocusedShellHwnd();
  if (!shell) {
    return false;
  }
  return PhiAppMenu::PostAccelerator(shell, id, BrowserId{});
}

bool PhiKeyboardAccelerators::TakeSidebarTogglePress() {
  if (toggle_sidebar_ran_) {
    return false;
  }
  toggle_sidebar_ran_ = true;
  return true;
}

// static
bool PhiKeyboardAccelerators::AltSoloAfterKeyDown(bool current,
                                                  UINT vk,
                                                  bool repeat) {
  if (vk == VK_MENU) {
    // A repeat (bit 30) is still a solo hold.
    return repeat ? current : true;
  }
  return false;
}

// static
LRESULT CALLBACK PhiKeyboardAccelerators::HookProc(int code,
                                                   WPARAM wparam,
                                                   LPARAM lparam) {
  PhiKeyboardAccelerators* self = g_accelerators;
  if (code != HC_ACTION || !self) {
    return ::CallNextHookEx(nullptr, code, wparam, lparam);
  }
  if (self->OnKey(wparam, lparam)) {
    return 1;
  }
  return ::CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT PhiKeyboardAccelerators::OnKey(WPARAM wparam, LPARAM lparam) {
  if (lparam & 0x80000000) {  // Key-up.
    // Releasing a hold key of the chord that opened it commits an
    // in-flight switch (the Mac's handleFlagsChanged), whatever else is
    // still down.
    if (PhiTabSwitcher::IsActive() &&
        PhiTabSwitcher::ReleasesHold(static_cast<UINT>(wparam))) {
      if (HWND shell = host_.FocusedShellHwnd()) {
        ::PostMessageW(shell, kMsgPhiSwitcherCommit, 0, 0);
      } else {
        PhiTabSwitcher::Cancel();
      }
    }
    // Alt pressed and released with nothing in between opens the app menu
    // — the keyboard's way to the ⋯ flyout, as Alt opens Chrome's. Any
    // chord (Alt+Tab, Alt+Left, Alt+F4, a mnemonic) cleared alt_solo_ on
    // its key-down, so only a bare tap gets here. The key is NOT
    // swallowed: Chromium still sees the release it expects.
    if (wparam == VK_MENU) {
      // The sidebar drops a split row's lift arrows (PhiShellWindow::
      // UpdateLiftRow).
      if (HWND shell = host_.FocusedShellHwnd()) {
        ::PostMessageW(shell, kMsgPhiAltKey, 0, 0);
      }
    }
    if (wparam == VK_MENU && alt_solo_) {
      alt_solo_ = false;
      if (HWND shell = host_.FocusedShellHwnd()) {
        PhiAppMenu::PostAccelerator(shell, kCmdShowAppMenu);
      }
    }
    return 0;
  }
  const bool repeat = (lparam & 0x40000000) != 0;  // Bit 30: was down.
  if (!repeat) {
    toggle_sidebar_ran_ = false;  // A new press.
  }
  // Track whether Alt is being held alone, for the reveal gesture above.
  alt_solo_ = AltSoloAfterKeyDown(alt_solo_, static_cast<UINT>(wparam),
                                  repeat);
  if (wparam == VK_MENU && !repeat) {
    // A pointer resting on a split row shows its lift arrows; the shell
    // calls NoteAltChord then, which ends the solo hold set just above.
    if (HWND shell = host_.FocusedShellHwnd()) {
      ::PostMessageW(shell, kMsgPhiAltKey, 1, 0);
    }
  }
  const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
  const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
  const bool alt = (lparam & 0x20000000) != 0;  // The context code bit.
  if (ctrl || shift) {
    // Alt under a held Shift is a Windows input-language shortcut, even
    // when Shift was pressed before Alt and its key-down preceded the hold.
    // Alt under a held Ctrl — Ctrl+Alt, or AltGr, which arrives as
    // LCtrl+RAlt — is never the bare tap that opens the menu.
    alt_solo_ = false;
  }
  if (ctrl && alt &&
      IsAltGrCharacter(static_cast<UINT>(wparam), lparam, shift)) {
    return 0;  // AltGr typing a character: the page / field gets it.
  }
  // Esc under an open Ctrl+Tab HUD cancels it, and the page never sees it.
  if (PhiTabSwitcher::HandleKeyDown(static_cast<UINT>(wparam))) {
    return 1;
  }
  // Rebindable shortcuts take precedence over fixed ones on the same chord.
  const UINT vk = static_cast<UINT>(wparam);
  UINT command = preferences_.MatchRebindableChord(vk, ctrl, shift, alt);
  if (!command) {
    command = MatchFixedAccelerator(vk, ctrl, shift, alt);
  }
  const bool space_switch =
      (command >= kCmdSpace1 && command <= kCmdSpace9) ||
      (alt && (command == kCmdNextSpace || command == kCmdPreviousSpace));
  // Editing commands stay with the editor. Space shortcuts may suspend it
  // just as clicking a Space does. The editor leaves Alt chords to the
  // shell, but a remapped Ctrl+Z still needs to edit the screenshot.
  // The area selector keeps every chord.
  if (PhiScreenshotOwnsKeyboard() &&
      !(space_switch && PhiScreenshotEditor::OwnsFocus())) {
    return 0;
  }
  // Esc dismisses the Peek card floating over the focused shell (the Mac's
  // window-level Escape), swallowed so the page under it does not also see
  // it. With no card open the key goes to the page as usual.
  if (wparam == VK_ESCAPE && !ctrl && !shift && !alt) {
    if (HWND shell = host_.FocusedShellHwnd()) {
      // The Library over the shell takes Escape first, whoever holds the
      // focus under it (Chromium keeps the web contents focused after the
      // overlay presents): a card drag or rename in flight cancels, else
      // the overlay closes — swallowed either way.
      if (PhiLibrary::HandleEscapeIfBoundTo(PhiShellWindow::FromHwnd(shell))) {
        return 1;
      }
      if (host_.DismissPeeksForShell(shell)) {
        return 1;
      }
      // The sidebar's tab multi-selection ends on Esc (the Mac's 58197a50),
      // swallowed; with none the key goes to the page as usual.
      if (PhiShellWindow* window = PhiShellWindow::FromHwnd(shell);
          window && window->ClearSidebarMultiSelection()) {
        return 1;
      }
    }
  }
  if (wparam == VK_F6 && !ctrl && !alt) {
    // F6 / Shift+F6 cycle the focus, including the visible Peek rail.
    if (HWND shell = host_.FocusedShellHwnd()) {
      ::PostMessageW(shell, kMsgPhiCycleFocus,
                     shift ? kPhiFocusPrevious : kPhiFocusNext, 0);
      return 1;
    }
  }
  // The menu captures the originating presentation before posting, and
  // dispatches valid commands with HIWORD 1 (accelerator provenance).
  // A focused page gets every chord the hosted browser does not reserve
  // before we do; OnUnhandledPageKey runs the shortcut if the page leaves
  // the key alone.
  const auto page_first = [&](HWND shell) {
    return !IsChromiumReservedChord(vk, ctrl, shift, alt) &&
           host_.PageTakesKeys(shell);
  };
  if (command && IsClearTabsHistoryCommand(command) && TextFieldFocused()) {
    if (!OmniboxHasNothingToReplay(command == kCmdRedoClearTabs)) {
      return 0;  // The field's own Undo / Redo.
    }
    // The floating omnibox's field lives in a card owned by the shell, so
    // the focus is not inside the shell's own window tree.
    HWND shell = host_.FocusedShellHwnd();
    if (!shell) {
      shell = ::GetWindow(::GetAncestor(::GetFocus(), GA_ROOT), GW_OWNER);
    }
    if (shell &&
        PhiAppMenu::PostAccelerator(shell, command,
                                    host_.FocusedPeekBrowser(shell))) {
      return 1;
    }
    return 0;
  }
  if (command) {
    if (HWND shell = host_.FocusedShellHwnd()) {
      if (!IsReservedCommand(command) && page_first(shell)) {
        return 0;
      }
      if (command == kCmdTabSwitcherForward ||
          command == kCmdTabSwitcherBackward) {
        // The switcher's chord, default Ctrl+Tab: the held gesture. Its
        // Ctrl and Alt are the hold keys whose release commits (Shift only
        // turns it round, as on the Mac); a chord with neither takes one
        // step at once.
        ::PostMessageW(shell,
                       command == kCmdTabSwitcherForward ? kMsgPhiSwitcherNext
                                                         : kMsgPhiSwitcherPrev,
                       PhiTabSwitcher::HoldMask(ctrl, alt), 0);
        return 1;
      }
      if (command == kCmdToggleSidebar && !TakeSidebarTogglePress()) {
        return 1;  // Holding the chord toggles once (Mac 996edcb1).
      }
      PhiAppMenu::PostAccelerator(shell, command,
                                  host_.FocusedPeekBrowser(shell));
      return 1;  // Swallow: Chromium must not double-handle it.
    }
  }
  // A default chord the user moved a shortcut away from is DEAD (the Mac
  // replaces Chromium's key equivalent, so ⌘T opens nothing once New Tab is
  // ⌘⌥T): swallowed here, or the hosted browser's own accelerator for the
  // default would still fire it.
  if (preferences_.IsDisplacedDefaultChord(vk, ctrl, shift, alt)) {
    if (HWND shell = host_.FocusedShellHwnd()) {
      return page_first(shell) ? 0 : 1;
    }
  }
  return 0;
}

}  // namespace phi_client

#endif  // defined(_WIN32)
