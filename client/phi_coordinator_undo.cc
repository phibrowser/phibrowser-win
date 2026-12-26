// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

// The window Undo history (PHI-2360): the Windows port of the Mac's Space
// Undo (phibrowser-mac docs/space-undo.md). See client/phi_space_undo.h for
// the shape and docs/space-undo.md for what is recorded.

#include <windows.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "client/phi_coordinator.h"
#include "client/phi_i18n.h"
#include "client/phi_new_tab_page.h"
#include "client/phi_prompt.h"
#include "client/phi_sidebar_view.h"
#include "client/phi_toast.h"

namespace phi_client {

namespace {

// A restore whose snapshot never arrives must not lock the history (the
// same cap as Clear All Tabs' Undo).
constexpr uint64_t kUndoRestoreCapMs = 3000;

std::string IdsJson(const std::vector<int>& ids) {
  std::string json = "[";
  for (size_t i = 0; i < ids.size(); ++i) {
    json += (i ? "," : "") + base::NumberToString(ids[i]);
  }
  return json + "]";
}

const char* GroupColorName(phi_framework::TabGroupColor color) {
  return PhiGroupColorFor(color).name;
}

// The parent folder guid a "b|<space>|<folder>" key names.
std::string FolderOfParentKey(const std::string& key) {
  const size_t second = key.find('|', 2);
  return second == std::string::npos ? std::string() : key.substr(second + 1);
}

}  // namespace

SlotId PhiCoordinator::SlotOfBrowser(BrowserId browser) const {
  const PhiShellWindow* shell = registry_.ControllerForBrowser(browser);
  return shell ? shell->slot() : SlotId();
}

bool PhiCoordinator::UndoRecordsIn(SlotId slot) const {
  const PhiShellWindow* shell = registry_.Get(slot);
  return framework_ && shell && !shell->is_agent() && !shell->is_incognito() &&
         !shell->ShowsIncognito() && !shell->active_space().empty() &&
         !PhiIsAgentSpaceId(shell->active_space());
}

std::string PhiCoordinator::CreateSidebarSplit(SlotId slot,
                                               BrowserId browser,
                                               TabId primary,
                                               TabId secondary,
                                               const std::string& layout) {
  const auto* active = window_model_.FindTab(browser, primary);
  const auto* joining = window_model_.FindTab(browser, secondary);
  std::optional<SplitGroupOrigin> origin;
  if (active && joining && joining->tag.empty() && !joining->group_id.empty() &&
      joining->group_id != active->group_id) {
    origin.emplace();
    origin->moved = secondary;
    origin->destination_group = active->group_id;
    origin->restore.strips_before =
        CaptureUndoState({}, {browser.value}).strips;
    origin->restore.tabs.insert(secondary.value);
    const auto* snapshot = window_model_.Get(browser);
    if (snapshot) {
      std::erase_if(split_group_origins_, [&](const auto& entry) {
        return entry.first.first == browser.value &&
               std::ranges::find(snapshot->splits, entry.first.second,
                                 &phi_framework::SplitSnapshot::id) ==
                   snapshot->splits.end();
      });
    }
  }
  // A split never lives in a stored cell by accident: unbind both panes.
  TagTab(browser, primary.value, "");
  TagTab(browser, secondary.value, "");
  const std::string axis = layout.empty() ? "vertical" : layout;
  const char* created = framework_->CreateSplitViewForTabs(
      browser.value, primary.value, secondary.value, axis.c_str());
  const std::string split_id = created ? created : "";
  if (!origin || split_id.empty()) {
    return split_id;
  }
  split_group_origins_.insert_or_assign({browser.value, split_id},
                                       std::move(*origin));
  if (UndoRecordsIn(slot) && !window_undo_[slot.value].replaying) {
    PhiUndoEntry entry;
    entry.action = "contextMenu.splitWithCurrent";
    entry.space_id = registry_.Get(slot)->active_space();
    entry.browser = browser.value;
    entry.cross_group_split =
        PhiUndoEntry::CrossGroupSplit{primary, secondary, axis, split_id};
    DropRedo(slot);
    window_undo_[slot.value].Push(std::move(entry));
  }
  return split_id;
}

bool PhiCoordinator::BreakSidebarSplit(SlotId slot,
                                       BrowserId browser,
                                       const std::string& split_id) {
  auto origin = split_group_origins_.extract(std::make_pair(browser.value,
                                                           split_id));
  if (!framework_->RemoveSplitById(browser.value, split_id.c_str())) {
    if (!origin.empty()) {
      split_group_origins_.insert(std::move(origin));
    }
    return false;
  }
  if (origin.empty()) {
    return true;
  }
  window_model_.Refresh(framework_, browser);
  const SplitGroupOrigin& saved = origin.mapped();
  const auto* live = window_model_.FindTab(browser, saved.moved);
  PhiUndoIds local_ids;
  const auto history = window_undo_.find(slot.value);
  PhiUndoIds& ids = history == window_undo_.end() ? local_ids
                                                : history->second.ids;
  // Keep an explicit group move made after the split. A closed tab stays
  // closed, even though the strip snapshot contains its previous address.
  if (live && live->split_id.empty() && live->tag.empty() &&
      live->group_id == ids.Group(saved.destination_group)) {
    ApplyUndoDelta(saved.restore, /*forward=*/false, ids);
  }
  return true;
}

bool PhiCoordinator::ReplayCrossGroupSplit(
    SlotId slot,
    BrowserId browser,
    PhiUndoEntry::CrossGroupSplit& split,
    const PhiUndoIds& ids,
    bool redo) {
  window_model_.Refresh(framework_, browser);
  const TabId primary{ids.Tab(split.primary.value)};
  const TabId secondary{ids.Tab(split.secondary.value)};
  const auto* a = window_model_.FindTab(browser, primary);
  const auto* b = window_model_.FindTab(browser, secondary);
  if (!a || !b) {
    return false;
  }
  if (redo) {
    if (!a->split_id.empty() || !b->split_id.empty() ||
        b->group_id.empty() || a->group_id == b->group_id) {
      return false;
    }
    split.split_id =
        CreateSidebarSplit(slot, browser, primary, secondary, split.layout);
    registry_.InvalidateAll();
    return !split.split_id.empty();
  }
  const auto* live = window_model_.SplitOfTab(browser, primary);
  if (!live || live->id != split.split_id || live->tabs.size() != 2 ||
      b->split_id != split.split_id) {
    return false;
  }
  const bool broken = BreakSidebarSplit(slot, browser, split.split_id);
  registry_.InvalidateAll();
  return broken;
}

PhiUndoState PhiCoordinator::CaptureUndoState(
    const std::set<std::string>& spaces,
    const std::set<int64_t>& browsers) {
  PhiUndoState state;
  for (const std::string& space_id : spaces) {
    const Space* space = space_manager_->Find(space_id);
    if (!space) {
      continue;
    }
    for (PhiRow& row : tab_store_.PinnedFor(space->profile_id, space_id)) {
      std::string guid = row.guid;
      state.rows.emplace(std::move(guid), std::move(row));
    }
    for (PhiRow& row : tab_store_.BookmarkTree(space->profile_id, space_id)) {
      std::string guid = row.guid;
      state.rows.emplace(std::move(guid), std::move(row));
    }
  }
  for (const int64_t id : browsers) {
    const BrowserId browser{id};
    if (framework_) {
      window_model_.Refresh(framework_, browser);
    }
    const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
    if (!snapshot) {
      continue;
    }
    PhiUndoStrip& strip = state.strips[id];
    for (const phi_framework::TabSnapshot& tab : snapshot->tabs) {
      if (tab.surface != phi_framework::TabSurface::kContent) {
        continue;  // A Peek or Reader surface is no row of its own.
      }
      // A tab just opened has no committed URL yet; Redo reopens it by the
      // one it is loading.
      strip.tabs.push_back(
          {tab.id.value, tab.tag, tab.group_id, tab.split_id,
           tab.url.empty() ? tab.visible_url : tab.url, tab.title});
    }
    strip.groups = snapshot->groups;
  }
  return state;
}

void PhiCoordinator::BeginUndoGesture(
    int64_t slot_number,
    const char* action,
    const std::vector<std::string>& extra_spaces) {
  const SlotId slot{slot_number};
  if (!UndoRecordsIn(slot)) {
    return;
  }
  PhiWindowUndo& history = window_undo_[slot.value];
  if (history.replaying) {
    return;
  }
  std::set<std::string> extra;
  std::set<int64_t> extra_browsers;
  for (const std::string& space_id : extra_spaces) {
    if (space_id.empty() || model::IsIncognitoSpaceId(space_id) ||
        (history.depth > 0 && history.spaces.count(space_id))) {
      continue;
    }
    extra.insert(space_id);
    if (const BrowserId browser = BrowserForSpace(space_id); browser.valid()) {
      extra_browsers.insert(browser.value);
    }
  }
  if (history.depth++ > 0) {
    // A nested gesture joins the outer one; a Space it adds is read now.
    if (history.action.empty() && action) {
      history.action = action;
    }
    PhiUndoState more = CaptureUndoState(extra, extra_browsers);
    history.before.rows.merge(more.rows);
    history.before.strips.merge(more.strips);
    history.spaces.insert(extra.begin(), extra.end());
    history.browsers.insert(extra_browsers.begin(), extra_browsers.end());
    return;
  }
  const PhiShellWindow* shell = registry_.Get(slot);
  history.action = action ? action : "";
  history.space_id = shell->active_space();
  history.spaces = extra;
  history.spaces.insert(history.space_id);
  history.browsers = extra_browsers;
  if (const BrowserId browser = ResolveBrowser(slot); browser.valid()) {
    history.browsers.insert(browser.value);
  }
  history.before = CaptureUndoState(history.spaces, history.browsers);
}

void PhiCoordinator::EndUndoGesture(int64_t slot_number) {
  const SlotId slot{slot_number};
  const auto found = window_undo_.find(slot.value);
  if (found == window_undo_.end() || found->second.depth == 0) {
    return;
  }
  PhiWindowUndo& history = found->second;
  if (--history.depth > 0) {
    return;
  }
  PhiUndoState before = std::move(history.before);
  history.before = PhiUndoState();
  const std::string recorded_action = std::move(history.action);
  history.action.clear();
  const std::set<std::string> gesture_spaces = std::move(history.spaces);
  history.spaces.clear();
  const std::set<int64_t> gesture_browsers = std::move(history.browsers);
  history.browsers.clear();
  const std::set<int> closing = std::move(history.closing);
  history.closing.clear();
  // Afterwards: the same Spaces and windows, and wherever a row or tab of
  // them went (a move to another Space).
  std::set<std::string> spaces = gesture_spaces;
  std::set<int64_t> browsers = gesture_browsers;
  for (const auto& [guid, row] : before.rows) {
    if (const std::optional<PhiRow> now = tab_store_.Find(guid);
        now && !spaces.count(now->space_id) && !now->space_id.empty()) {
      spaces.insert(now->space_id);
    }
  }
  for (const auto& [browser, strip] : before.strips) {
    for (const PhiUndoTab& tab : strip.tabs) {
      if (const std::optional<BrowserId> now =
              window_model_.BrowserOfTab(TabId{tab.id});
          now && !browsers.count(now->value)) {
        browsers.insert(now->value);
      }
    }
  }
  const std::set<std::string> new_spaces = [&] {
    std::set<std::string> added;
    for (const std::string& space : spaces) {
      if (!gesture_spaces.count(space)) {
        added.insert(space);
      }
    }
    return added;
  }();
  PhiUndoState after = CaptureUndoState(spaces, browsers);
  // A moved tab whose close waits on a beforeunload prompt counts as gone:
  // Undo must bring it back, not only close the copy.
  for (auto& [browser, strip] : after.strips) {
    std::erase_if(strip.tabs, [&](const PhiUndoTab& tab) {
      return closing.count(tab.id) > 0;
    });
  }
  // A Space or window read only now was not read before the gesture: what
  // it holds that did not come from the gesture's own rows and tabs was
  // there already.
  for (const auto& [guid, row] : after.rows) {
    if (new_spaces.count(row.space_id) && !before.rows.count(guid)) {
      before.rows.emplace(guid, row);
    }
  }
  std::set<int> before_tabs;
  for (const auto& [browser, strip] : before.strips) {
    for (const PhiUndoTab& tab : strip.tabs) {
      before_tabs.insert(tab.id);
    }
  }
  for (const auto& [browser, strip] : after.strips) {
    if (before.strips.count(browser)) {
      continue;
    }
    PhiUndoStrip earlier;
    earlier.groups = strip.groups;
    for (const PhiUndoTab& tab : strip.tabs) {
      if (!before_tabs.count(tab.id)) {
        earlier.tabs.push_back(tab);
      }
    }
    before.strips[browser] = std::move(earlier);
  }
  PhiUndoDelta delta = PhiDiffUndoState(before, after);
  if (delta.empty()) {
    return;
  }
  // A move to a Space with no open window: the tabs left every strip, and
  // the target Space opens them by URL once its window is up. In a window
  // open from the start, the copies are in `after` already: looking them up
  // by URL would take another tab showing the same page.
  std::string target_space;
  for (const std::string& space : gesture_spaces) {
    if (space != history.space_id) {
      target_space = space;
    }
  }
  if (!target_space.empty() &&
      !gesture_browsers.count(BrowserForSpace(target_space).value)) {
    for (const auto& [browser, strip] : before.strips) {
      for (const PhiUndoTab& tab : strip.tabs) {
        if (!window_model_.BrowserOfTab(TabId{tab.id})) {
          delta.sent_to_space[tab.id] = target_space;
        }
      }
    }
  }
  std::string action = recorded_action;
  if (action.empty()) {
    const int added = delta.RowsAdded();
    const int removed = delta.RowsRemoved();
    if (added > 0 && removed == 0) {
      action = added == 1 ? "spaceUndo.action.addBookmark"
                          : "spaceUndo.action.addBookmarks";
    } else if (removed > 0 && added == 0) {
      action = removed == 1 ? "spaceUndo.action.deleteBookmark"
                            : "spaceUndo.action.deleteBookmarks";
    } else if (!delta.tabs.empty()) {
      action = delta.tabs.size() == 1 ? "spaceUndo.action.moveTab"
                                      : "spaceUndo.action.moveTabs";
    } else {
      action = "spaceUndo.action.moveBookmark";
    }
  }
  PhiUndoEntry entry;
  entry.action = std::move(action);
  entry.space_id = history.space_id;
  entry.browser = ResolveBrowser(slot).value;
  entry.delta = std::move(delta);
  DropRedo(slot);
  history.Push(std::move(entry));
}

void PhiCoordinator::DropRedo(SlotId slot) {
  const auto it = window_undo_.find(slot.value);
  if (it != window_undo_.end()) {
    it->second.redo.clear();
  }
}

void PhiCoordinator::RecordCloseEntry(BrowserId browser,
                                      const PhiClearedTabsBatch& batch) {
  const PhiShellWindow* shell = registry_.ControllerForBrowser(browser);
  if (!shell || shell->is_agent()) {
    return;
  }
  PhiWindowUndo& history = window_undo_[shell->slot().value];
  if (batch.replay) {
    const auto transfer = [&](bool redo) {
      auto& stack = redo ? history.redo : history.undo;
      const auto it = std::ranges::find(stack, batch.serial,
                                       &PhiUndoEntry::pending_close_serial);
      if (it == stack.end()) {
        return false;
      }
      PhiUndoEntry entry = std::move(*it);
      stack.erase(it);
      entry.pending_close_serial = 0;
      entry.close_serial = batch.serial;
      if (redo) {
        entry.delta = PhiUndoDelta();
        history.Push(std::move(entry));
      } else {
        history.redo.push_back(std::move(entry));
      }
      return true;
    };
    if (!transfer(/*redo=*/true)) {
      transfer(/*redo=*/false);  // Undo of an Open Tab step.
    }
    return;
  }
  PhiUndoEntry entry;
  entry.action = !batch.selection ? "tabs.clearAll.title"
                 : batch.pages.size() == 1 ? "spaceUndo.action.closeTab"
                                           : "spaceUndo.action.closeTabs";
  entry.space_id = shell->SpaceForBrowser(browser);
  entry.browser = browser.value;
  entry.close_serial = batch.serial;
  DropRedo(shell->slot());
  history.Push(std::move(entry));
}

bool PhiCoordinator::UndoCloseEntry(PhiUndoEntry& entry, PhiUndoIds& ids) {
  const BrowserId browser{entry.browser};
  const auto it = clear_tabs_.find(browser.value);
  if (it == clear_tabs_.end() || !window_model_.Get(browser)) {
    return false;
  }
  PhiClearTabsHistory& history = it->second;
  std::optional<PhiClearedTabsBatch> batch;
  for (auto b = history.batches.begin(); b != history.batches.end(); ++b) {
    if (b->serial == entry.close_serial && b->registered) {
      batch = std::move(*b);
      history.batches.erase(b);
      break;
    }
  }
  if (!batch || batch->closed.empty()) {
    return false;
  }
  history.restoring = true;
  history.restoring_deadline = ::GetTickCount64() + kUndoRestoreCapMs;
  std::vector<int> restored = RestoreClearedTabs(browser, *batch, ids);
  if (restored.empty()) {
    history.restoring = false;
    return false;
  }
  // A Clear All Tabs' Redo is a fresh cleanup (the Mac's rule: the page on
  // screen stays); a plain close's Redo closes exactly what came back.
  entry.close_serial = 0;
  entry.delta = PhiUndoDelta();
  entry.delta.tabs.insert(restored.begin(), restored.end());
  if (!batch->selection) {
    entry.delta.tabs.clear();
  }
  return true;
}

bool PhiCoordinator::RedoCloseEntry(PhiUndoEntry& entry, PhiUndoIds& ids) {
  const BrowserId browser{entry.browser};
  if (!window_model_.Get(browser)) {
    return false;
  }
  if (entry.action == "tabs.clearAll.title") {
    return StartClearTabs(browser, &entry);
  }
  std::vector<TabId> tabs;
  for (const int id : entry.delta.tabs) {
    const TabId now{ids.Tab(id)};
    if (window_model_.FindTab(browser, now)) {
      tabs.push_back(now);
    }
  }
  return StartCloseTabs(browser, tabs, &entry);
}

void PhiCoordinator::RecordOpenedTab(BrowserId browser, TabId tab) {
  const SlotId slot = SlotOfBrowser(browser);
  if (!tab.valid() || !UndoRecordsIn(slot)) {
    return;
  }
  PhiWindowUndo& history = window_undo_[slot.value];
  if (history.replaying || history.depth > 0) {
    return;
  }
  const PhiShellWindow* shell = registry_.Get(slot);
  PhiUndoEntry entry;
  entry.action = "spaceUndo.action.openTab";
  entry.space_id = shell->SpaceForBrowser(browser);
  entry.browser = browser.value;
  entry.opened_tab = tab.value;
  DropRedo(slot);
  history.Push(std::move(entry));
}

void PhiCoordinator::NoteOpenedTabs(
    const phi_framework::WindowSnapshot& snapshot) {
  for (auto& [slot, history] : window_undo_) {
    for (PhiUndoEntry& entry : history.undo) {
      if (entry.opened_tab == 0 || !entry.settled_url.empty() ||
          entry.browser != snapshot.window.value) {
        continue;
      }
      const int id = history.ids.Tab(entry.opened_tab);
      for (const phi_framework::TabSnapshot& tab : snapshot.tabs) {
        if (tab.id.value == id && !tab.loading && !tab.url.empty() &&
            (tab.visible_url.empty() || tab.visible_url == tab.url)) {
          entry.settled_url = tab.url;
        }
      }
    }
  }
}

bool PhiCoordinator::UndoOpenEntry(PhiUndoEntry& entry, PhiUndoIds& ids) {
  const BrowserId browser{entry.browser};
  if (!framework_) {
    return false;
  }
  window_model_.Refresh(framework_, browser);
  const TabId tab{ids.Tab(entry.opened_tab)};
  const phi_framework::WindowSnapshot* snapshot = window_model_.Get(browser);
  if (!snapshot) {
    return false;
  }
  const phi_framework::TabSnapshot* found = nullptr;
  for (const phi_framework::TabSnapshot& candidate : snapshot->tabs) {
    if (candidate.id == tab) {
      found = &candidate;
    }
  }
  if (!found || found->surface != phi_framework::TabSurface::kContent) {
    return false;  // Gone since (or moved to another window).
  }
  // Never close a tab the user has started using: it must still show the
  // page it settled on (a new-tab page before it settled), with no
  // navigation under way. A changed page drops the step instead.
  const bool navigating =
      !found->visible_url.empty() && found->visible_url != found->url;
  const bool unused =
      !navigating &&
      (entry.settled_url.empty() ? PhiNewTabPage::IsNewTabUrl(found->url)
                                 : found->url == entry.settled_url);
  if (!unused) {
    return false;
  }
  return StartCloseTabs(browser, {tab}, &entry);
}

bool PhiCoordinator::ApplyUndoDelta(const PhiUndoDelta& delta,
                                    bool forward,
                                    PhiUndoIds& ids) {
  if (!framework_) {
    return false;
  }
  int applied = 0;
  int missed = 0;
  const auto& target_rows = forward ? delta.rows_after : delta.rows_before;
  const auto& from_rows = forward ? delta.rows_before : delta.rows_after;
  const auto& target_order = forward ? delta.order_after : delta.order_before;
  const auto& target_strips = forward ? delta.strips_after : delta.strips_before;
  const auto& from_strips = forward ? delta.strips_before : delta.strips_after;
  const auto row_now = [&](const std::string& guid) {
    return tab_store_.Find(ids.Row(guid));
  };

  // --- Rows: recreate, change, remove. -------------------------------------
  std::vector<std::string> create;
  std::vector<std::string> change;
  std::vector<std::string> remove;
  for (const auto& [guid, target] : target_rows) {
    const auto from = from_rows.find(guid);
    const bool had = from != from_rows.end() && from->second.has_value();
    if (target && !had) {
      create.push_back(guid);
    } else if (!target && had) {
      remove.push_back(guid);
    } else if (target && had) {
      change.push_back(guid);
    }
  }
  bool rows_changed = false;
  // Parents first, then by place, so a folder's children land in it in
  // their order.
  std::set<std::string> pending(create.begin(), create.end());
  while (!pending.empty()) {
    std::vector<std::string> ready;
    for (const std::string& guid : pending) {
      const PhiRow& row = *target_rows.at(guid);
      if (row.parent_guid.empty() || !pending.count(row.parent_guid)) {
        ready.push_back(guid);
      }
    }
    if (ready.empty()) {
      ready.assign(pending.begin(), pending.end());  // A cycle: never.
    }
    std::sort(ready.begin(), ready.end(),
              [&](const std::string& a, const std::string& b) {
                return target_rows.at(a)->index < target_rows.at(b)->index;
              });
    for (const std::string& guid : ready) {
      pending.erase(guid);
      const PhiRow& row = *target_rows.at(guid);
      if (row_now(guid)) {
        continue;  // Still there (a step taken twice): nothing to make.
      }
      if (!space_manager_->Find(row.space_id) &&
          row.type != PhiRowType::kPinnedTab) {
        ++missed;  // Its Space is gone.
        continue;
      }
      std::string made;
      if (row.type == PhiRowType::kPinnedTab) {
        made = tab_store_.AddPinned(row.profile_id, row.space_id, row.title,
                                    row.url, row.favicon_base64,
                                    row.favicon_width, row.favicon_height);
      } else {
        std::string parent =
            row.parent_guid.empty() ? std::string() : ids.Row(row.parent_guid);
        if (!parent.empty() && !tab_store_.Contains(parent)) {
          parent.clear();  // Its folder went since: the root.
        }
        made = tab_store_.AddBookmark(
            row.profile_id, row.space_id, parent, row.title, row.url,
            row.type == PhiRowType::kBookmarkFolder, row.favicon_base64,
            row.favicon_width, row.favicon_height);
      }
      if (made.empty()) {
        ++missed;
        continue;
      }
      if (!row.url_b.empty()) {
        tab_store_.SetRowSecondary(made, row.url_b, row.title_b,
                                   row.favicon_b_base64, row.favicon_b_width,
                                   row.favicon_b_height);
        if (!row.more.empty()) {
          tab_store_.SetRowExtraPanes(made, row.more);
        }
      }
      if (!row.layout.empty()) {
        tab_store_.SetRowLayout(made, row.layout);
      }
      if (!row.icon.empty()) {
        tab_store_.SetRowIcon(made, row.icon);
      }
      if (row.type == PhiRowType::kPinnedTab) {
        tab_store_.Reorder(made, row.index);
      } else {
        const std::optional<PhiRow> placed = tab_store_.Find(made);
        tab_store_.Move(made, placed ? placed->parent_guid : std::string(),
                        row.index);
      }
      ids.AliasRow(guid, made);
      rows_changed = true;
      ++applied;
    }
  }
  // In the target's order, so rows going back into one folder (or Space)
  // land in their places one after another.
  std::sort(change.begin(), change.end(),
            [&](const std::string& a, const std::string& b) {
              return target_rows.at(a)->index < target_rows.at(b)->index;
            });
  for (const std::string& guid : change) {
    const PhiRow& target = *target_rows.at(guid);
    const PhiRow& from = *from_rows.at(guid);
    const std::optional<PhiRow> now = row_now(guid);
    if (!now) {
      ++missed;
      continue;
    }
    const std::string id = now->guid;
    if (target.title != from.title) {
      tab_store_.RenameRow(id, target.title);
    }
    if (target.url != from.url) {
      tab_store_.SetRowUrl(id, target.url);
    }
    if (target.url_b != from.url_b || target.title_b != from.title_b) {
      tab_store_.SetRowSecondary(id, target.url_b, target.title_b,
                                 target.favicon_b_base64,
                                 target.favicon_b_width,
                                 target.favicon_b_height);
    }
    if (target.icon != from.icon) {
      tab_store_.SetRowIcon(id, target.icon);
    }
    if (target.layout != from.layout && !target.layout.empty()) {
      tab_store_.SetRowLayout(id, target.layout);
    }
    const std::string parent =
        target.parent_guid.empty() ? std::string() : ids.Row(target.parent_guid);
    if (target.type != PhiRowType::kPinnedTab &&
        (target.space_id != now->space_id ||
         target.profile_id != now->profile_id)) {
      // Back to (or again to) another Space: the same row re-homed there,
      // in its folder and place (the Mac's moveBookmarks(toSpace:)).
      const std::vector<BoundTab> bound = TabsBoundTo(id);
      if (local_store_.MoveBookmarksToSpace(
              {id}, now->profile_id, target.profile_id, target.space_id,
              parent.empty() ? std::optional<std::string>()
                             : std::optional<std::string>(parent),
              std::optional<int>(target.index))) {
        for (const BoundTab& b : bound) {
          TagTab(b.browser, b.tab.value, "");
        }
      } else {
        ++missed;
      }
    } else if (target.type != PhiRowType::kPinnedTab &&
               target.parent_guid != from.parent_guid) {
      tab_store_.Move(id, parent, target.index);
    }
    rows_changed = true;
    ++applied;
  }
  // Deepest first, so a folder's own removal does not race its children's.
  std::sort(remove.begin(), remove.end(),
            [&](const std::string& a, const std::string& b) {
              const PhiRow& ra = *from_rows.at(a);
              const PhiRow& rb = *from_rows.at(b);
              return !ra.parent_guid.empty() && rb.parent_guid.empty();
            });
  for (const std::string& guid : remove) {
    const std::optional<PhiRow> now = row_now(guid);
    if (!now) {
      // Gone already: a child that left with its folder counts as done.
      const PhiRow& row = *from_rows.at(guid);
      if (row.parent_guid.empty() ||
          std::find(remove.begin(), remove.end(), row.parent_guid) ==
              remove.end()) {
        ++missed;
      }
      continue;
    }
    RemoveStoredRow(now->guid);  // Its bound tabs stay, as plain tabs.
    rows_changed = true;
    ++applied;
  }
  // Order: each changed parent's children into the target's order.
  for (const auto& [parent_key, order] : target_order) {
    const bool pins = parent_key.rfind("p|", 0) == 0;
    int place = 0;
    for (const std::string& guid : order) {
      const std::optional<PhiRow> now = row_now(guid);
      if (!now || PhiUndoParentKey(*now) !=
                      (pins ? parent_key
                            : "b|" + now->space_id + "|" +
                                  (FolderOfParentKey(parent_key).empty()
                                       ? std::string()
                                       : ids.Row(FolderOfParentKey(
                                             parent_key))))) {
        continue;
      }
      if (now->index != place) {
        const bool ok = pins ? tab_store_.Reorder(now->guid, place)
                             : tab_store_.Move(now->guid, now->parent_guid,
                                               place);
        rows_changed = rows_changed || ok;
        applied += ok ? 1 : 0;
      }
      ++place;
    }
  }
  if (rows_changed) {
    registry_.InvalidateAll();
    NotifySettingsObservers(PhiSettingsChange::kStoredRows);
  }

  // --- Tabs ------------------------------------------------------------------
  std::set<int> in_target;
  for (const auto& [browser, strip] : target_strips) {
    for (const PhiUndoTab& tab : strip.tabs) {
      in_target.insert(tab.id);
    }
  }
  // A changed tab belongs in a window closed since: nothing can be opened
  // there, so the tabs that would make way for it stay.
  bool target_gone = false;
  for (const auto& [browser_id, strip] : target_strips) {
    window_model_.Refresh(framework_, BrowserId{browser_id});
    target_gone =
        target_gone ||
        (!window_model_.Get(BrowserId{browser_id}) &&
         std::any_of(strip.tabs.begin(), strip.tabs.end(),
                     [&](const PhiUndoTab& tab) {
                       return delta.tabs.count(tab.id) > 0;
                     }));
  }
  // The other side opened them: they close.
  for (const auto& [browser, strip] : from_strips) {
    if (target_gone) {
      break;
    }
    for (const PhiUndoTab& tab : strip.tabs) {
      if (!delta.tabs.count(tab.id) || in_target.count(tab.id)) {
        continue;
      }
      const TabId now{ids.Tab(tab.id)};
      if (const std::optional<BrowserId> at = window_model_.BrowserOfTab(now)) {
        const auto sent = delta.sent_to_space.find(tab.id);
        PhiShellWindow* source = registry_.ControllerForBrowser(*at);
        if (forward && sent != delta.sent_to_space.end() && source &&
            space_manager_->Find(sent->second)) {
          // Sent on to its Space again (opened there, as the first time).
          TransferTabToSpace(source, *at, now, sent->second, /*move=*/true);
        } else {
          framework_->CloseTabById(at->value, now.value);
        }
        ++applied;
      }
    }
  }
  for (const auto& [browser_id, strip] : target_strips) {
    const BrowserId browser{browser_id};
    window_model_.Refresh(framework_, browser);
    if (!window_model_.Get(browser)) {
      for (const PhiUndoTab& tab : strip.tabs) {
        missed += delta.tabs.count(tab.id) ? 1 : 0;
      }
      continue;
    }
    // Back from another window, or reopened where they were.
    base::ListValue order;
    bool reopen = false;
    std::set<int> claimed;
    for (const PhiUndoTab& tab : strip.tabs) {
      TabId now{ids.Tab(tab.id)};
      std::optional<BrowserId> at = window_model_.BrowserOfTab(now);
      const auto sent = delta.sent_to_space.find(tab.id);
      if (!at && sent != delta.sent_to_space.end()) {
        // Opened in its Space by URL after the step was recorded: the
        // tab there showing this page is it.
        const BrowserId there = BrowserForSpace(sent->second);
        window_model_.Refresh(framework_, there);
        if (const phi_framework::WindowSnapshot* snapshot =
                window_model_.Get(there)) {
          for (auto it = snapshot->tabs.rbegin(); it != snapshot->tabs.rend();
               ++it) {
            if (it->tag.empty() && !claimed.count(it->id.value) &&
                (it->url == tab.url || it->visible_url == tab.url)) {
              claimed.insert(it->id.value);
              ids.AliasTab(tab.id, it->id.value);
              now = it->id;
              at = there;
              break;
            }
          }
        }
      }
      if (at && *at != browser && delta.tabs.count(tab.id)) {
        if (framework_->MoveTabToWindowById(*at, now, browser)) {
          window_model_.Refresh(framework_, *at);
          window_model_.Refresh(framework_, browser);
          at = browser;
          ++applied;
        } else {
          // Refused (it is its window's last tab): reopened here and
          // closed there instead.
          framework_->CloseTabById(at->value, now.value);
          at.reset();
        }
      }
      base::DictValue entry;
      if (at && *at == browser) {
        entry.Set("tabId", now.value);
      } else if (!at && delta.tabs.count(tab.id) && !tab.url.empty()) {
        entry.Set("key", base::NumberToString(tab.id));
        entry.Set("url", tab.url);
        entry.Set("title", tab.title);
        reopen = true;
      } else {
        continue;
      }
      order.Append(std::move(entry));
    }
    if (reopen) {
      std::string json;
      base::JSONWriter::Write(order, &json);
      const char* result =
          framework_->RestoreTabs(browser.value, json.c_str(), "[]", "[]");
      std::optional<base::DictValue> made = base::JSONReader::ReadDict(
          result ? result : "", base::JSON_PARSE_RFC);
      if (made) {
        for (const auto [key, value] : *made) {
          int old_id = 0;
          if (value.is_int() && base::StringToInt(key, &old_id)) {
            ids.AliasTab(old_id, value.GetInt());
            ++applied;
          }
        }
      }
      window_model_.Refresh(framework_, browser);
    }
    // Bindings: each changed tab carries the target's tag again (a pin or
    // bookmark made since under a new guid is resolved).
    for (const PhiUndoTab& tab : strip.tabs) {
      if (!delta.tabs.count(tab.id)) {
        continue;
      }
      const TabId now{ids.Tab(tab.id)};
      const phi_framework::TabSnapshot* live =
          window_model_.FindTab(browser, now);
      if (!live) {
        ++missed;
        continue;
      }
      const std::string tag = ids.Tag(tab.tag);
      if (live->tag != tag) {
        TagTab(browser, now.value, tag.c_str());
        ++applied;
      }
    }
    // Group titles and colours.
    for (const phi_framework::GroupSnapshot& group : strip.groups) {
      if (!delta.groups.count(group.id)) {
        continue;
      }
      const std::string id = ids.Group(group.id);
      if (!window_model_.FindGroup(browser, id)) {
        ++missed;
        continue;
      }
      framework_->RenameTabGroup(browser.value, id.c_str(),
                                 group.title.c_str());
      framework_->SetTabGroupColor(browser.value, id.c_str(),
                                   GroupColorName(group.color));
      ++applied;
    }
    // Order and group membership: each changed tab after the tab it
    // followed, in the group it was in (a group that closed since comes
    // back with its title and colour).
    window_model_.Refresh(framework_, browser);
    int previous = 0;
    for (const PhiUndoTab& tab : strip.tabs) {
      const TabId now{ids.Tab(tab.id)};
      if (!window_model_.FindTab(browser, now)) {
        continue;
      }
      if (!delta.tabs.count(tab.id)) {
        previous = now.value;
        continue;
      }
      std::string group;
      const bool bound = !tab.tag.empty();
      if (!tab.group_id.empty() && !bound) {
        group = ids.Group(tab.group_id);
        if (!window_model_.FindGroup(browser, group)) {
          const char* made = framework_->CreateTabGroupForTabs(
              browser.value, IdsJson({now.value}).c_str());
          if (made && *made) {
            const std::string fresh = made;
            ids.AliasGroup(tab.group_id, fresh);
            group = fresh;
            for (const phi_framework::GroupSnapshot& meta : strip.groups) {
              if (meta.id == tab.group_id) {
                framework_->RenameTabGroup(browser.value, fresh.c_str(),
                                           meta.title.c_str());
                framework_->SetTabGroupColor(browser.value, fresh.c_str(),
                                             GroupColorName(meta.color));
              }
            }
          }
          window_model_.Refresh(framework_, browser);
        }
      }
      const char* group_arg = bound ? nullptr : group.c_str();
      bool moved = false;
      if (previous != 0 && previous != now.value) {
        moved = framework_->MoveTabAfter(browser.value, now.value, previous,
                                         group_arg);
      } else if (previous == 0) {
        const phi_framework::WindowSnapshot* snapshot =
            window_model_.Get(browser);
        int first = 0;
        if (!snapshot) {
          break;  // The window went under the replay.
        }
        for (const phi_framework::TabSnapshot& live : snapshot->tabs) {
          if (live.surface == phi_framework::TabSurface::kContent) {
            first = live.id.value;
            break;
          }
        }
        moved = first == 0 || first == now.value ||
                framework_->MoveTabBefore(browser.value, now.value, first,
                                          group_arg);
        if (first == now.value && !bound) {
          // Already first: only its group may need setting.
          const phi_framework::TabSnapshot* live =
              window_model_.FindTab(browser, now);
          if (live && live->group_id != group) {
            if (group.empty()) {
              framework_->RemoveTabsFromGroupByIds(
                  browser.value, IdsJson({now.value}).c_str());
            } else {
              framework_->AddTabsToGroup(browser.value, group.c_str(),
                                         IdsJson({now.value}).c_str());
            }
          }
        }
      }
      applied += moved ? 1 : 0;
      window_model_.Refresh(framework_, browser);
      previous = now.value;
    }
  }
  registry_.InvalidateAll();
  LOG(INFO) << "[PhiClient] undo " << (forward ? "redo" : "undo")
            << " applied=" << applied << " missed=" << missed;
  return applied > 0 || missed == 0;
}

bool PhiCoordinator::FolderHolds(const std::string& folder,
                                 const std::string& guid) const {
  std::optional<PhiRow> row = tab_store_.Find(guid);
  for (int depth = 0; row && depth < 64; ++depth) {
    if (row->parent_guid.empty()) {
      return false;
    }
    if (row->parent_guid == folder) {
      return true;
    }
    row = tab_store_.Find(row->parent_guid);
  }
  return false;
}

std::string PhiCoordinator::CloneBookmarkSubtree(const PhiRow& row,
                                                 const std::string& profile_id,
                                                 const std::string& space_id,
                                                 const std::string& parent) {
  const bool folder = row.type == PhiRowType::kBookmarkFolder;
  const std::string added = tab_store_.AddBookmark(
      profile_id, space_id, parent, row.title, row.url, folder,
      row.favicon_base64, row.favicon_width, row.favicon_height);
  if (added.empty()) {
    return added;
  }
  if (!row.url_b.empty()) {
    tab_store_.SetRowSecondary(added, row.url_b, row.title_b,
                               row.favicon_b_base64, row.favicon_b_width,
                               row.favicon_b_height);
    tab_store_.SetRowExtraPanes(added, row.more);
  }
  if (!row.layout.empty()) {
    tab_store_.SetRowLayout(added, row.layout);
  }
  if (!row.icon.empty()) {
    tab_store_.SetRowIcon(added, row.icon);
  }
  if (folder) {
    // Children in their order (BookmarksFor answers them by index).
    for (const PhiRow& child :
         tab_store_.BookmarksFor(row.profile_id, row.space_id, row.guid)) {
      CloneBookmarkSubtree(child, profile_id, space_id, added);
    }
  }
  return added;
}

const char* PhiCoordinator::UndoActionFor(
    const SidebarCommand& command,
    const SidebarTree& tree,
    std::vector<std::string>* extra_spaces) const {
  using Kind = SidebarKey::Kind;
  using Section = SidebarPlace::Section;
  const auto cell_kind = [&](const SidebarKey& key) {
    const SidebarCell* cell = tree.CellFor(key.id);
    return cell ? std::optional<SidebarStoredKind>(cell->kind) : std::nullopt;
  };
  if (const auto* move = std::get_if<SidebarMove>(&command)) {
    const Section to = move->place.section;
    switch (move->key.kind) {
      case Kind::kTab:
      case Kind::kSplit: {
        const bool split = move->key.kind == Kind::kSplit;
        if (to == Section::kTabs) {
          return split ? "spaceUndo.action.moveSplit"
                       : "spaceUndo.action.moveTab";
        }
        if (to == Section::kPinned) {
          return split ? "spaceUndo.action.pinSplit"
                       : "spaceUndo.action.pinTab";
        }
        return "spaceUndo.action.moveToBookmarks";
      }
      case Kind::kGroup:
        return "spaceUndo.action.moveGroup";
      case Kind::kCell: {
        const std::optional<SidebarStoredKind> kind = cell_kind(move->key);
        if (kind == SidebarStoredKind::kPin) {
          if (to == Section::kTabs) {
            return "spaceUndo.action.unpinTab";
          }
          return to == Section::kPinned ? "spaceUndo.action.movePinnedTab"
                                        : "spaceUndo.action.moveToBookmarks";
        }
        if (to == Section::kTabs) {
          return "spaceUndo.action.moveToTabs";
        }
        return to == Section::kPinned ? "spaceUndo.action.moveToPinnedTabs"
                                      : "spaceUndo.action.moveBookmark";
      }
      case Kind::kFolder:
        return "spaceUndo.action.moveBookmark";
      default:
        return nullptr;
    }
  }
  if (const auto* remove = std::get_if<SidebarRemoveCell>(&command)) {
    return cell_kind(remove->key) == SidebarStoredKind::kPin
               ? "spaceUndo.action.unpinTab"
               : "spaceUndo.action.deleteBookmark";
  }
  if (const auto* join = std::get_if<SidebarJoinGroup>(&command)) {
    return join->group_id.empty() ? "spaceUndo.action.groupTabs"
                                  : "spaceUndo.action.addToGroup";
  }
  if (std::holds_alternative<SidebarLeaveGroup>(command)) {
    return "spaceUndo.action.removeFromGroup";
  }
  if (std::holds_alternative<SidebarBookmarkCopy>(command)) {
    return "spaceUndo.action.addBookmark";
  }
  if (const auto* to_space = std::get_if<SidebarMoveToSpace>(&command)) {
    if (to_space->clone) {
      return nullptr;  // A copy is not recorded (as on the Mac).
    }
    extra_spaces->push_back(to_space->space_id);
    return to_space->key.kind == Kind::kCell ||
                   to_space->key.kind == Kind::kFolder
               ? "spaceUndo.action.moveBookmarkToSpace"
               : "spaceUndo.action.moveTabToSpace";
  }
  if (const auto* rows = std::get_if<SidebarMoveRowsToSpace>(&command)) {
    if (rows->clone) {
      return nullptr;
    }
    extra_spaces->push_back(rows->space_id);
    bool stored = false;
    bool live = false;
    for (const SidebarKey& key : rows->keys) {
      const bool is_stored = key.kind == Kind::kCell || key.kind == Kind::kFolder;
      stored = stored || is_stored;
      live = live || !is_stored;
    }
    if (stored && live) {
      return "spaceUndo.action.moveToSpace";
    }
    const bool many = rows->keys.size() > 1;
    if (stored) {
      return many ? "spaceUndo.action.moveBookmarksToSpace"
                  : "spaceUndo.action.moveBookmarkToSpace";
    }
    return many ? "spaceUndo.action.moveTabsToSpace"
                : "spaceUndo.action.moveTabToSpace";
  }
  return nullptr;
}

std::optional<PhiUndoEntry> PhiCoordinator::CaptureSpaceDeletion(
    const std::string& space_id) {
  const Space* space = space_manager_->Find(space_id);
  if (!space || model::IsIncognitoSpaceId(space_id) ||
      PhiIsAgentSpaceId(space_id)) {
    return std::nullopt;
  }
  PhiUndoEntry entry;
  entry.action = "spaceUndo.action.deleteSpace";
  entry.deleted_space = *space;
  const auto& spaces = space_manager_->model().spaces;
  for (size_t i = 0; i < spaces.size(); ++i) {
    if (spaces[i].id == space_id) {
      entry.deleted_index = static_cast<int>(i);
    }
  }
  for (const PhiUrlRuleRow& row : url_router_->RulesWithIds()) {
    if (row.rule.space_id == space_id) {
      entry.deleted_rules.push_back(row.rule);
    }
  }
  // What the deletion takes: the Space's own pins (a pin held at profile or
  // app scope stays) and its whole bookmark tree.
  for (PhiRow& row : tab_store_.PinnedFor(space->profile_id, space_id)) {
    if (row.space_id == space_id) {
      std::string guid = row.guid;
      entry.delta.rows_before[guid] = std::move(row);
      entry.delta.rows_after[guid] = std::nullopt;
    }
  }
  for (PhiRow& row : tab_store_.BookmarkTree(space->profile_id, space_id)) {
    std::string guid = row.guid;
    entry.delta.rows_before[guid] = std::move(row);
    entry.delta.rows_after[guid] = std::nullopt;
  }
  return entry;
}

void PhiCoordinator::RecordSpaceDeletion(PhiUndoEntry entry) {
  // The step belongs to the Space the front window shows after the
  // deletion (the Mac's rule).
  const HWND front = ShellForFocus();
  PhiShellWindow* shell = nullptr;
  for (PhiShellWindow* controller : registry_.UserControllers()) {
    if (!shell || controller->shell_hwnd() == front) {
      shell = controller;
    }
  }
  if (!shell || !UndoRecordsIn(shell->slot())) {
    return;
  }
  entry.space_id = shell->active_space();
  entry.browser = shell->active_browser_id().value;
  DropRedo(shell->slot());
  window_undo_[shell->slot().value].Push(std::move(entry));
}

bool PhiCoordinator::UndoSpaceDeletion(SlotId slot,
                                       PhiUndoEntry& entry,
                                       PhiUndoIds& ids) {
  const model::Space& old = *entry.deleted_space;
  PhiNewSpaceSpec spec;
  spec.name = old.name;
  spec.profile_id = old.profile_id;
  spec.icon = old.icon;
  spec.theme_id = old.theme_id;
  spec.saturation = old.saturation;
  spec.palette = old.palette;
  spec.color_hex = old.color_hex;
  // A new Space with the old one's look (sync sees a new Space, as on the
  // Mac); "undo" keeps it out of space_created. The invoking window shows
  // it, as the Mac's Undo does.
  const std::string made =
      CreateSpaceWithOptions(slot.value, spec, "undo", /*activate=*/true);
  if (made.empty()) {
    return false;
  }
  const int count = static_cast<int>(space_manager_->model().spaces.size());
  if (entry.deleted_index >= 0 && entry.deleted_index < count - 1) {
    space_manager_->ReorderSpace(made, entry.deleted_index);
  }
  for (const model::UrlRule& rule : entry.deleted_rules) {
    url_router_->AddRule(made, rule.host, rule.path_prefix, rule.ask);
  }
  // Its rows, re-homed into the new Space, through the row engine.
  PhiUndoDelta rows;
  for (const auto& [guid, row] : entry.delta.rows_before) {
    if (!row) {
      continue;
    }
    PhiRow moved = *row;
    moved.space_id = made;
    moved.profile_id = old.profile_id;
    rows.rows_before[guid] = std::move(moved);
    rows.rows_after[guid] = std::nullopt;
  }
  ApplyUndoDelta(rows, /*forward=*/false, ids);
  entry.restored_space = made;
  OnSpacesChanged(PhiSpaceManager::SpacesChange::kList);
  return true;
}

bool PhiCoordinator::RedoSpaceDeletion(PhiUndoEntry& entry) {
  if (entry.restored_space.empty() ||
      !space_manager_->CanDeleteSpace(entry.restored_space)) {
    return false;
  }
  std::optional<PhiUndoEntry> again =
      CaptureSpaceDeletion(entry.restored_space);
  if (!again || !space_manager_->DeleteSpace(entry.restored_space)) {
    return false;
  }
  again->space_id = entry.space_id;
  again->browser = entry.browser;
  entry = std::move(*again);
  return true;
}

bool PhiCoordinator::CanRunUndo(SlotId slot, bool redo) const {
  const auto it = window_undo_.find(slot.value);
  if (it == window_undo_.end() || it->second.replaying ||
      it->second.depth > 0) {
    return false;
  }
  const std::vector<PhiUndoEntry>& stack =
      redo ? it->second.redo : it->second.undo;
  if (stack.empty()) {
    return false;
  }
  const PhiShellWindow* shell = registry_.Get(slot);
  if (!shell || shell->AgentHoldsInput()) {
    return false;
  }
  // A restore whose snapshot has not come back must land first.
  for (const auto& [browser, history] : clear_tabs_) {
    if (SlotOfBrowser(BrowserId{browser}) == slot &&
        ClearTabsRestoring(BrowserId{browser})) {
      return false;
    }
  }
  return true;
}

void PhiCoordinator::RunUndo(SlotId slot, bool redo) {
  if (!CanRunUndo(slot, redo)) {
    return;
  }
  PhiWindowUndo& history = window_undo_[slot.value];
  std::vector<PhiUndoEntry>& stack = redo ? history.redo : history.undo;
  if(stack.back().core_replay){
    auto entry=std::make_shared<PhiUndoEntry>(std::move(stack.back()));stack.pop_back();
    auto token=std::make_shared<int>(0);history.core_replay_token=token;history.replaying=true;
    std::weak_ptr<int> alive=core_owner_alive_;
    auto complete=[this,alive,slot,redo,entry,token](bool ok){
      if(alive.expired())return;
      const auto found=window_undo_.find(slot.value);
      if(found==window_undo_.end() || found->second.core_replay_token!=token)return;
      auto& history=found->second;history.core_replay_token.reset();history.replaying=false;
      auto& target=ok ? (redo?history.undo:history.redo):(redo?history.redo:history.undo);
      target.push_back(*entry);
      if(!ok)if(auto* shell=registry_.Get(slot))PhiShowToast(shell->shell_hwnd(),shell->CurrentPalette(),
          PhiStrF(redo?"spaceUndo.unavailable.redo":"spaceUndo.unavailable.undo",{PhiStr(entry->action.c_str())}));
    };
    if(!entry->core_replay(redo,complete))complete(false);
    return;
  }
  if (redo && stack.back().deleted_space) {
    // Redo deletes the recreated Space again, so it asks first, as the
    // Space's own Delete does. Cancel keeps the Space and the Redo step.
    const model::Space* target =
        space_manager_->Find(stack.back().restored_space);
    PhiShellWindow* owner = registry_.Get(slot);
    if (target && owner && owner->shell_hwnd()) {
      const std::wstring title = PhiStrF("dialog.deleteNamedSpace.title",
                                         {base::UTF8ToWide(target->name)});
      if (!PhiConfirm(owner->shell_hwnd(), title.c_str(),
                      PhiStr("menuBar.deleteSpaceConfirmBody"),
                      PhiStr("settings.spaces.deleteConfirmation.deleteButton"))) {
        return;
      }
      // The dialog ran a nested loop: the history may have changed.
      if (!CanRunUndo(slot, redo)) {
        return;
      }
    }
  }
  PhiUndoEntry entry = std::move(stack.back());
  stack.pop_back();
  // The window shows the step's Space first (SpaceUndoWindow.show).
  PhiShellWindow* shell = registry_.Get(slot);
  if (shell && !entry.space_id.empty() &&
      entry.space_id != shell->active_space() &&
      space_manager_->Find(entry.space_id)) {
    bool pending = false;
    bool cold = false;
    SwitchSlotToSpace(slot, entry.space_id, &pending, &cold, nullptr);
  }
  history.replaying = true;
  bool close_step_unavailable = false;
  const bool undo_open = !redo && entry.opened_tab != 0 && !entry.close_serial;
  const bool redo_close =
      redo && !entry.opened_tab && !entry.close_serial &&
      entry.delta.rows_after.empty() && entry.delta.strips_after.empty() &&
      (entry.action == "tabs.clearAll.title" ||
       entry.action == "spaceUndo.action.closeTab" ||
       entry.action == "spaceUndo.action.closeTabs");
  if (undo_open || redo_close) {
    // The removal can be deferred or cancelled. Leave the entry on its
    // stack until RecordCloseEntry observes the first removal.
    if (shell && !shell->active_space().empty()) {
      entry.space_id = shell->active_space();
    }
    stack.push_back(std::move(entry));
    const bool started = undo_open ? UndoOpenEntry(stack.back(), history.ids)
                                   : RedoCloseEntry(stack.back(), history.ids);
    history.replaying = false;
    if (started) {
      return;
    }
    entry = std::move(stack.back());
    stack.pop_back();
  } else {
    // A close step whose pages Reopen Closed Tab already brought back opens
    // nothing: it moves on to the next older step instead of seeming to do
    // nothing (PHI-2540 #31).
    const bool close_step = !redo && entry.close_serial != 0;
    const BrowserId close_browser{entry.browser};
    const auto tab_count = [&] {
      const auto* snapshot = window_model_.Get(close_browser);
      return snapshot ? snapshot->tabs.size() : size_t{0};
    };
    const size_t tabs_before = close_step ? tab_count() : 0;
    bool ok = false;
    if (entry.cross_group_split) {
      ok = ReplayCrossGroupSplit(slot, BrowserId{entry.browser},
                                 *entry.cross_group_split, history.ids, redo);
    } else if (entry.deleted_space) {
      ok = redo ? RedoSpaceDeletion(entry)
                : UndoSpaceDeletion(slot, entry, history.ids);
    } else if (entry.opened_tab != 0) {
      ok = redo && entry.close_serial != 0 && UndoCloseEntry(entry, history.ids);
    } else if (entry.close_serial != 0) {
      ok = !redo && UndoCloseEntry(entry, history.ids);
    } else {
      ok = ApplyUndoDelta(entry.delta, /*forward=*/redo, history.ids);
    }
    history.replaying = false;
    // The Space it landed in owns it from now on (landingSpaceId).
    if (shell && !shell->active_space().empty()) {
      entry.space_id = shell->active_space();
    }
    if (ok) {
      (redo ? history.undo : history.redo).push_back(std::move(entry));
      if (close_step) {
        window_model_.Refresh(framework_, close_browser);
        if (tab_count() <= tabs_before && CanRunUndo(slot, /*redo=*/false)) {
          RunUndo(slot, /*redo=*/false);
        }
      }
      return;
    }
    close_step_unavailable = close_step;
  }
  if (close_step_unavailable && CanRunUndo(slot, /*redo=*/false)) {
    // Its pages are already back (Reopen Closed Tab took them): the next
    // older step is the one the keypress meant (PHI-2540 #31).
    RunUndo(slot, /*redo=*/false);
    return;
  }
  // The target changed since: the step is dropped, and a toast says why.
  if (shell && shell->shell_hwnd()) {
    PhiShowToast(shell->shell_hwnd(), shell->CurrentPalette(),
                 PhiStrF(redo ? "spaceUndo.unavailable.redo"
                              : "spaceUndo.unavailable.undo",
                         {PhiStr(entry.action.c_str())}));
  }
}

bool PhiCoordinator::CanUndoClearTabs(BrowserId browser) const {
  return CanRunUndo(SlotOfBrowser(browser), /*redo=*/false);
}

bool PhiCoordinator::CanRedoClearTabs(BrowserId browser) const {
  return CanRunUndo(SlotOfBrowser(browser), /*redo=*/true);
}

void PhiCoordinator::UndoClearTabs(BrowserId browser) {
  RunUndo(SlotOfBrowser(browser), /*redo=*/false);
}

void PhiCoordinator::RedoClearTabs(BrowserId browser) {
  RunUndo(SlotOfBrowser(browser), /*redo=*/true);
}

std::pair<int, int> PhiCoordinator::ClearTabsHistoryDepth(
    BrowserId browser) const {
  const auto it = window_undo_.find(SlotOfBrowser(browser).value);
  if (it == window_undo_.end()) {
    return {0, 0};
  }
  return {static_cast<int>(it->second.undo.size()),
          static_cast<int>(it->second.redo.size())};
}

std::vector<std::string> PhiCoordinator::UndoHistoryActions(BrowserId browser,
                                                            bool redo) const {
  std::vector<std::string> actions;
  const auto it = window_undo_.find(SlotOfBrowser(browser).value);
  if (it != window_undo_.end()) {
    for (const PhiUndoEntry& entry : redo ? it->second.redo : it->second.undo) {
      actions.push_back(entry.action);
    }
  }
  return actions;
}

std::wstring PhiCoordinator::UndoMenuLabel(BrowserId browser, bool redo) const {
  const SlotId slot = SlotOfBrowser(browser);
  const auto it = window_undo_.find(slot.value);
  const std::vector<PhiUndoEntry>* stack =
      it == window_undo_.end() ? nullptr
                               : (redo ? &it->second.redo : &it->second.undo);
  if (!stack || stack->empty()) {
    return PhiStr(redo ? "settings.shortcuts.command.redo"
                       : "settings.shortcuts.command.undo");
  }
  const PhiUndoEntry& entry = stack->back();
  std::wstring action = PhiStr(entry.action.c_str());
  const PhiShellWindow* shell = registry_.Get(slot);
  if (shell && entry.space_id != shell->active_space()) {
    if (const Space* space = space_manager_->Find(entry.space_id)) {
      action = PhiStrF("spaceUndo.action.inSpace",
                       {action, base::UTF8ToWide(space->name)});
    }
  }
  return PhiStrF(redo ? "spaceUndo.menu.redo" : "spaceUndo.menu.undo",
                 {action});
}

}  // namespace phi_client
