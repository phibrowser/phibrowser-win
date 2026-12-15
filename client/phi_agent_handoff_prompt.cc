// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_agent_handoff_prompt.h"

#include <windows.h>

#include <algorithm>
#include <string>

#include "base/memory/raw_ptr_exclusion.h"
#include "base/strings/utf_string_conversions.h"
#include "client/phi_dwrite.h"
#include "client/phi_i18n.h"
#include "client/phi_popup_chrome.h"
#include "client/phi_secondary_window.h"
#include "client/phi_shell_window.h"

namespace phi_client {

namespace {

// The longest message the prompt shows.
constexpr size_t kMaxMessageChars = 500;

// Cleans an agent's words for display: control characters go, runs of
// newlines collapse to one, the ends are trimmed, and the text is cut to
// `cap` bytes at a UTF-8 boundary with an ellipsis.
std::string SanitizeMessage(const std::string& in, size_t cap) {
  std::string out;
  out.reserve(std::min(in.size(), cap));
  for (const char c : in) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u == '\n' || u == '\r') {
      if (out.empty() || out.back() != '\n') {
        out.push_back('\n');
      }
      continue;
    }
    if (u < 0x20 && u != '\t') {
      continue;
    }
    out.push_back(c);
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '\n')) {
    out.pop_back();
  }
  size_t start = 0;
  while (start < out.size() && (out[start] == ' ' || out[start] == '\n')) {
    ++start;
  }
  out.erase(0, start);
  if (out.size() > cap) {
    size_t cut = cap;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) {
      --cut;
    }
    out.resize(cut);
    out += "…";
  }
  return out;
}

// The shared alert design (the Mac's PhiAlert since cab2e105; on Windows
// PhiPrompt's ContentDialog, docs/windows-native-ui.md §6): 448 wide, body
// padding 24, the title 20/600 in the body, 12 to the 14 message, then a
// footer band with padding 24 and two equal-width 32 dip buttons 8 apart.
constexpr int kWidth = 448;
constexpr int kPad = 24;
constexpr int kContentWidth = kWidth - 2 * kPad;
constexpr int kTitleHeight = 28;
constexpr int kCopySpacing = 12;
constexpr int kButtonHeight = 32;
constexpr int kButtonGap = 8;
constexpr int kFooterHeight = kPad + kButtonHeight + kPad;
constexpr int kTitleSize = 20;
constexpr int kBodySize = 14;

class Prompt : public PhiSecondaryWindow {
 public:
  static Prompt* instance;

  Prompt(const std::string& task_id,
         const std::string& message,
         int64_t slot,
         AgentHost* host)
      : task_id_(task_id),
        // The agent's words, cleaned and capped: this window is TOPMOST
        // and sized to its text.
        message_(base::UTF8ToWide(
            message.empty()
                ? base::WideToUTF8(PhiStr("agent.handoffPrompt.message"))
                : SanitizeMessage(message, kMaxMessageChars))),
        slot_(slot),
        host_(host) {}

  ~Prompt() override {
    for (HBRUSH brush : {card_brush_, ground_brush_}) {
      if (brush) {
        ::DeleteObject(brush);
      }
    }
  }

  const std::string& task_id() const { return task_id_; }

