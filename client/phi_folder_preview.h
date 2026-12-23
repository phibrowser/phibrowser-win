// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_FOLDER_PREVIEW_H_
#define PHIBROWSER_WIN_CLIENT_PHI_FOLDER_PREVIEW_H_

#include <windows.h>

#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"

namespace phi_client {

struct PhiPalette;
struct PhiStoredRowView;

// The collapsed sidebar row a preview lists (the Mac's
// BookmarkFolderPreviewSource): a bookmark folder, or the Space bookmark root
// with every bookmark of the Space.
struct PhiFolderPreviewSource {
  bool space_root = false;
  std::string guid;  // The folder's guid; empty for the Space root.
  std::wstring title;
  bool operator==(const PhiFolderPreviewSource& other) const {
    return space_root == other.space_root && guid == other.guid;
  }
};

// What the preview asks of the window it hangs off. The shell implements it.
class PhiFolderPreviewHost {
 public:
  // The window the preview is owned by (the shell).
  virtual HWND FolderPreviewOwner() const = 0;
  virtual PhiPalette FolderPreviewPalette() const = 0;
  // One level of the source's tree: a folder's children, or the Space's
  // top-level bookmarks for an empty `parent_guid`.
  virtual std::vector<PhiStoredRowView> FolderPreviewChildren(
      const std::string& parent_guid) const = 0;
  // Where the source's row is on screen now: its visible pill, in screen
  // coordinates. False when the row is gone, scrolled out, expanded or no
  // longer on screen (the preview then closes).
  virtual bool FolderPreviewAnchor(const PhiFolderPreviewSource& source,
                                   RECT* screen) const = 0;
  // Whether a preview may open now: the window is in front, no text field
  // of it is being typed in, no menu, popover or drag is up.
  virtual bool FolderPreviewAllowed() const = 0;
  // A browser shortcut to route out of the explicitly focused filter, or 0.
  virtual UINT FolderPreviewShortcut(UINT vk) const = 0;
  // A page row was chosen: open the bookmark as its sidebar row would.
  virtual void FolderPreviewOpen(const PhiStoredRowView& row) = 0;
  // The preview opened or closed: the source row keeps its hover wash
  // while it is up.
  virtual void FolderPreviewPresentationChanged() = 0;
  // A page's favicon from the history cache, for a row whose bookmark
  // stores none. False on a miss (a later ask may hit).
  virtual bool FolderPreviewFavicon(const std::string& url,
                                    std::vector<unsigned char>* bgra,
                                    int* width,
                                    int* height) = 0;

 protected:
  ~PhiFolderPreviewHost() = default;
};

// The Mac's sidebar folder preview (BookmarkFolderPreview, Mac ca07af8f and
// bde0d73c): resting 0.4 s on a collapsed bookmark folder or the collapsed
// Space root opens a 280-DIP panel beside the row, with a search field and
// every page inside (subfolders flattened, split panes one row each) with
// when each was last opened. Typing filters by title and address; Up/Down
// move the highlight, Enter or a click opens the bookmark, Escape closes.
// The panel closes 0.3 s after the pointer leaves the row, the panel and
// the gap between them, unless a query is typed or a button is held; a
// click elsewhere, the row expanding or the window going away close it too.
//
// Hover leaves keyboard focus alone; clicking the search field focuses it.
// A floating sidebar it was opened from stays out while the preview is up.
class PhiFolderPreview {
 public:
  explicit PhiFolderPreview(PhiFolderPreviewHost* host);
  ~PhiFolderPreview();
  PhiFolderPreview(const PhiFolderPreview&) = delete;
  PhiFolderPreview& operator=(const PhiFolderPreview&) = delete;

  // The pointer's hover moved: `source` is the collapsed row it now rests
  // on, or null. A new row arms the 0.4 s show delay; leaving cancels it.
  // An open preview is left to its own pointer tracking.
  void SetHovering(const PhiFolderPreviewSource* source);
  // A press on the chrome: the pending show is dropped and an open
  // preview closes. It stays down until the pointer rests on a row again.
  void Cancel();
  void Close();

  bool presented() const;
  // The row an open preview belongs to.
  const PhiFolderPreviewSource& source() const { return source_; }
  // The panel's window while it is up, else null.
  HWND window() const;

 private:
  class Panel;
  friend class Panel;

  static void CALLBACK ShowTimerProc(HWND, UINT, UINT_PTR id, DWORD);
  void StopShowTimer();
  void Present();
  void PanelGone(Panel* panel);

  // The shell owns both the host and this preview.
  RAW_PTR_EXCLUSION PhiFolderPreviewHost* const host_;
  PhiFolderPreviewSource pending_;
  bool has_pending_ = false;
  UINT_PTR show_timer_ = 0;
  PhiFolderPreviewSource source_;
  // Self-owned (DeleteWhenDestroyed); cleared from its WM_NCDESTROY.
  RAW_PTR_EXCLUSION Panel* panel_ = nullptr;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_FOLDER_PREVIEW_H_
