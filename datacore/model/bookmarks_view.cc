// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/bookmarks_view.h"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "datacore/codec/host_v1.h"
#include "datacore/model/owner.h"

namespace phi_datacore::model {

namespace {

BookmarkView ViewOf(const host_v1::BookmarkRow& row) {
  BookmarkView node;
  node.id = row.id;
  node.parent = row.parent.value_or(std::string());
  node.folder = row.folder;
  node.title = row.title;
  node.override_title = row.override_title;
  node.icon = row.icon;
  // A folder's url is a placeholder in the core.
  node.url = row.folder ? std::string() : row.url;
  if (row.secondary_url) {
    node.panes.push_back(
        {*row.secondary_url, row.secondary_title.value_or(std::string())});
    for (const host_v1::ExtraPaneRow& pane : row.extra_panes) {
      node.panes.push_back({pane.url, pane.title.value_or(std::string())});
    }
  }
  node.layout = row.layout.value_or(std::string());
  node.needs_metadata = row.needs_metadata;
  node.image_primary = row.image_primary;
  node.image_secondary = row.image_secondary;
  node.revision = row.revision;
  return node;
}

// One owner's rows in snapshot order.
struct OwnerRows {
  std::vector<std::string> roots;
  std::vector<BookmarkView> rows;
};

// |rows| as a depth-first pre-order from |rows.roots|, siblings in snapshot
// order, the roots left out and their children given the parent "". Rows
// not reached are counted in |*dropped|.
BookmarkTree Walk(const OwnerRows& rows, size_t* dropped) {
  BookmarkTree tree;
  tree.root = rows.roots.front();
  std::map<std::string, std::vector<size_t>> children;
  for (size_t i = 0; i < rows.rows.size(); ++i) {
    children[rows.rows[i].parent].push_back(i);
  }
  // An explicit stack (no recursion on a deep tree). Each parent's list is
  // taken once, so a cycle cannot repeat a row.
  std::vector<size_t> stack;
  const auto push_children = [&](const std::string& parent) {
    const auto found = children.find(parent);
    if (found == children.end()) {
      return;
    }
    stack.insert(stack.end(), found->second.rbegin(), found->second.rend());
    children.erase(found);
  };
  // The last root first, so that the first root's children come out first.
  for (size_t i = rows.roots.size(); i-- > 0;) {
    push_children(rows.roots[i]);
  }
  const std::set<std::string> roots(rows.roots.begin(), rows.roots.end());
  while (!stack.empty()) {
    const size_t index = stack.back();
    stack.pop_back();
    BookmarkView node = rows.rows[index];
    if (roots.count(node.parent) != 0) {
      node.parent.clear();
    }
    tree.nodes.push_back(std::move(node));
    push_children(rows.rows[index].id);
  }
  *dropped += rows.rows.size() - tree.nodes.size();
  return tree;
}

}  // namespace

const std::vector<BookmarkView>& BookmarksView::Of(
    const OwnerKey& owner) const {
  static const std::vector<BookmarkView>* const kNone =
      new std::vector<BookmarkView>();
  const auto found = trees.find(owner);
  return found == trees.end() ? *kNone : found->second.nodes;
}

const BookmarkView* BookmarksView::Find(const std::string& id,
                                        OwnerKey* owner) const {
  for (const auto& [key, tree] : trees) {
    for (const BookmarkView& node : tree.nodes) {
      if (node.id == id) {
        if (owner) {
          *owner = key;
        }
        return &node;
      }
    }
  }
  return nullptr;
}

BookmarksView FromSnapshot(const host_v1::BookmarksSnapshot& snapshot) {
  BookmarksView view;
  std::map<OwnerKey, OwnerRows> owners;
  for (const host_v1::BookmarkRow& row : snapshot.bookmarks) {
    std::optional<OwnerKey> owner =
        row.owner ? OwnerOf(*row.owner) : std::nullopt;
    if (!owner) {
      ++view.dropped;
      continue;
    }
    OwnerRows& rows = owners[*owner];
    if (!row.parent) {
      rows.roots.push_back(row.id);
    } else {
      rows.rows.push_back(ViewOf(row));
    }
  }
  for (const auto& [owner, rows] : owners) {
    if (rows.roots.empty()) {
      view.dropped += rows.rows.size();
      continue;
    }
    view.trees.emplace(owner, Walk(rows, &view.dropped));
  }
  return view;
}

}  // namespace phi_datacore::model