  bool Open(HWND anchor) {
    ClassSpec spec;
    spec.name = L"PhiAgentHandoffPrompt";
    Options options;
    // No caption band and no mark, as PhiPrompt (§6): the title is in the
    // body; Esc is Later, Enter the switch. Unlike PhiPrompt it is not
    // modal: the agent waits, the user may finish what they were doing.
    options.caption_buttons = 0;
    options.caption_height_dip = 0;
    options.show_mark = false;
    options.dialog_keys = kPhiDialogTab | kPhiDialogEscape | kPhiDialogEnter;
    // Created at a provisional size; the body is measured once the window
    // has its DPI, then the frame is fitted and centred.
    const RECT bounds = {0, 0, kWidth, 200};
    if (!CreateSecondary(spec, WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                         WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                         bounds, anchor, PhiStr("agent.handoffPrompt.title"),
                         options)) {
      return false;
    }
    OnColorsChanged();
    CreateChildren();
    Fit();
    CenterOn(anchor);
    // Shown without stealing focus: the user may be mid-keystroke in
    // another app; the flash (the Mac's dock bounce) says something wants
    // them.
    ::ShowWindow(hwnd(), SW_SHOWNOACTIVATE);
    if (anchor) {
      FLASHWINFO flash = {sizeof(flash), anchor,
                          FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
      ::FlashWindowEx(&flash);
    }
    return true;
  }

 protected:
  void OnColorsChanged() override {
    for (HBRUSH* brush : {&card_brush_, &ground_brush_}) {
      if (*brush) {
        ::DeleteObject(*brush);
      }
    }
    card_brush_ = ::CreateSolidBrush(colors().card);
    ground_brush_ = ::CreateSolidBrush(colors().bg);
    Invalidate();
  }

  void OnDpiChanged(UINT old_dpi) override {
    PhiSecondaryWindow::OnDpiChanged(old_dpi);
    for (HWND child : {switch_, later_}) {
      ::SendMessageW(child, WM_SETFONT,
                     reinterpret_cast<WPARAM>(fonts().Get(kBodySize,
                                                          FW_NORMAL)),
                     TRUE);
    }
    Fit();
  }

  void Paint(HDC dc, const RECT&) override {
    RECT client = {};
    ::GetClientRect(hwnd(), &client);
    // The body on `card`, the footer band on the dialog-footer ground with
    // a 1 px separator between them, as PhiPrompt paints them.
    RECT body = {client.left, client.top, client.right, footer_top_};
    ::FillRect(dc, &body, card_brush_);
    RECT footer = {client.left, footer_top_, client.right, client.bottom};
    ::FillRect(dc, &footer, ground_brush_);
    RECT rule = {client.left, footer_top_, client.right, footer_top_ + 1};
    HBRUSH separator = ::CreateSolidBrush(colors().separator);
    ::FillRect(dc, &rule, separator);
    ::DeleteObject(separator);
    ::SetBkMode(dc, TRANSPARENT);
    HGDIOBJ previous =
        ::SelectObject(dc, fonts().Get(kTitleSize, FW_SEMIBOLD));
    ::SetTextColor(dc, colors().label_strong);
    RECT title = title_;
    PhiDrawTextAA(dc, title_text_.c_str(), -1, &title,
                  DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    ::SelectObject(dc, fonts().Get(kBodySize, FW_NORMAL));
    ::SetTextColor(dc, colors().label);
    RECT message = message_rc_;
    PhiDrawTextAA(dc, message_.c_str(), -1, &message,
                  DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    ::SelectObject(dc, previous);
  }

  LRESULT OnWindowMessage(UINT message,
                          WPARAM wparam,
                          LPARAM lparam,
                          bool* handled) override {
    switch (message) {
      case DM_GETDEFID:
        *handled = true;
        return MAKELRESULT(IDOK, DC_HASDEFID);
      case WM_COMMAND:
        if (LOWORD(wparam) == IDOK) {
          Switch();
          *handled = true;
          return 0;
        }
        if (LOWORD(wparam) == IDCANCEL) {
          Destroy();
          *handled = true;
          return 0;
        }
        break;
      case WM_DRAWITEM:
        if (PhiPopupDrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam),
                               colors(), nullptr)) {
          *handled = true;
          return TRUE;
        }
        break;
      case WM_CLOSE:
        Destroy();
        *handled = true;
        return 0;
      default:
        break;
    }
    return PhiSecondaryWindow::OnWindowMessage(message, wparam, lparam,
                                               handled);
  }

  void OnNcDestroy() override {
    if (instance == this) {
      instance = nullptr;
    }
    PhiSecondaryWindow::OnNcDestroy();
  }

 private:
  void CreateChildren() {
    HFONT font = fonts().Get(kBodySize, FW_NORMAL);
    switch_ = ::CreateWindowExW(
        0, L"BUTTON", PhiStr("agent.handoffPrompt.switchToAgentSpaceButton"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 10, 10,
        hwnd(), reinterpret_cast<HMENU>(IDOK), ::GetModuleHandleW(nullptr),
        nullptr);
    later_ = ::CreateWindowExW(
        0, L"BUTTON", PhiStr("agent.handoffPrompt.laterButton"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10,
        hwnd(), reinterpret_cast<HMENU>(IDCANCEL), ::GetModuleHandleW(nullptr),
        nullptr);
    for (HWND child : {switch_, later_}) {
      ::SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    PhiPopupStyleButton(switch_, PhiPopupButtonRole::kPrimary);
    PhiPopupStyleButton(later_, PhiPopupButtonRole::kSecondary);
  }

  // Measures the title and the wrapped message, sizes the frame to them
  // and places the buttons in the footer: the switch first and Later last,
  // each an equal share of the row (Windows' order, as PhiPrompt's).
  void Fit() {
    const int pad = Scaled(kPad);
    const int content_w = Scaled(kContentWidth);
    HDC dc = ::GetDC(hwnd());
    HGDIOBJ old = ::SelectObject(dc, fonts().Get(kTitleSize, FW_SEMIBOLD));
    RECT measure = {0, 0, content_w, 0};
    PhiDrawTextAA(dc, title_text_.c_str(), -1, &measure,
                  DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    const int title_h =
        std::max<int>(measure.bottom, Scaled(kTitleHeight));
    ::SelectObject(dc, fonts().Get(kBodySize, FW_NORMAL));
    measure = {0, 0, content_w, 0};
    PhiDrawTextAA(dc, message_.c_str(), -1, &measure,
                  DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    ::SelectObject(dc, old);
    ::ReleaseDC(hwnd(), dc);
    int y = CaptionHeight() + pad;
    title_ = {pad, y, pad + content_w, y + title_h};
    y += title_h + Scaled(kCopySpacing);
    const int text_h = std::max<int>(measure.bottom, Scaled(20));
    message_rc_ = {pad, y, pad + content_w, y + text_h};
    y += text_h + pad;
    footer_top_ = y;
    y += Scaled(kFooterHeight);
    // Never taller than the screen it is on: the buttons stay reachable
    // and the (clipped) text cannot cover the work area.
    int content_h = ::MulDiv(y - CaptionHeight(), 96, static_cast<int>(dpi()));
    MONITORINFO monitor = {sizeof(monitor)};
    if (::GetMonitorInfoW(
            ::MonitorFromWindow(hwnd(), MONITOR_DEFAULTTONEAREST), &monitor)) {
      const int work_dip =
          ::MulDiv(monitor.rcWork.bottom - monitor.rcWork.top, 96,
                   static_cast<int>(dpi()));
      content_h = std::min(content_h, std::max(work_dip - 48, 120));
    }
    const SIZE outer = chrome().OuterSize(kWidth, content_h);
    ::SetWindowPos(hwnd(), nullptr, 0, 0, outer.cx, outer.cy,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT client = {};
    ::GetClientRect(hwnd(), &client);
    // A clipped body keeps the footer at the bottom.
    footer_top_ = std::min<int>(footer_top_,
                                client.bottom - Scaled(kFooterHeight));
    message_rc_.bottom = std::min<LONG>(message_rc_.bottom, footer_top_ - pad);
    const int top = footer_top_ + pad;
    const int gap = Scaled(kButtonGap);
    const int w = (content_w - gap) / 2;
    ::MoveWindow(switch_, pad, top, w, Scaled(kButtonHeight), TRUE);
    ::MoveWindow(later_, pad + w + gap, top, content_w - w - gap,
                 Scaled(kButtonHeight), TRUE);
    Invalidate();
  }

  void Switch() {
    AgentHost* host = host_;
    const std::string task_id = task_id_;
    const int64_t slot = slot_;
    Destroy();  // Before the watch: the swap must not fight the prompt.
    if (host) {
      host->RequestWatchAgentSpace(task_id, slot);
    }
  }

  std::string task_id_;
  std::wstring message_;
  int64_t slot_ = 0;
  RAW_PTR_EXCLUSION AgentHost* host_ = nullptr;
  HWND switch_ = nullptr;
  HWND later_ = nullptr;
  const std::wstring title_text_ = PhiStr("agent.handoffPrompt.title");
  RECT title_ = {};
  RECT message_rc_ = {};
  int footer_top_ = 0;
  HBRUSH card_brush_ = nullptr;
  HBRUSH ground_brush_ = nullptr;
};

Prompt* Prompt::instance = nullptr;

}  // namespace

// static
void PhiAgentHandoffPrompt::Show(PhiShellWindow* anchor,
                                 const std::string& task_id,
                                 const std::string& message,
                                 AgentHost* host) {
  if (Prompt::instance) {
    Prompt::instance->Destroy();  // A newer request replaces the old one.
    Prompt::instance = nullptr;
  }
  HWND anchor_hwnd = anchor ? anchor->shell_hwnd() : nullptr;
  auto* prompt = new Prompt(task_id, message,
                            anchor ? anchor->slot().value : 0, host);
  prompt->DeleteWhenDestroyed();
  Prompt::instance = prompt;
  if (!prompt->Open(anchor_hwnd)) {
    Prompt::instance = nullptr;
    delete prompt;
  }
}

// static
void PhiAgentHandoffPrompt::DismissFor(const std::string& task_id) {
  if (Prompt::instance && Prompt::instance->task_id() == task_id) {
    Prompt::instance->Destroy();
    Prompt::instance = nullptr;
  }
}

}  // namespace phi_client
