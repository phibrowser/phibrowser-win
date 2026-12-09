// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_FLOATING_OMNIBOX_H_
#define PHIBROWSER_WIN_CLIENT_PHI_FLOATING_OMNIBOX_H_

#include <windows.h>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_popover.h"

namespace phi_client {

class PhiOmniboxSession;

// The Mac's omnibox card (OmniBoxContainerViewController). Centred over the
// page (toggleOmniBox(fromAddressBar: false)): under "New tab behavior =
// Omnibox" Ctrl+T, the New Tab rows and an empty window open it instead of
// a new-tab page, and the tab is born when it commits; a collapsed
// Performance sidebar's Ctrl+L opens it for the current page. Anchored to
// the sidebar address bar (fromAddressBar: true with SideAddressBar as the
// address view): a press on that bar, or Ctrl+L while it is on show, pops
// the address out over the page (GitHub #32).
//
// A popover — owned, activating, DWM-rounded and shadowed — holding its own
// EDIT, which joins the address field's PhiOmniboxSession (AttachField):
// the query, inline completion, the arrows, Enter, the keyword chip and the
// suggestion list (flush under the card, as under the new-tab page's box)
// are all the session's. The card only lays out and paints the box.
// Self-deleting; the session holds a raw pointer it clears in
// PhiOmniboxSession::OnFloatingDestroyed.
class PhiFloatingOmnibox : public PhiPopover {
 public:
  // Opens the card and focuses its field. Centred over `content` (screen
  // pixels: the page area beside the sidebar) — or, given `anchor` (the
  // sidebar address bar's capsule) and `window` (the shell's client area,
  // both in screen pixels), laid over the capsule and growing out over the
  // page (the Mac's calculateFrameRelativeToAddressView). Null when the
  // window could not be created.
  static PhiFloatingOmnibox* Open(PhiOmniboxSession* session,
                                  HWND owner,
                                  const RECT& content,
                                  const RECT* anchor = nullptr,
                                  const RECT* window = nullptr);

  PhiFloatingOmnibox(const PhiFloatingOmnibox&) = delete;
  PhiFloatingOmnibox& operator=(const PhiFloatingOmnibox&) = delete;

  HWND field() const { return field_; }
  // Gone at once (a commit lands within the popover's opening grace, when
  // losing the activation would not dismiss it yet).
  void Close();
  // The chip or the hint came or went: re-seat the EDIT and repaint.
  void Relayout();
  // Where the session paints the chip and the hint: the text's span
  // without either, in client pixels.
  RECT TextArea() const;

 protected:
  void Paint(HDC dc, const RECT& dirty) override;
  void OnSize(int width, int height) override;
  void OnDpiChanged(UINT old_dpi) override;
  void OnDismiss() override;
  void OnNcDestroy() override;
  LRESULT OnMessage(UINT message,
                    WPARAM wparam,
                    LPARAM lparam,
                    bool* handled) override;

 private:
  explicit PhiFloatingOmnibox(PhiOmniboxSession* session);
  ~PhiFloatingOmnibox() override;

  bool Create(HWND owner,
              const RECT& content,
              const RECT* anchor,
              const RECT* window);
  HFONT FieldFont();

  RAW_PTR_EXCLUSION PhiOmniboxSession* session_;
  HWND field_ = nullptr;
  HBRUSH brush_ = nullptr;
  COLORREF brush_color_ = CLR_INVALID;
  bool closing_ = false;  // Close() ran: hidden, WM_CLOSE on its way.
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_FLOATING_OMNIBOX_H_
