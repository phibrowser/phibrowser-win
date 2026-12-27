// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_CAPTION_BAND_H_
#define PHIBROWSER_WIN_CLIENT_PHI_CAPTION_BAND_H_

#include <cstdint>
#include <vector>
#include <windows.h>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_shell_layout.h"
#include "client/phi_theme.h"

// The shell window's CAPTION BAND (docs/architecture-review.md §3.5, lane 1
// cluster C; docs/windows-native-ui.md §10 P1): the row that replaced the
// OS caption. It owns
//
//   * the custom frame itself: WM_NCCALCSIZE, WM_NCHITTEST and the
//     WM_NC*BUTTON* / WM_NCMOUSE* family,
//   * which caption button is hot and which is pressed, and their paint.
//
// The menu bar that used to live here is gone: the app menu (⋯,
// phi_app_menu.h) is the shell's own control. The shell forwards messages
// here and asks the band to paint its rect; it keeps the window, the fonts,
// the palette and the layout, which the band reads back through
// `PhiCaptionShell`. There is no `friend` in either direction.

namespace phi_client {

// The band's geometry for one turn, taken from the shell's Layout.
struct PhiCaptionRects {
  PhiLayoutMode mode = PhiLayoutMode::kBalanced;
  RECT title_bar{};
  RECT caption_min{}, caption_max{}, caption_close{};
  // The hairline closing the band's trailing cluster.
  RECT band_divider{};
  // The band's own controls: they take their own clicks, so the drag space
  // must not swallow them.
  RECT back{}, forward{}, reload{}, search_tabs{}, app_menu{}, chat{};
  // The Update reminder pill, before search (empty without an update).
  RECT update{};
  // The vertical layout's leading sidebar toggle.
  RECT sidebar_toggle{};
  // The rest of the address row (vertical layout, where the row IS the
  // band): the omnibox capsule with its in-field slots (Reader, Copy link, the site menu),
  // the agent chip, the pinned-extension strip and the puzzle button. Only
  // the drag gutter between the field and the cluster drags the window.
  RECT url_field{}, agent_chip{}, field_ext_strip{}, extensions{};
  // The sidebar's header row (vertical layout): the pips take their own
  // clicks there; the empty run drags the window.
  RECT spaces_strip{};
  // The page card, the sidebar column and the page margin around the card
  // (GitHub #13): the margin is the window's frame and drags it.
  RECT pane{};
  RECT sidebar{};
  // Where the hosted page itself goes: the pane less the Sidecar pane
  // beside it. Edge-to-edge Performance's drag notch centres on it.
  RECT page{};
  int page_margin = 0;
  // Performance with the Sidecar pane open (PHI-2307): the pane starts
  // below the drawer, so the drawer covers nothing and stays pulled out.
  bool drawer_pinned = false;
  // Comfortable drops its caption glyphs onto the tab strip's line.
  int tabs_top = 0;
  bool horizontal_tabs = false;
};

// What the band asks of the shell that owns it.
class PhiCaptionShell {
 public:
  virtual HWND CaptionShellWindow() const = 0;
  virtual int CaptionScaled(int design_units) const = 0;
  virtual UINT CaptionDpi() const = 0;
  // The icon face at the OS caption size, for the three caption glyphs.
  virtual HFONT CaptionGlyphFont() const = 0;
  virtual PhiPalette CaptionPalette() const = 0;
  virtual PhiCaptionRects CaptionRects() = 0;
  // Comfortable's band IS the tab strip: everything the strip drew there
  // takes its own clicks, and only the bare run past it drags the window.
  virtual bool CaptionStripTakesPoint(POINT client_pt) = 0;
  // The pointer entered the band: nothing the sidebar was washing is under
  // it any more.
  virtual void CaptionClearShellHover() = 0;
  // The shell covers its monitor (SetShellFullscreen): every pixel is
  // client, borders included.
  virtual bool CaptionShellFullscreen() const = 0;
  // The sidebar stands on the OS backdrop (acrylic / Mica, "Sidebar
  // transparency" above 0): Performance's drawer takes the same material.
  virtual bool CaptionBackdrop() const = 0;

 protected:
  // The shell owns the band, never the reverse.
  ~PhiCaptionShell() = default;
};

class PhiCaptionBand {
 public:
  explicit PhiCaptionBand(PhiCaptionShell* shell);
  ~PhiCaptionBand();

  PhiCaptionBand(const PhiCaptionBand&) = delete;
  PhiCaptionBand& operator=(const PhiCaptionBand&) = delete;

  void Install(HWND shell_hwnd);
  // Performance's window-button drawer: a shaped child above the page at the
  // window's top-right corner, closed to its lip until the pointer reaches
  // it (PHI-2238). Placed, shown or hidden to match the layout. The drag
  // notch (below) goes with it.
  void SyncIsland();

  // Edge-to-edge Performance's window drag notch (the Mac's
  // WindowDragNotchView, PHI-2240): with no page margin and the page
  // reaching the window's top, nothing there is the window's to drag. A
  // small tab slides down at the page's top centre while the pointer rests
  // on the page's top edge; pressing it drags the window (Aero Snap and
  // all), a double-click maximizes or restores.
  bool NotchInUse() const { return notch_in_use_; }
  // The notch is shown and `screen_pt` is on it, or a press on it is
  // running the move loop: a click there is no click on the page (Peek
  // stays open).
  bool IsWindowDragHandle(POINT screen_pt) const;
  // A split pane at the page's top under the whole notch: its move grip
  // would sit where the notch comes down (the Mac's hidesTopMoveHandle).
  bool NotchCovers(const RECT& client_rect) const;

