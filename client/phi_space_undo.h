// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_SPACE_UNDO_H_
#define PHIBROWSER_WIN_CLIENT_PHI_SPACE_UNDO_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "chrome/browser/phinomenon/phi_framework/phi_window_snapshot.h"
#include "client/phi_app_model.h"
#include "client/phi_ids.h"
#include "client/phi_tab_store.h"

// Undo and Redo of tab, pin, bookmark and group gestures, one history per
// window across the Spaces it shows: the Windows port of the Mac's Space
// Undo (phibrowser-mac docs/space-undo.md, `6d0f48c1`, `cc6bc6f5`,
// `4beb6472`, `280b18cf`).
//
// The Mac records one command object per gesture kind. Here a gesture is
// recorded as what it changed: the stored rows (pins, bookmarks, folders)
// of the Spaces it touched and the tab strips of their browsers are read
// before and after it, and the entry keeps only the rows and tabs that
// differ. Undo drives those rows and tabs back to the "before" side, Redo to
// the "after" side, with one engine (PhiCoordinator::ApplyUndoDelta). A
// multi-selection's batch is one gesture, so it is one entry (PHI-2360).
// Tab closes are the exception: Chromium confirms them later (a page's
// beforeunload can refuse), so they stay on the Clear All Tabs batch
// (PhiClearTabsHistory) and the window's history holds a reference to it.

namespace phi_client {

struct PhiUndoTab {
  int id = 0;
  std::string tag;
  std::string group_id;
  std::string split_id;
  std::string url;
  std::string title;
};

struct PhiUndoStrip {
  std::vector<PhiUndoTab> tabs;  // Strip order.
  std::vector<phi_framework::GroupSnapshot> groups;
};

// What a gesture may change, read at one moment.
struct PhiUndoState {
  std::map<std::string, PhiRow> rows;  // By guid, favicons in base64.
  std::map<int64_t, PhiUndoStrip> strips;  // By browser (Space window id).
};

// What a gesture changed: each side holds the changed items as they were
// before / after it. A row absent on a side did not exist then.
struct PhiUndoDelta {
  std::map<std::string, std::optional<PhiRow>> rows_before;
  std::map<std::string, std::optional<PhiRow>> rows_after;
  // Each stored parent whose child order changed ("b|<space>|<folder>" for
  // bookmarks, "" = the root; "p|<profile>|<space>" for pins): its guids in
  // order on each side.
  std::map<std::string, std::vector<std::string>> order_before;
  std::map<std::string, std::vector<std::string>> order_after;
  // Every browser with a changed tab or group: the whole strip on each side
  // (an absent browser has an empty strip), for the order.
  std::map<int64_t, PhiUndoStrip> strips_before;
  std::map<int64_t, PhiUndoStrip> strips_after;
  // The tabs the gesture opened, closed, moved between windows, reordered
  // (outside the longest common order), regrouped or rebound.
  std::set<int> tabs;
  // The groups whose title or colour changed.
  std::set<std::string> groups;
  // Tabs a Move to Space sent to a Space with no open window: they left
  // every strip read, and the target opens them later by URL. Their Space,
  // by tab id, so Undo can find them there and Redo send them again.
  std::map<int, std::string> sent_to_space;

  bool empty() const {
    return rows_before.empty() && rows_after.empty() && order_before.empty() &&
           order_after.empty() && tabs.empty() && groups.empty();
  }
  // What the changed rows were, for an action name.
  int RowsAdded() const;
  int RowsRemoved() const;
};

// The stored parent key of a row, as PhiUndoDelta's order maps spell it.
std::string PhiUndoParentKey(const PhiRow& row);

PhiUndoDelta PhiDiffUndoState(const PhiUndoState& before,
                              const PhiUndoState& after);

// Undo and Redo recreate tabs, rows and groups under new ids; older entries
// still name the old ones. Each map follows its chain to the newest id.
struct PhiUndoIds {
  std::map<std::string, std::string> rows;
  std::map<int, int> tabs;
  std::map<std::string, std::string> groups;

  std::string Row(const std::string& guid) const;
  int Tab(int id) const;
  std::string Group(const std::string& id) const;
  // `old` (and every id its chain passes) now means `now`.
  void AliasRow(const std::string& old, const std::string& now);
  void AliasTab(int old, int now);
  void AliasGroup(const std::string& old, const std::string& now);
  // A tag ("<guid>", "<guid>#b" …) with its guid resolved.
  std::string Tag(const std::string& tag) const;
};

// One step of a window's history.
struct PhiUndoEntry {
  // Core operations complete only after a durable receipt and fresh view.
  // False means no submission; callback false keeps the entry for inspection
  // or retry. These inverses never run ApplyUndoDelta's legacy writers.
  std::function<bool(bool,std::function<void(bool)>)> core_replay;
  std::string action;    // A spaceUndo.action.* (or tabs.clearAll.title) key.
  std::string space_id;  // The Space it belongs to.
  int64_t browser = 0;   // That Space's browser when it was recorded.
  // Non-zero: a tab close on clear_tabs_[browser], whose batch this names.
  uint64_t close_serial = 0;
  // A close requested by Undo or Redo that Chromium has yet to confirm.
  uint64_t pending_close_serial = 0;
  PhiUndoDelta delta;
  // A Space deletion (the Mac's SpaceDeletionUndoCommand): the Space as it
  // was, its place in the list and its URL rules; delta.rows_before holds
  // its pins (Space pin scope) and bookmarks. Undo makes a NEW Space of it
  // (`restored_space`), which Redo deletes again.
  std::optional<model::Space> deleted_space;
  int deleted_index = -1;
  std::vector<model::UrlRule> deleted_rules;
  std::string restored_space;
  // Non-zero: an Open Tab step (Windows only, beyond the Mac, which records
  // no tab opening): the tab the user opened (Ctrl+T, a New Tab row or
  // button, the address field opening a new tab). Undo closes it as a close
  // batch (close_serial), which Redo restores in place. `settled_url` is the
  // page it settled on after opening; once it shows another one the user
  // has used it, and Undo drops the step rather than close it.
  int opened_tab = 0;
  std::string settled_url;
  struct CrossGroupSplit {
    TabId primary;
    TabId secondary;
    std::string layout;
    std::string split_id;
  };
  std::optional<CrossGroupSplit> cross_group_split;
};

// The Mac's WindowUndoHistory: linear undo and redo stacks of at most 50
// entries; a new gesture in any of the window's Spaces clears the redo
// stack.
struct PhiWindowUndo {
  static constexpr size_t kMaxSteps = 50;
  std::vector<PhiUndoEntry> undo;  // Oldest first.
  std::vector<PhiUndoEntry> redo;  // Oldest first; the next Redo is last.
  PhiUndoIds ids;

  // The gesture being recorded (nested gestures join the outermost).
  int depth = 0;
  std::string action;
  std::string space_id;
  std::set<std::string> spaces;
  std::set<int64_t> browsers;
  PhiUndoState before;
  // Tabs the gesture re-opened in another window by URL and asked to close:
  // still in their strip while a beforeunload prompt is up.
  std::set<int> closing;
  // Inside an Undo or Redo, or a Library edit: nothing records.
  bool replaying = false;
  std::shared_ptr<int> core_replay_token;

  void Push(PhiUndoEntry entry) {
    undo.push_back(std::move(entry));
    if (undo.size() > kMaxSteps) {
      undo.erase(undo.begin());
    }
  }
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_SPACE_UNDO_H_
