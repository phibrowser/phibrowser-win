// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_CARD_H_
#define PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_CARD_H_

#include <windows.h>
#include <stdint.h>

#include <string>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_site_preview_store.h"

namespace phi_client {

struct PhiPalette;

// A hovered pinned tab or bookmark whose saved URL a site previews.
struct PhiSitePreviewTarget {
  PhiSitePreviewStore::Key key;  // Profile and SAVED url.
  bool pinned = false;           // A pinned tab, else a sidebar bookmark.
  std::string guid;              // The store row.
  int64_t window_id = 0;         // The hovered window's browser.
  RECT anchor = {};              // The row, in screen coordinates.
  // Pinned grid cells and the Comfortable strip hang the card under the
  // cell (the Mac's .belowAttached); sidebar rows beside it (.rightTop-
  // Attached), as the snapshot card does.
  bool below = false;
  bool operator==(const PhiSitePreviewTarget& other) const {
    return key == other.key && pinned == other.pinned && guid == other.guid;
  }
};

// What the card asks of the window it hangs off. The shell implements it.
class PhiSitePreviewHost {
 public:
  virtual HWND SitePreviewOwner() const = 0;
  virtual PhiPalette SitePreviewPalette() const = 0;
  // Where the target's row is on screen now; false when it is gone, scrolled
  // out or the window is hidden (the card then closes).
  virtual bool SitePreviewAnchor(const PhiSitePreviewTarget& target,
                                 RECT* screen) const = 0;
  // A row of the card was clicked: open `url` in the hovered pinned tab or
  // bookmark (an open tab navigates in place, otherwise the pin or bookmark
  // opens at that URL — the Mac's openOrFocusPinnedTab(_:url:) and
  // openBookmark(_:pageURL:)).
  virtual void SitePreviewOpen(const PhiSitePreviewTarget& target,
                               const std::string& url) = 0;
  // The card opened or closed: the row keeps its hover wash while it is up.
  virtual void SitePreviewPresentationChanged() = 0;

 protected:
  ~PhiSitePreviewHost() = default;
};

// The Mac's site preview hover card (SitePreviewView in TabPreviewView, Mac
// 5e2a2089 and its follow-ups): hovering a pinned tab or bookmark of Gmail,
// Notion, Linear or Google Calendar shows that site's items in place of the
// snapshot card — unread mail, recently visited pages, open issues assigned
// to or created by the user, and a timeline of today's events — even when
// the item has no open tab. Rows are clickable and open in the hovered item.
//
// Unlike the snapshot card the panel takes clicks, but never the keyboard
// (the Mac's isInteractive tooltip panel, which never becomes key). It shows
// after the 0.5 s tab-preview delay, at once when a card is already up (the
// hand-off), stays up while the pointer is on the row, the card or the path
// between them, and closes 0.3 s after it leaves (the Mac's
// sitePreviewExitGrace).
class PhiSitePreviewCard {
 public:
  explicit PhiSitePreviewCard(PhiSitePreviewHost* host);
  ~PhiSitePreviewCard();
  PhiSitePreviewCard(const PhiSitePreviewCard&) = delete;
  PhiSitePreviewCard& operator=(const PhiSitePreviewCard&) = delete;

  // The pointer rests on `target`, or on nothing previewable (null).
  void SetHovering(const PhiSitePreviewTarget* target);
  // A press on the row or the chrome: down now, and no card for that row
  // until the pointer moves off it (the Mac's cancelForInteraction).
  void Cancel();
  void Close();
  // The store changed: the card on screen re-lays out with the new data.
  void Refresh();

  // A snapshot card just handed over: the next show skips the cold delay.
  void Warm() { warm_until_ = ::GetTickCount64() + 300; }

  bool presented() const;
  const PhiSitePreviewTarget& target() const { return target_; }
  HWND window() const;
  // The card the pointer would get for `target` if it rested there: a
  // pending or shown card for the same row.
  bool Covers(const PhiSitePreviewTarget& target) const;

 private:
  class Card;
  friend class Card;

  static void CALLBACK ShowTimerProc(HWND, UINT, UINT_PTR id, DWORD);
  void StopShowTimer();
  void Present();
  void CardGone(Card* card);

  RAW_PTR_EXCLUSION PhiSitePreviewHost* const host_;
  PhiSitePreviewTarget pending_;
  bool has_pending_ = false;
  UINT_PTR show_timer_ = 0;
  PhiSitePreviewTarget target_;
  // The row a press cancelled: no card for it until the pointer leaves it.
  std::string suppressed_guid_;
  // A card closed this recently hands over without the cold delay.
  ULONGLONG warm_until_ = 0;
  // Self-owned (DeleteWhenDestroyed); cleared from its WM_NCDESTROY.
  RAW_PTR_EXCLUSION Card* card_ = nullptr;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_CARD_H_
