// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_TOAST_H_
#define PHIBROWSER_WIN_CLIENT_PHI_TOAST_H_

#include <windows.h>

#include <functional>
#include <string>

#include "client/phi_theme.h"

namespace phi_client {

// Tells a screen reader `text` without moving its focus (a page changed, a
// toast appeared). Silent with no reader listening or on an older system.
void PhiAnnounceToScreenReaders(HWND hwnd, const std::wstring& text);

// The Mac OverlayToastCenter: a transient top-center text toast over
// `owner`. One toast at a time — a new one replaces the current (the Mac
// queues; replacement is the simpler v1). Click-through, non-activating,
// auto-dismisses after `duration_ms` with a short fade.
void PhiShowToast(HWND owner,
                  const PhiPalette& palette,
                  const std::wstring& title,
                  const std::wstring& message = std::wstring(),
                  int duration_ms = 3000);

// The same toast with one action button at its trailing edge (the Mac's
// OverlayToastAction: Folio's Undo and Add Note). Such a toast takes clicks
// — only the button does anything — and still never takes focus. A click
// on the button runs `action` once and dismisses the toast.
void PhiShowToastWithAction(HWND owner,
                            const PhiPalette& palette,
                            const std::wstring& title,
                            const std::wstring& message,
                            int duration_ms,
                            const std::wstring& action_label,
                            std::function<void()> action);

// Takes down the transient toast now showing over `owner`, if any (the
// browser fullscreen exit hint, which ends with the fullscreen). A toast
// over another window is left alone.
void PhiDismissToast(HWND owner);
// Whether a transient toast is up over `owner`.
bool PhiToastShownOver(HWND owner);

// Follow a browser layout change while a transient toast is visible.
void PhiRepositionToastForLayout(HWND owner);

// The Mac's whole-toast action (OverlayToastAction usesWholeToast, 1f585bac)
// at the top-trailing slot: the toast itself is ONE button named `title` —
// a click anywhere on it runs `action` once and dismisses it. It still
// never takes focus.
void PhiShowClickableToast(HWND owner,
                           const PhiPalette& palette,
                           const std::wstring& title,
                           int duration_ms,
                           std::function<void()> action);

// A toast that stays until one of its buttons is clicked or
// PhiDismissStickyToast takes it down (PHI-2501's restore offer): over the
// owner's bottom edge, with `action_label` at the trailing edge and
// `secondary_label` before it. A click runs that button's callback once and
// dismisses the toast. One sticky toast at a time; transient toasts neither
// replace it nor are replaced by it. It goes when its owner closes.
void PhiShowStickyToast(HWND owner,
                        const PhiPalette& palette,
                        const std::wstring& title,
                        const std::wstring& message,
                        const std::wstring& action_label,
                        std::function<void()> action,
                        const std::wstring& secondary_label,
                        std::function<void()> secondary);
void PhiDismissStickyToast();
bool PhiStickyToastShown();

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_TOAST_H_
