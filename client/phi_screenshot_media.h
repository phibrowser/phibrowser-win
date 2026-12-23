// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_SCREENSHOT_MEDIA_H_
#define PHIBROWSER_WIN_CLIENT_PHI_SCREENSHOT_MEDIA_H_

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "client/phi_screenshot_model.h"

namespace phi_client {

// Library Media (the Mac's ScreenshotMediaStore, 7af43c4a and the commits
// after it): every page screenshot taken outside a private window is kept
// as an editable item and shown in the Library's Media section. An item is
// a folder in the user data directory:
//
//   Media\<id>\original.png    the capture as taken, never rewritten
//   Media\<id>\document.json   source page, crop and annotations
//   Media\<id>\flattened.png   the edited image at full resolution; absent
//                              while there are no edits
//   Media\<id>\thumbnail.png   the whole flattened image, at most 800 px
//
// The editor autosaves every change: document.json is written at once and
// the two renderings follow on a worker thread. Once edited, the original
// never leaves Phi: copying uses the flattened image, so a mosaic cannot be
// undone by whoever receives it. UI thread only, but for the rendering
// worker, which owns its own copies.
struct PhiMediaItem {
  std::string id;
  int64_t created_ms = 0;   // Unix ms.
  int64_t modified_ms = 0;
  std::string source_url;
  std::wstring title;
  bool area = false;        // Capture Area, else Capture Full Page.
  double dpr = 2;           // The capture's device pixel ratio.
  // original.png's size, and the kept region of it (the editor's image at
  // its last save; the whole original while uncropped).
  int orig_w = 0;
  int orig_h = 0;
  int crop_x = 0;
  int crop_y = 0;
  int crop_w = 0;
  int crop_h = 0;
  bool edited = false;      // A crop or an annotation: flattened.png exists.
  // True when `title` is empty and the source URL stands in for it.
  std::wstring DisplayTitle() const;
  // Matches the title and the source URL, as the Mac's search does.
  bool Matches(const std::wstring& query) const;
};

// What the editor reopens: the kept region and its objects.
struct PhiMediaEditable {
  PhiScreenshotImageRef image;
  std::vector<PhiAnnotation> annotations;
  int crop_x = 0;
  int crop_y = 0;
  double dpr = 2;
  std::wstring title;
};

class PhiScreenshotMedia {
 public:
  static PhiScreenshotMedia& Get();

  // The Media folder (`<user data dir>\Media`); nothing is read or written
  // until it is set.
  void SetRoot(const std::wstring& root);
  bool ready() const { return !root_.empty(); }

  // Reads the folders once. Items come newest first.
  void LoadIfNeeded();
  const std::vector<PhiMediaItem>& items() const { return items_; }
  const PhiMediaItem* Find(const std::string& id) const;
  // Items matching `query` (all of them when it is blank).
  std::vector<const PhiMediaItem*> Matching(const std::wstring& query) const;

  // Records a capture (the PNG as taken, corners rounded for an area
  // capture) and starts its thumbnail. Empty id when it could not be
  // written.
  std::string Add(const std::string& png,
                  const std::string& source_url,
                  const std::wstring& title,
                  bool area,
                  double dpr);

  // The editor's autosave: writes document.json now, the renderings soon.
  void Save(const std::string& id, const PhiScreenshotDocument::State& state);
  void Delete(const std::string& id);

  // The original with the saved crop applied and the saved objects; false
  // when the files cannot be read.
  bool LoadEditable(const std::string& id, PhiMediaEditable* out);

  // The thumbnail's pixels (decoded from thumbnail.png), or null while it
  // is not written yet. `*revision` names the rendering, so a caller's
  // cache knows when it changed.
  PhiScreenshotImageRef Thumbnail(const std::string& id, int* revision);
  // The image a copy shares: the flattened one when edited, else the
  // original.
  PhiScreenshotImageRef ShareImage(const std::string& id, std::string* png);

  // Bumped whenever a worker finished a rendering: a view polls it.
  uint64_t change_count() const;

 private:
  PhiScreenshotMedia() = default;
  PhiScreenshotMedia(const PhiScreenshotMedia&) = delete;
  PhiScreenshotMedia& operator=(const PhiScreenshotMedia&) = delete;

  std::wstring FolderOf(const std::string& id) const;
  bool WriteDocument(const PhiMediaItem& item,
                     const std::vector<PhiAnnotation>& annotations);

  std::wstring root_;
  bool loaded_ = false;
  std::vector<PhiMediaItem> items_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_SCREENSHOT_MEDIA_H_
