// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_LIVING_DOWNLOADS_H_
#define PHIBROWSER_WIN_CLIENT_PHI_LIVING_DOWNLOADS_H_

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_downloads_model.h"
#include "client/phi_theme.h"

namespace phi_framework {
class PhiFramework;
}

namespace phi_client {

class PhiLivingDownloadCard;

// The Mac's LivingDownloadsManager + LivingDownloadsListView
// (phibrowser-mac Sources/UserInterface/Downloads/LivingDownloadsListView.swift,
// shown by OverlayToastContainer's livingDownloadsArea): every download
// that STARTS while a window is open gets a 320-dip card in that window's
// bottom-trailing corner, 16 dip in from the page's edges, newest at the
// bottom, 8 dip apart. The card shows the file's icon, its name and "From
// <host>" (or the safety warning), and per state:
//   * running: a progress ring around a ✕ that cancels it;
//   * complete: Copy Link, Show in folder, Dismiss; a double-click on the
//     card opens the file;
//   * interrupted: Retry, Dismiss; cancelled: Dismiss;
//   * a Safe Browsing warning: Keep, Discard; blocked: Discard; scanning:
//     Cancel.
// A card goes 3 s after its download ends (complete, cancelled or
// interrupted) with a normal safety state; hovering it holds it, and
// leaving starts the 3 s again. A download with a warning stays until the
// user decides. This is how the user learns a download FINISHED: before
// it, Windows had only the Downloads button's one-second start cue and its
// progress bar, which disappears at the end (PHI-2487).
//
// The framework has no download event; the shell feeds this the list its
// Downloads button already polls (PhiShellWindow::DownloadWatchTick). A
// download "starts" when its id is above the highest one seen for the
// source, the rule PhiDownloadIndicator uses for its cue, so the downloads
// already in history when a window opens or switches profile show no card
// (the Mac's isNewlyCreate). UI thread only.
//
// WHICH WINDOWS. Every browser window of the download's profile, incognito
// apart, as on the Mac: PhiChromiumCoordinator.downloadEventOccurred hands
// each event to the DownloadsManager of every window whose profileId and
// isIncognito match ("Downloads are profile-scoped, so every open window
// needs the update"), and each window's BrowserState.livingDownloadsManager
// adds the card, shown by that window's OverlayToastContainer (Kiosk and
// Peek panels, isPanel, show none). Here each shell polls its own browser's
// profile (ListDownloadsJson lists that profile's DownloadManager, and an
// incognito window's is its own). A minimized window polls nothing; when it
// comes back it catches up from the end times, so it shows only the cards
// the Mac's window would still hold.
//
// MATERIAL. The Mac's card is glass (macOS 26) or HUD vibrancy, a blur of
// the page under it; here the acrylic accent under a tint at the
// backdrop's alpha, solid when transparency is off or Phi is in the
// background (PhiLivingDownloadCard::SetGlass, WantsGlass).
class PhiLivingDownloads {
 public:
  // The Mac's autoDismissDuration (release builds).
  static constexpr int kDismissMs = 3000;
  static constexpr UINT kTickMs = 200;
  // Card metrics, DIP (LivingDownloadsListView / LivingDownloadItemView).
  static constexpr int kCardWidth = 320;
  static constexpr int kSpacing = 8;
  static constexpr int kEdgeInset = 16;

  using PaletteProvider = std::function<PhiPalette()>;
  // The page's rect in SCREEN coordinates: the cards sit in its
  // bottom-trailing corner. Empty when the window shows no page.
  using ContentProvider = std::function<RECT()>;

  PhiLivingDownloads(HWND owner,
                     phi_framework::PhiFramework* framework,
                     PaletteProvider palette,
                     ContentProvider content);
  ~PhiLivingDownloads();
  PhiLivingDownloads(const PhiLivingDownloads&) = delete;
  PhiLivingDownloads& operator=(const PhiLivingDownloads&) = delete;

  // A fresh list from `source` (the browser it was read from), newest
  // first. A new source re-seeds silently and keeps only the cards whose
  // download it also lists.
  void Update(int64_t source, const std::vector<PhiDownloadRow>& rows);
  // The owner moved, resized or changed layout: the stack follows.
  void Place();
  // The owner was minimized or hidden: the cards go with it; the next
  // Update shows them again.
  void HideAll();

  // True while a card is up: the shell keeps its quick poll so the ring
  // moves and the 3 s run on time.
  bool any() const { return !items_.empty(); }

  // For agentSpace.window.layout: one entry per card, top to bottom —
  // id, state, danger, name, hovered, dismissInMs (-1 when not
  // counting), hwnd, its screen rect, and its buttons in card-client
  // pixels (the rig clicks them through the card's hwnd).
  std::string StateJson() const;

 private:
  friend class PhiLivingDownloadCard;

  struct Item {
    PhiDownloadRow row;
    // GetTickCount64 time the card goes; 0 while it is not counting.
    ULONGLONG dismiss_at = 0;
    bool hovered = false;
    std::unique_ptr<PhiLivingDownloadCard> card;
  };

  // The card's doings. Each may remove the card: callers return at once.
  void Act(int id, const std::string& verb);
  void SetHovered(int id, bool hovered);
  void Remove(int id);

  // Starts or stops the 3 s for `item` from its state and hover.
  static void ArmDismiss(Item& item);
  // How long ago `row` ended, by its endTime (0 when unknown or running).
  static int EndedMsAgo(const PhiDownloadRow& row);
  void ExpireDue();
  // Runs ExpireDue every kTickMs while a card is up (a thread timer: the
  // shell's own wndproc stays out of it).
  void ArmTick();
  static void CALLBACK TickProc(HWND, UINT, UINT_PTR id, DWORD);
  void Present();
  PhiPalette Palette() const;
  // The cards are glass: the acrylic accent exists, Windows' transparency
  // effects are on, no high contrast, Appearance ▸ "Sidebar transparency"
  // above 0 % and Phi in the foreground. Otherwise they are solid.
  static bool WantsGlass();

  HWND owner_;
  // Not rewritten to raw_ptr: the shell that owns this lives strictly
  // inside the framework's lifetime.
  RAW_PTR_EXCLUSION phi_framework::PhiFramework* framework_;
  PaletteProvider palette_;
  ContentProvider content_;
  int64_t source_ = 0;
  bool seeded_ = false;
  int max_id_ = -1;
  std::vector<Item> items_;  // Oldest first: the top card.
  bool hidden_ = false;
  // True inside a card's own click: the card must outlive the call, so
  // removals are deferred to the next tick.
  bool in_card_call_ = false;
  // Cards removed during their own call, hidden and freed on the next tick.
  std::vector<std::unique_ptr<PhiLivingDownloadCard>> graveyard_;
  UINT_PTR tick_ = 0;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_LIVING_DOWNLOADS_H_
