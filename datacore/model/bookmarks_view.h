// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_BOOKMARKS_VIEW_H_
#define DATACORE_MODEL_BOOKMARKS_VIEW_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "datacore/codec/host_v1.h"
#include "datacore/model/owner.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// One pane after the first of a split bookmark.
struct PaneView {
  std::string url;
  std::string title;  // "" when the row stores none.

  bool operator==(const PaneView&) const = default;
};

// One bookmark or folder under an owner's root (phi_host.proto
// BookmarkRow). The root itself is not one of them.
struct BookmarkView {
  std::string id;
  // The folder it is in; "" for a child of the owner's root.
  std::string parent;
  bool folder = false;
  std::string title;
  // "" for a folder (the core keeps a placeholder there).
  std::string url;
  // The panes after the first: the secondary pane, then panes 3 and 4;
  // empty for a bookmark of one pane and for a folder.
  std::vector<PaneView> panes;
  std::string layout;
  bool needs_metadata = false;
  bool image_primary = false;
  bool image_secondary = false;
  int64_t revision = 0;
  std::string icon;
  std::optional<std::string> override_title; // Search-only legacy metadata.

  bool operator==(const BookmarkView&) const = default;
};

// One owner's tree.
struct BookmarkTree {
  std::string root;  // The root row's ID (the folder that use_root names).
  // Depth-first pre-order without the root: parents before their children,
  // siblings in the snapshot's order.
  std::vector<BookmarkView> nodes;

  bool operator==(const BookmarkTree&) const = default;
};

// The BOOKMARKS family: every owner's tree.
struct BookmarksView {
  std::map<OwnerKey, BookmarkTree> trees;
  // Rows left out: no owner, or not reachable from their owner's root (a
  // parent that is not in the snapshot).
  size_t dropped = 0;

  bool operator==(const BookmarksView&) const = default;

  // |owner|'s tree without its root; empty for an owner without a root.
  const std::vector<BookmarkView>& Of(const OwnerKey& owner) const;
  // The row |id| under any owner's root (the root itself is none), and its
  // owner in |*owner| when not null; null when no tree lists it.
  const BookmarkView* Find(const std::string& id, OwnerKey* owner) const;
};

BookmarksView FromSnapshot(const host_v1::BookmarksSnapshot& snapshot);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_BOOKMARKS_VIEW_H_