  // Paints the band's own contents over the ground the shell already laid:
  // the trailing hairline and the three caption buttons — those only when
  // `with_buttons`.
  void Paint(HDC dc, bool with_buttons = true);
  // The three caption buttons alone (their hot fill and glyphs, no ground):
  // the comfortable Space slide paints them last, standing still over the
  // chrome sliding under them.
  void PaintButtons(HDC dc);
  void SetActive(bool active);

  // What a CLIENT point in the band hits: HTCLOSE / HTMAXBUTTON /
  // HTMINBUTTON, HTCLIENT over a control, HTCAPTION anywhere else in the
  // band, 0 below it.
  int HitTest(POINT client_pt);

  // --- The custom frame ----------------------------------------------------
  // Each returns true when it handled the message (`result` then carries the
  // return value where one is needed).
  bool OnNcCalcSize(HWND hwnd, WPARAM wparam, LPARAM lparam, LRESULT* result);
  bool OnNcHitTest(HWND hwnd, LPARAM lparam, LRESULT* result);
  // A press on a caption button CAPTURES the mouse until the release, so
  // the release lands here wherever it happens (OnLButtonUp, a client
  // message under capture) and a press that never sees its release cannot
  // stay armed: losing the capture (WM_CAPTURECHANGED, WM_CANCELMODE)
  // disarms it, as does any other non-client press.
  bool OnNcLButtonDown(WPARAM hit);
  // Minimize and close hit-test as client area (HTMINBUTTON / HTCLOSE would
  // bring up the system's own tooltip), so their press arrives as a client
  // one. True when it landed on one of them.
  bool OnLButtonDown(POINT client_pt);
  bool OnNcLButtonUp(HWND hwnd, WPARAM hit);
  // True when the release belonged to a caption press (the shell then
  // handles nothing else for it).
  bool OnLButtonUp(POINT client_pt);
  void OnCaptureLost();
  // The non-client move: the caption buttons' hover (most of the band
  // hit-tests as HTCAPTION, so the pointer crossing it never arrives as
  // WM_MOUSEMOVE).
  void OnNcMouseMove(WPARAM hit, POINT client_pt);
  void OnNcMouseLeave();
  // The client-area mirrors of the two above.
  void OnMouseMove(POINT client_pt);
  void OnMouseLeave();

 private:
  static LRESULT CALLBACK IslandProc(HWND, UINT, WPARAM, LPARAM);
  RECT DrawerRect();
  void PlaceIsland(bool show);
  // `only_if_changed`: skip the redraw when nothing the layer shows has
  // changed since it was last drawn (SyncIsland, which runs on every paint,
  // move and resize step).
  void PaintIsland(bool only_if_changed = false);
  void SetDrawerOpen(bool open);
  void StepDrawer();
  void ScheduleDrawerClose();
  bool PointerOnIsland() const;
  POINT IslandToShell(HWND island, LPARAM lp) const;
  HWND island_ = nullptr;
  bool drawer_open_ = false;
  // Held out while PhiCaptionRects::drawer_pinned (PHI-2307).
  bool drawer_pinned_ = false;
  // The drag notch.
  static LRESULT CALLBACK NotchProc(HWND, UINT, WPARAM, LPARAM);
  void SyncNotch();
  void PaintNotch();
  void PlaceNotch();
  void SetNotchShown(bool shown, bool animated);
  void NotchTick();
  void StepNotch();
  void PressNotch(POINT screen_pt);
  HWND notch_ = nullptr;
  bool notch_in_use_ = false;
  bool notch_shown_ = false;
  bool notch_pressing_ = false;
  RECT notch_area_{};     // The page's top edge (client), its full width.
  double notch_t_ = 0.0;  // 0 up out of view .. 1 all the way down.
  double notch_from_ = 0.0;
  ULONGLONG notch_slide_start_ = 0;
  ULONGLONG notch_hover_since_ = 0;
  ULONGLONG notch_leave_since_ = 0;
  ULONGLONG notch_last_press_ = 0;
  POINT notch_last_press_pt_{};
  double drawer_t_ = 0.0;  // 0 closed (the lip only) .. 1 pulled out.
  // What the island's layer was last drawn from (PaintIsland).
  std::vector<int64_t> island_key_;
  double slide_from_ = 0.0;
  ULONGLONG slide_start_ = 0;
  void SetCaptionHot(int code);
  void SetCaptionPressed(int code);
  void InvalidateBand();

  RAW_PTR_EXCLUSION PhiCaptionShell* const shell_;  // Owns this.
  HWND shell_hwnd_ = nullptr;
  // Which caption button is hot / pressed (an HT* code, 0 = none). Purely
  // visual except `pressed_caption_`, which arms the button-up action.
  int hot_caption_ = 0;
  int pressed_caption_ = 0;
  bool active_ = true;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_CAPTION_BAND_H_
