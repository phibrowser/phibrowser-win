// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARCHIVE_POPOVER_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARCHIVE_POPOVER_H_

#include <windows.h>

#include <string>

#include "client/phi_ids.h"
#include "client/phi_theme.h"

namespace phi_framework {
class PhiFramework;
}

namespace phi_client {

// Arc's archive box, opened from the sidebar bottom bar's Archive button: a
// panel above the anchor listing the archived tabs of the CURRENT Space
// (newest first, scrolling), each restored into that Space on click, over a
// "View Archive" footer that opens chrome://history/archived. One popover
// exists at a time; deactivation dismisses it, and clicking the button
// while it is open closes rather than reopens it.
class PhiArchivePopover {
 public:
  // Toggles the popover for `owner`. `anchor_screen` is the Archive
  // button's rect in screen coordinates; `browser` reads favicons;
  // `profile_id` and `space_id` scope the list to the current Space.
  static void Toggle(HWND owner,
                     const RECT& anchor_screen,
                     const PhiPalette& palette,
                     phi_framework::PhiFramework* framework,
                     BrowserId browser,
                     const std::string& profile_id,
                     const std::string& space_id);

  // Dismisses `owner`'s popover when the window's active Space is no
  // longer `space_id`, the one it lists and restores into.
  static void NoteActiveSpace(HWND owner, const std::string& space_id);
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_ARCHIVE_POPOVER_H_
