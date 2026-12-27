// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_shell_menus.h"
#include "client/phi_pop_animation.h"

#include "client/phi_features.h"

#include <algorithm>
#include <cwctype>
#include <utility>

#include "client/phi_i18n.h"

#if defined(_WIN32)
#include "client/phi_fluent.h"
#include "client/phi_menu_paint.h"
#include "client/phi_modal_scope.h"
#endif

namespace phi_client {

// --- The item helpers ------------------------------------------------------

PhiMenuItem PhiMenuItem::Separator() {
  PhiMenuItem item;
  item.separator = true;
  return item;
}

PhiMenuItem PhiMenuItem::Command(std::string key, std::wstring label) {
  PhiMenuItem item;
  item.key = std::move(key);
  item.label = std::move(label);
  return item;
}

PhiMenuItem PhiMenuItem::Submenu(std::wstring label,
                                 std::vector<PhiMenuItem> items) {
  PhiMenuItem item;
  item.label = std::move(label);
  item.submenu = true;
  item.items = std::move(items);
  return item;
}

namespace {

const PhiMenuItem* FindIn(const std::vector<PhiMenuItem>& items,
                          std::string_view key) {
  for (const PhiMenuItem& item : items) {
    if (!item.key.empty() && item.key == key) {
      return &item;
    }
    if (const PhiMenuItem* found = FindIn(item.items, key)) {
      return found;
    }
  }
  return nullptr;
}

void KeysIn(const std::vector<PhiMenuItem>& items,
            std::vector<std::string>* out) {
  for (const PhiMenuItem& item : items) {
    out->push_back(item.separator ? "-" : item.key);
    KeysIn(item.items, out);
  }
}

// A dynamic row, one per choice, all sharing a key.
std::vector<PhiMenuItem> ChoiceRows(const std::vector<PhiMenuChoice>& choices,
                                    const char* key) {
  std::vector<PhiMenuItem> rows;
  rows.reserve(choices.size());
  for (const PhiMenuChoice& choice : choices) {
    PhiMenuItem item = PhiMenuItem::Command(key, choice.label);
    item.target.id = choice.id;
    item.glyph = choice.glyph;
    item.hint = choice.hint;
    item.shortcut = choice.shortcut;
    rows.push_back(std::move(item));
  }
  return rows;
}

// An item that persists to the Space store: greyed off the record in an
// incognito shell, exactly as the old `persist_flags` did.
PhiMenuItem PersistCommand(const char* key,
                           std::wstring label,
                           bool incognito) {
  PhiMenuItem item = PhiMenuItem::Command(key, std::move(label));
  item.enabled = !incognito;
  return item;
}

}  // namespace

const PhiMenuItem* PhiMenuSpec::Find(std::string_view key) const {
  return FindIn(items, key);
}

std::vector<std::string> PhiMenuSpec::Keys() const {
  std::vector<std::string> keys;
  KeysIn(items, &keys);
  return keys;
}

// --- Group header ----------------------------------------------------------

namespace {

std::wstring CloseCountLabel(const char* label, size_t count) {
  return PhiStrF("sidebar.tabContextMenu.closeWithCount",
                 {PhiStr(label), std::to_wstring(count)});
}

// Rows `before_key` and `after_key`, titled for the tab bar's axis.
void AppendDirectionalCloseRows(const PhiDirectionalCloseRows& rows,
                                const char* before_key,
                                const char* after_key,
                                const char* before_label,
                                const char* after_label,
                                std::vector<PhiMenuItem>& items,
                                bool show_counts = false) {
  if (!rows.show) {
    return;
  }
  PhiMenuItem before = PhiMenuItem::Command(
      before_key, show_counts && !rows.before.empty()
                      ? CloseCountLabel(before_label, rows.before.size())
                      : PhiStr(before_label));
  before.enabled = !rows.before.empty();
  items.push_back(std::move(before));
  PhiMenuItem after = PhiMenuItem::Command(
      after_key, show_counts && !rows.after.empty()
                     ? CloseCountLabel(after_label, rows.after.size())
                     : PhiStr(after_label));
  after.enabled = !rows.after.empty();
  items.push_back(std::move(after));
}

}  // namespace

PhiMenuSpec PhiBuildGroupHeaderMenu(
    const std::vector<PhiMenuColorOption>& colors,
    const PhiDirectionalCloseRows& close_rows) {
  std::vector<PhiMenuItem> swatches;
  swatches.reserve(colors.size());
  for (const PhiMenuColorOption& color : colors) {
    PhiMenuItem item = PhiMenuItem::Command(
        "group.color",
        PhiStr((std::string("tabs.tabGroup.colorName.") + color.name).c_str()));
    item.target.id = color.name;
    item.checked = color.checked;
    swatches.push_back(std::move(item));
  }
  PhiMenuSpec spec;
  // The Mac's "New tab in group" leads (windows-native-ui.md §3.5).
  spec.items.push_back(
      PhiMenuItem::Command("group.newTab", PhiStr("contextMenu.newTabInGroup")));
  spec.items.push_back(
      PhiMenuItem::Command("group.rename", PhiStr("contextMenu.renameGroup")));
  spec.items.push_back(
      PhiMenuItem::Submenu(PhiStr("contextMenu.changeColor"), std::move(swatches)));
  spec.items.push_back(PhiMenuItem::Separator());
  spec.items.push_back(PhiMenuItem::Command("group.ungroup", PhiStr("contextMenu.ungroup")));
  spec.items.push_back(PhiMenuItem::Command("group.close", PhiStr("contextMenu.closeGroup")));
  AppendDirectionalCloseRows(
      close_rows, "group.closeBefore", "group.closeAfter",
      close_rows.horizontal ? "sidebar.tabGroupContextMenu.closeTabsToLeft"
                            : "sidebar.tabGroupContextMenu.closeTabsAbove",
      close_rows.horizontal ? "sidebar.tabGroupContextMenu.closeTabsToRight"
                            : "sidebar.tabGroupContextMenu.closeTabsBelow",
      spec.items);
  return spec;
}

// --- Tab row ---------------------------------------------------------------

namespace {

// The Mac's group block: an ungrouped row may start a group or join one that
// exists; a grouped row may move to another, to a new one, or leave. A
// merged split row takes the same block — the pair moves as one.
void AppendGroupBlock(const PhiTabMenuInputs& in,
                      std::vector<PhiMenuItem>& items) {
  if (!in.grouped) {
    items.push_back(PhiMenuItem::Command("tab.newGroup", PhiStr("contextMenu.newTabGroup")));
    if (!in.groups.empty()) {
      items.push_back(PhiMenuItem::Submenu(
          PhiStr("contextMenu.addToGroup"), ChoiceRows(in.groups, "tab.joinGroup")));
    }
  } else {
    if (!in.groups.empty()) {
      items.push_back(PhiMenuItem::Submenu(
          PhiStr("contextMenu.moveToGroup"), ChoiceRows(in.groups, "tab.joinGroup")));
    }
    items.push_back(
        PhiMenuItem::Command("tab.moveNewGroup", PhiStr("contextMenu.moveToNewGroup")));
    items.push_back(
        PhiMenuItem::Command("tab.leaveGroup", PhiStr("contextMenu.removeFromGroup")));
  }
}

}  // namespace

namespace {

// "<prefix>.mute" / "<prefix>.unmute", after the copy rows.
void AppendMuteRow(const char* prefix,
                   PhiMuteRow mute,
                   std::vector<PhiMenuItem>& items) {
  if (mute == PhiMuteRow::kNone) {
    return;
  }
  const bool unmute = mute == PhiMuteRow::kUnmute;
  items.push_back(PhiMenuItem::Command(
      (std::string(prefix) + (unmute ? ".unmute" : ".mute")).c_str(),
      PhiStr(unmute ? "sidebar.media.unmute" : "sidebar.media.mute")));
}

}  // namespace

PhiMenuSpec PhiBuildTabMultiSelectionMenu(
    const PhiTabMultiSelectionMenuInputs& in) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  items.push_back(PhiMenuItem::Command(
      "multi.duplicate",
      PhiStr("common.tabMultiSelectionContextMenu.duplicateTabsAction")));
  items.push_back(PhiMenuItem::Command(
      "multi.copyLinks",
      PhiStr("common.tabMultiSelectionContextMenu.copyLinksAction")));
  if (in.can_open_as_split) {
    items.push_back(PhiMenuItem::Command(
        "multi.openAsSplit",
        PhiStr("common.tabMultiSelectionContextMenu.openAsSplitAction")));
  }
  items.push_back(PhiMenuItem::Separator());
  if (!in.incognito) {
    // Bookmark writes are unavailable off the record: the whole block goes.
    items.push_back(PhiMenuItem::Command(
        "multi.addToBookmarks",
        PhiStr("common.tabMultiSelectionContextMenu.addToBookmarksAction")));
    std::vector<PhiMenuItem> folder_items =
        ChoiceRows(in.folders, "multi.addToFolder");
    if (!folder_items.empty()) {
      folder_items.push_back(PhiMenuItem::Separator());
    }
    folder_items.push_back(PhiMenuItem::Command(
        "multi.newFolder",
        PhiStr("common.tabMultiSelectionContextMenu.newFolderAction")));
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("common.tabMultiSelectionContextMenu.addToFolderSubmenu"),
        std::move(folder_items)));
    items.push_back(PhiMenuItem::Separator());
  }
  const bool tab_items = in.has_tabs && in.folder_count == 0;
  if (tab_items) {
    items.push_back(PhiMenuItem::Command(
        "multi.newGroup",
        PhiStr("common.tabMultiSelectionContextMenu.addToNewGroupAction")));
    if (!in.groups.empty()) {
      items.push_back(PhiMenuItem::Submenu(
          PhiStr("common.tabMultiSelectionContextMenu.moveToGroupSubmenu"),
          ChoiceRows(in.groups, "multi.joinGroup")));
    }
  }
  if (!in.spaces.empty()) {
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("common.tabMultiSelectionContextMenu.moveToSpaceSubmenu"),
        ChoiceRows(in.spaces, "multi.moveToSpace")));
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("common.tabMultiSelectionContextMenu.cloneToSpaceSubmenu"),
        ChoiceRows(in.spaces, "multi.cloneToSpace")));
  }
  if (tab_items) {
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PhiMenuItem::Command(
        "multi.close",
        PhiStr("common.tabMultiSelectionContextMenu.closeTabsAction")));
    items.push_back(PhiMenuItem::Command(
        "multi.closeOthers",
        PhiStr("common.tabMultiSelectionContextMenu.closeOtherTabsAction")));
  }
  if (in.bookmark_count + in.folder_count > 0) {
    // "Delete N Bookmarks / Folders / Items" (deleteBookmarksTitle).
    const char* family =
        in.bookmark_count == 0
            ? "common.tabMultiSelectionContextMenu.deleteFolders"
        : in.folder_count == 0
            ? "common.tabMultiSelectionContextMenu.deleteBookmarks"
            : "common.tabMultiSelectionContextMenu.deleteItems";
    const int count = in.bookmark_count == 0  ? in.folder_count
                      : in.folder_count == 0 ? in.bookmark_count
                                             : in.bookmark_count + in.folder_count;
    if (!items.empty() && !items.back().separator) {
      items.push_back(PhiMenuItem::Separator());
    }
    items.push_back(
        PhiMenuItem::Command("multi.deleteBookmarks", PhiStrN(family, count)));
  }
  return spec;
}

PhiMenuSpec PhiBuildTabRowMenu(const PhiTabMenuInputs& in) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  if (!in.owner_title.empty()) {
    PhiMenuItem heading;
    heading.label = in.owner_title;
    heading.enabled = false;
    heading.default_item = true;
    items.push_back(std::move(heading));
    items.push_back(PhiMenuItem::Separator());
  }
  // A tab an agent is holding leads with the takeover: it is the action the
  // badge is asking about.
  if (in.agent_driven) {
    items.push_back(PhiMenuItem::Command(
        in.agent_reclaimed ? "tab.handBack" : "tab.takeControl",
        in.agent_reclaimed ? PhiStr("contextMenu.handBackToAgent") : PhiStr("contextMenu.takeControl")));
    items.push_back(PhiMenuItem::Separator());
  }
  if (!in.merged) {
    items.push_back(PersistCommand("tab.pin", PhiStr("contextMenu.pin"), in.incognito));
    items.push_back(PhiMenuItem::Command("tab.duplicate", PhiStr("contextMenu.duplicate")));
    items.push_back(PhiMenuItem::Command("tab.copyUrl", PhiStr("contextMenu.copyLink")));
    AppendMuteRow("tab", in.mute, items);
    items.push_back(PhiMenuItem::Separator());
    if (!in.split_bound) {
      // "Split with Current" pairs this row with the FOCUSED tab; on the
      // focused row itself — or when the focused tab is already split — it
      // becomes "Open as Split", a fresh pane (the Mac's two labels).
      items.push_back(PhiMenuItem::Command(
          in.current_can_pair ? "tab.splitCurrent" : "tab.openAsSplit",
          in.current_can_pair ? PhiStr("contextMenu.splitWithCurrent") : PhiStr("contextMenu.openAsSplit")));
      items.push_back(PhiMenuItem::Separator());
    }
    items.push_back(
        PersistCommand("tab.bookmark", PhiStr("contextMenu.addToBookmarks"), in.incognito));
    // "Add to Folder": this Space's bookmark folders in outline order,
    // nesting indented, then a fresh folder — the Mac's addToFolder submenu.
    // Nothing persists from incognito.
    if (in.bookmark_folders) {
      std::vector<PhiMenuItem> folder_items =
          ChoiceRows(in.folders, "tab.addToFolder");
      if (!folder_items.empty()) {
        folder_items.push_back(PhiMenuItem::Separator());
      }
      folder_items.push_back(
          PhiMenuItem::Command("tab.newFolder", PhiStr("contextMenu.newFolder")));
      items.push_back(
          PhiMenuItem::Submenu(PhiStr("contextMenu.addToFolder"), std::move(folder_items)));
    }
    items.push_back(PhiMenuItem::Separator());
    AppendGroupBlock(in, items);
    items.push_back(PhiMenuItem::Separator());
    // Move/Clone to Space — the Mac's cross-Space submenus (the tab's own
    // Space skipped; nothing persists from incognito).
    if (!in.spaces.empty()) {
      items.push_back(PhiMenuItem::Submenu(
          PhiStr("contextMenu.moveToSpace"), ChoiceRows(in.spaces, "tab.moveToSpace")));
      items.push_back(PhiMenuItem::Submenu(
          PhiStr("contextMenu.cloneToSpace"), ChoiceRows(in.spaces, "tab.cloneToSpace")));
      items.push_back(PhiMenuItem::Separator());
    }
  } else if (in.pane_count > 2) {
    // A merged row of three or four panes (the Mac's wider split menu): a
    // copy row per pane, the FOCUSED pane moves one slot whichever pane the
    // menu opened on (Mac `153044b1`), and the split converts, dissolves
    // (Remove from Split, Mac `80bd9bdb`) or closes whole. No Reverse Panes
    // — that is a pair's.
    items.push_back(PersistCommand("tab.pin", PhiStr("contextMenu.pinSplit"), in.incognito));
    items.push_back(PhiMenuItem::Command("tab.duplicate", PhiStr("contextMenu.duplicateSplit")));
    for (int pane = 0; pane < in.pane_count; ++pane) {
      PhiMenuItem copy = PhiMenuItem::Command(
          "tab.copyPane",
          PhiStrF("sidebar.tabContextMenu.copyPaneURLAtPosition",
                  {std::to_wstring(pane + 1)}));
      copy.target.id = std::to_string(pane);
      items.push_back(std::move(copy));
    }
    AppendMuteRow("tab", in.mute, items);
    items.push_back(PhiMenuItem::Separator());
    PhiMenuItem back = PhiMenuItem::Command(
        "tab.movePaneBack",
        PhiStr(in.split_stacked ? "sidebar.tabContextMenu.movePaneUp"
                                : "sidebar.tabContextMenu.movePaneLeft"));
    // Neither moves without a focused pane in the split, nor in a stored
    // split.
    back.enabled = !in.split_stored && in.pane > 0;
    items.push_back(std::move(back));
    PhiMenuItem forward = PhiMenuItem::Command(
        "tab.movePaneForward",
        PhiStr(in.split_stacked ? "sidebar.tabContextMenu.movePaneDown"
                                : "sidebar.tabContextMenu.movePaneRight"));
    forward.enabled =
        !in.split_stored && in.pane >= 0 && in.pane + 1 < in.pane_count;
    items.push_back(std::move(forward));
    items.push_back(PhiMenuItem::Command("tab.convertSplit",
                                         in.split_stacked
                                             ? PhiStr("contextMenu.convertToHorizontalSplit")
                                             : PhiStr("contextMenu.convertToVerticalSplit")));
    PhiMenuItem remove = PhiMenuItem::Command(
        "tab.removeSplit", PhiStr("contextMenu.removeFromSplit"));
    remove.enabled = !in.split_stored;
    items.push_back(std::move(remove));
    items.push_back(PhiMenuItem::Command(
        "tab.closeSplit", PhiStr("sidebar.tabContextMenu.closeSplit")));
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PersistCommand("tab.bookmark", PhiStr("contextMenu.addSplitToBookmarks"),
                                   in.incognito));
    items.push_back(PhiMenuItem::Separator());
    AppendGroupBlock(in, items);
    items.push_back(PhiMenuItem::Separator());
  } else {
    // The merged split row: every action operates on the pair.
    items.push_back(PersistCommand("tab.pin", PhiStr("contextMenu.pinSplit"), in.incognito));
    items.push_back(PhiMenuItem::Command("tab.duplicate", PhiStr("contextMenu.duplicateSplit")));
    items.push_back(PhiMenuItem::Command(
        "tab.copyLeft", PhiStr(in.split_stacked ? "contextMenu.copyTopURL"
                                               : "contextMenu.copyLeftURL")));
    items.push_back(PhiMenuItem::Command(
        "tab.copyRight", PhiStr(in.split_stacked ? "contextMenu.copyBottomURL"
                                                : "contextMenu.copyRightURL")));
    AppendMuteRow("tab", in.mute, items);
    items.push_back(PhiMenuItem::Separator());
    // The Mac's "Reverse Panes": swap the two sides of this split.
    PhiMenuItem reverse = PhiMenuItem::Command(
        "tab.reversePanes", PhiStr("contextMenu.reversePanes"));
    reverse.enabled = !in.split_stored;
    items.push_back(std::move(reverse));
    // The Mac's convert item, labelled by where it takes you: a side-by-side
    // pair offers the stacked arrangement and vice versa.
    items.push_back(PhiMenuItem::Command("tab.convertSplit",
                                         in.split_stacked
                                             ? PhiStr("contextMenu.convertToHorizontalSplit")
                                             : PhiStr("contextMenu.convertToVerticalSplit")));
    PhiMenuItem remove = PhiMenuItem::Command(
        "tab.removeSplit", PhiStr("contextMenu.removeFromSplit"));
    remove.enabled = !in.split_stored;
    items.push_back(std::move(remove));
    items.push_back(PhiMenuItem::Command(
        "tab.closeSplit", PhiStr("sidebar.tabContextMenu.closeSplit")));
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PersistCommand("tab.bookmark", PhiStr("contextMenu.addSplitToBookmarks"),
                                   in.incognito));
    items.push_back(PhiMenuItem::Separator());
    // The pair groups as one: both panes join (or leave) together, as the
    // Mac's per-tab group block does for a split member.
    AppendGroupBlock(in, items);
    items.push_back(PhiMenuItem::Separator());
  }
  // Chrome's "Move tab to new window" (§3.5): the row (a split's pair
  // together) detaches into a fresh window of the same profile.
  items.push_back(
      PhiMenuItem::Command("tab.moveToNewWindow", PhiStr("contextMenu.moveToNewWindow")));
  items.push_back(PhiMenuItem::Separator());
  if (!in.merged) {
    PhiMenuItem close =
        PhiMenuItem::Command("tab.close", PhiStr("contextMenu.close"));
    if (in.active) {
      close.shortcut = L"Ctrl+W";
    }
    items.push_back(std::move(close));
  } else if (!in.split_stored && in.pane >= 0) {
    items.push_back(PhiMenuItem::Command(
        "tab.closeActivePane", PhiStr("sidebar.tabContextMenu.closeActivePane")));
  }
  PhiMenuItem others = PhiMenuItem::Command(
      "tab.closeOthers",
      in.other_count
          ? CloseCountLabel("contextMenu.closeOtherTabs", in.other_count)
          : PhiStr("contextMenu.closeOtherTabs"));
  others.enabled = in.other_count != 0;
  items.push_back(std::move(others));
  AppendDirectionalCloseRows(
      in.close_rows, "tab.closeBefore", "tab.closeAfter",
      in.close_rows.horizontal ? "sidebar.tabContextMenu.closeTabsToLeft"
                               : "sidebar.tabContextMenu.closeTabsAbove",
      in.close_rows.horizontal ? "sidebar.tabContextMenu.closeTabsToRight"
                               : "sidebar.tabContextMenu.closeTabsBelow",
      items, /*show_counts=*/true);
  return spec;
}

// --- Pinned cell -----------------------------------------------------------

namespace {

// The copy rows of a split: Left and Right for a pair, one numbered row per
// pane for three or four (the Mac's copyPaneURLAtPosition). `prefix` is the
// menu's own ("tab", "pin", "bm"); a numbered row carries its pane in the
// target id.
void AppendSplitCopyRows(const char* prefix,
                         int pane_count,
                         bool stacked,
                         std::vector<PhiMenuItem>& items) {
  const std::string base(prefix);
  if (pane_count <= 2) {
    items.push_back(PhiMenuItem::Command((base + ".copyLeft").c_str(),
                                         PhiStr(stacked ? "contextMenu.copyTopURL"
                                                        : "contextMenu.copyLeftURL")));
    items.push_back(PhiMenuItem::Command((base + ".copyRight").c_str(),
                                         PhiStr(stacked ? "contextMenu.copyBottomURL"
                                                        : "contextMenu.copyRightURL")));
    return;
  }
  for (int pane = 0; pane < pane_count; ++pane) {
    PhiMenuItem copy = PhiMenuItem::Command(
        (base + ".copyPane").c_str(),
        PhiStrF("sidebar.tabContextMenu.copyPaneURLAtPosition",
                {std::to_wstring(pane + 1)}));
    copy.target.id = std::to_string(pane);
    items.push_back(std::move(copy));
  }
}

}  // namespace

PhiMenuSpec PhiBuildPinnedCellMenu(const PhiPinnedMenuInputs& in) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  items.push_back(PhiMenuItem::Command("pin.open", PhiStr("contextMenu.open")));
  items.push_back(PhiMenuItem::Command(
      "pin.duplicate", in.split_cell ? PhiStr("contextMenu.duplicateSplit") : PhiStr("contextMenu.duplicate")));
  if (in.split_cell) {
    AppendSplitCopyRows("pin", in.pane_count, in.horizontal, items);
  } else {
    items.push_back(PhiMenuItem::Command("pin.copyUrl", PhiStr("contextMenu.copyLink")));
  }
  AppendMuteRow("pin", in.mute, items);
  items.push_back(PhiMenuItem::Command("pin.rename", PhiStr("contextMenu.rename")));
  // Mac 91740002: a single pin can wear an icon or emoji of its own.
  if (!in.split_cell) {
    items.push_back(PhiMenuItem::Command(
        "pin.changeIcon",
        PhiStr("sidebar.pinnedTabContextMenu.changeIcon")));
    if (in.custom_icon) {
      items.push_back(PhiMenuItem::Command(
          "pin.resetIcon", PhiStr("common.iconPicker.reset")));
    }
  }
  // The Mac's Edit…: the pin's address (a split pin keeps its panes).
  // With it, "Replace URL with Current Page" (the Mac's `0d8342c4`): the
  // two share a submenu, and the second only saves; "Replace URL and Title"
  // joins them when the page's title would change the name (68ff87a9).
  if (!in.split_cell) {
    PhiMenuItem replace = PhiMenuItem::Command(
        "pin.replaceUrl",
        PhiStr("sidebar.pinnedTabContextMenu.replaceSavedURL"));
    replace.enabled = in.can_replace_url;
    std::vector<PhiMenuItem> edit;
    edit.push_back(PhiMenuItem::Command("pin.editUrl", PhiStr("contextMenu.editURL")));
    edit.push_back(std::move(replace));
    if (in.can_replace_url && in.can_replace_title) {
      edit.push_back(PhiMenuItem::Command(
          "pin.replaceUrlTitle",
          PhiStr("sidebar.pinnedTabContextMenu.replaceSavedURLAndTitle")));
    }
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("sidebar.pinnedTabContextMenu.editSubmenu"), std::move(edit)));
  }
  if (in.split_cell) {
    // The Mac's split editor: every pane's name and address in one dialog.
    items.push_back(
        PhiMenuItem::Command("pin.editSplit", PhiStr("contextMenu.editURL")));
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PhiMenuItem::Command("pin.convertSplit",
                                         in.horizontal
                                             ? PhiStr("contextMenu.convertToHorizontalSplit")
                                             : PhiStr("contextMenu.convertToVerticalSplit")));
  }
  items.push_back(PhiMenuItem::Separator());
  items.push_back(PhiMenuItem::Command(
      "pin.unpin", in.split_cell ? PhiStr("contextMenu.unpinSplit") : PhiStr("contextMenu.unpin")));
  items.push_back(PhiMenuItem::Separator());
  PhiMenuItem close = PhiMenuItem::Command("pin.close", PhiStr("contextMenu.close"));
  close.enabled = in.open;
  items.push_back(std::move(close));
  return spec;
}

// --- Bookmark row ----------------------------------------------------------

PhiMenuSpec PhiBuildBookmarkBarAreaMenu(bool incognito) {
  PhiMenuSpec spec;
  spec.items.push_back(
      PersistCommand("bar.newRootFolder", PhiStr("contextMenu.newFolder"), incognito));
  return spec;
}

PhiMenuSpec PhiBuildBookmarkRowMenu(const PhiBookmarkMenuInputs& in) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  if (!in.folder) {
    // The Mac's wording, and no "Open as Split" on a split bookmark: it is
    // a pair already (PHI-2540 #115, #116).
    items.push_back(PhiMenuItem::Command(
        "bm.open", PhiStr("sidebar.bookmarkContextMenu.openInNewTabAction")));
    if (!in.split_row) {
      items.push_back(PhiMenuItem::Command(
          "bm.openSplit",
          PhiStr("common.tabMultiSelectionContextMenu.openAsSplitAction")));
    }
    if (in.split_row) {
      AppendSplitCopyRows("bm", in.pane_count, in.horizontal, items);
    } else {
      items.push_back(PhiMenuItem::Command("bm.copyUrl", PhiStr("contextMenu.copyLink")));
    }
    AppendMuteRow("bm", in.mute, items);
  }
  items.push_back(PhiMenuItem::Command("bm.rename", PhiStr("contextMenu.rename")));
  if (!in.folder && !in.split_row) {
    // The Mac's Edit…, with "Replace URL with Current Page" (and "…URL and
    // Title…") beside it.
    PhiMenuItem replace = PhiMenuItem::Command(
        "bm.replaceUrl", PhiStr("sidebar.bookmarkContextMenu.replaceSavedURL"));
    replace.enabled = in.can_replace_url;
    std::vector<PhiMenuItem> edit;
    edit.push_back(PhiMenuItem::Command("bm.editUrl", PhiStr("contextMenu.editURL")));
    edit.push_back(std::move(replace));
    if (in.can_replace_url && in.can_replace_title) {
      edit.push_back(PhiMenuItem::Command(
          "bm.replaceUrlTitle",
          PhiStr("sidebar.bookmarkContextMenu.replaceSavedURLAndTitle")));
    }
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("sidebar.bookmarkContextMenu.editSubmenu"), std::move(edit)));
  }
  if (in.split_row) {
    items.push_back(
        PhiMenuItem::Command("bm.editSplit", PhiStr("contextMenu.editURL")));
    items.push_back(PhiMenuItem::Command("bm.convertSplit",
                                         in.horizontal
                                             ? PhiStr("contextMenu.convertToHorizontalSplit")
                                             : PhiStr("contextMenu.convertToVerticalSplit")));
  }
  if (in.folder) {
    // The Mac's folder menu: Rename, then the icon picker.
    items.push_back(PhiMenuItem::Command("bm.changeIcon", PhiStr("contextMenu.changeIcon")));
    items.push_back(
        PhiMenuItem::Command("bm.newFolder", PhiStr("contextMenu.newNestedFolder")));
  }
  // The Mac's af7e1d2c: a copy right below the row, after Edit on a
  // bookmark and after New Nested Folder on a folder.
  items.push_back(PhiMenuItem::Command(
      "bm.duplicate", PhiStr("sidebar.bookmarkContextMenu.duplicateAction")));
  // Move/Clone to Space — the Mac's appendSpaceTransferMenuItems, leaf rows
  // only (a folder's subtree stays where it is).
  if (!in.folder && !in.spaces.empty()) {
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("contextMenu.moveToSpace"), ChoiceRows(in.spaces, "bm.moveToSpace")));
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("contextMenu.cloneToSpace"), ChoiceRows(in.spaces, "bm.cloneToSpace")));
  }
  items.push_back(PhiMenuItem::Separator());
  items.push_back(PhiMenuItem::Command(
      "bm.remove", in.folder ? PhiStr("contextMenu.deleteFolder") : PhiStr("contextMenu.delete")));
  return spec;
}

std::wstring PhiReplacementPageTitle(const std::wstring& page_title,
                                     const std::wstring& saved_title,
                                     const std::wstring& url) {
  constexpr wchar_t kSpace[] = L" \t\r\n";
  const size_t first = page_title.find_first_not_of(kSpace);
  if (first == std::wstring::npos) {
    return std::wstring();
  }
  const std::wstring text =
      page_title.substr(first, page_title.find_last_not_of(kSpace) - first + 1);
  if (text == saved_title || text == url) {
    return std::wstring();
  }
  // Chromium's display title of an untitled page can drop the scheme, the
  // user info, "www." and a bare root slash.
  std::wstring rest;
  for (const wchar_t* scheme : {L"http://", L"https://"}) {
    const std::wstring_view prefix(scheme);
    if (url.size() >= prefix.size() &&
        std::equal(prefix.begin(), prefix.end(), url.begin(),
                   [](wchar_t a, wchar_t b) { return a == ::towlower(b); })) {
      rest = url.substr(prefix.size());
    }
  }
  if (rest.empty()) {
    return text;
  }
  const size_t host_end = rest.find_first_of(L"/?#");
  if (const size_t at = rest.substr(0, host_end).rfind(L'@');
      at != std::wstring::npos) {
    rest.erase(0, at + 1);
  }
  if (rest.size() >= 1 && rest.back() == L'/' &&
      rest.find_first_of(L"/?#") == rest.size() - 1) {
    rest.pop_back();  // Only the root slash, with no query or fragment.
  }
  auto matches = [&text](std::wstring address) {
    if (text == address) {
      return true;
    }
    for (size_t at = address.find(L"%20"); at != std::wstring::npos;
         at = address.find(L"%20", at + 1)) {
      address.replace(at, 3, L" ");
    }
    return text == address;
  };
  if (matches(rest) ||
      (rest.compare(0, 4, L"www.") == 0 && matches(rest.substr(4)))) {
    return std::wstring();
  }
  return text;
}

// --- The tab area ----------------------------------------------------------

PhiMenuSpec PhiBuildTabAreaMenu(const PhiTabAreaMenuInputs& in) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  if (in.space_only) {
    // The pip's menu (§5.4): the Space block without its leading separator
    // and without the "New Space" row (the "+" pip and the switcher do that).
    PhiTabAreaMenuInputs rest = in;
    rest.space_only = false;
    rest.bottom_buttons = false;
    rest.toolbar_chat_offered = false;
    PhiMenuSpec full = PhiBuildTabAreaMenu(rest);
    bool past_layout = false;
    for (PhiMenuItem& item : full.items) {
      if (item.key == "area.renameSpace") {
        past_layout = true;
      }
      if (past_layout) {
        items.push_back(std::move(item));
      }
    }
    return spec;
  }
  if (in.space_root) {
    PhiTabAreaMenuInputs rest = in;
    rest.space_root = false;
    rest.bottom_buttons = false;
    rest.toolbar_chat_offered = false;
    PhiMenuSpec full = PhiBuildTabAreaMenu(rest);
    bool in_space_block = false;
    for (PhiMenuItem& item : full.items) {
      if (item.key == "area.newSpace") {
        in_space_block = true;
        items.push_back(PhiMenuItem::Separator());
      }
      const bool lead = item.key == "area.newTab" ||
                        (item.key == "area.newRootFolder" && !in.incognito);
      if (lead || (in_space_block && item.key != "area.setTheme")) {
        items.push_back(std::move(item));
      }
    }
    return spec;
  }
  items.push_back(PhiMenuItem::Command("area.newTab", PhiStr("contextMenu.newTab")));
  // Greyed with nothing to reopen and always off the record (PHI-2273).
  PhiMenuItem reopen =
      PhiMenuItem::Command("area.reopen", PhiStr("contextMenu.reopenClosedTab"));
  reopen.enabled = in.can_reopen && !in.incognito;
  items.push_back(std::move(reopen));
  items.push_back(PhiMenuItem::Separator());
  items.push_back(
      PersistCommand("area.newRootFolder", PhiStr("contextMenu.newFolder"), in.incognito));
  PhiMenuItem bookmark_all =
      PersistCommand("area.bookmarkAll", PhiStr("contextMenu.bookmarkAllTabs"), in.incognito);
  // Two different disabled states: incognito greys the row off the record,
  // an empty tab list only makes it inert.
  bookmark_all.enabled = !in.incognito && in.can_bookmark_all;
  bookmark_all.grey_when_disabled = in.incognito;
  items.push_back(std::move(bookmark_all));
  items.push_back(PhiMenuItem::Separator());
  const struct {
    const char* id;
    PhiLayoutMode mode;
    const wchar_t* label;
  } kLayouts[] = {
      // The Mac's order, as the app menu and Settings ▸ Appearance.
      {"balanced", PhiLayoutMode::kBalanced, PhiStr("oobe.layoutSelection.balancedOption")},
      {"performance", PhiLayoutMode::kPerformance, PhiStr("oobe.layoutSelection.performanceOption")},
      {"comfortable", PhiLayoutMode::kComfortable, PhiStr("oobe.layoutSelection.comfortableOption")},
  };
  std::vector<PhiMenuItem> layouts;
  for (const auto& entry : kLayouts) {
    PhiMenuItem item = PhiMenuItem::Command("area.layout", entry.label);
    item.target.id = entry.id;
    item.checked = in.mode == entry.mode;
    layouts.push_back(std::move(item));
  }
  items.push_back(PhiMenuItem::Submenu(PhiStr("contextMenu.layout"), std::move(layouts)));
  if (in.bottom_buttons) {
    struct HeaderEntry { const char* id; const char* label; bool shown; bool offered; };
    const HeaderEntry entries[] = {
      {"back", "common.tabAreaContextMenu.topButtons.back", in.header_back, in.mode == PhiLayoutMode::kPerformance},
      {"forward", "common.tabAreaContextMenu.topButtons.forward", in.header_forward, in.mode == PhiLayoutMode::kPerformance},
      {"reload", "common.tabAreaContextMenu.topButtons.reload", in.header_reload, in.mode == PhiLayoutMode::kPerformance},
      {"search", "common.tabAreaContextMenu.topButtons.searchTabs", in.header_search, in.mode == PhiLayoutMode::kBalanced},
      {"sidebar", "common.tabAreaContextMenu.topButtons.sidebarToggle", in.header_sidebar, true},
    };
    std::vector<PhiMenuItem> buttons;
    for (const auto& entry : entries) {
      if (!entry.offered) continue;
      PhiMenuItem item = PhiMenuItem::Command("area.headerButton", PhiStr(entry.label));
      item.target.id = entry.id;
      item.checked = entry.shown;
      buttons.push_back(std::move(item));
    }
    items.push_back(PhiMenuItem::Submenu(PhiStr("common.tabAreaContextMenu.topButtonsSubmenu"), std::move(buttons)));
  }
  // The menu's last entry either way.
  const auto append_bottom_buttons = [&] {
    if (in.toolbar_chat_offered) {
      PhiMenuItem chat = PhiMenuItem::Command(
          "area.toolbarButton",
          PhiStr("common.tabAreaContextMenu.bottomButtons.chat"));
      chat.target.id = "chat";
      chat.checked = in.top_chat;
      std::vector<PhiMenuItem> buttons;
      buttons.push_back(std::move(chat));
      items.push_back(PhiMenuItem::Separator());
      items.push_back(PhiMenuItem::Submenu(
          PhiStr("common.tabAreaContextMenu.toolbarButtonsSubmenu"),
          std::move(buttons)));
      return;
    }
    if (!in.bottom_buttons) {
      return;
    }
    const struct {
      const char* id;
      const char* label;
      bool shown;
      bool offered;
    } kButtons[] = {
        {"profile", "common.tabAreaContextMenu.bottomButtons.profile",
         in.bottom_profile, true},
        {"downloads", "common.tabAreaContextMenu.bottomButtons.downloads",
         in.bottom_downloads, true},
        {"archive", "common.tabAreaContextMenu.bottomButtons.archive",
         in.bottom_archive, true},
        {"feedback", "common.tabAreaContextMenu.bottomButtons.feedback",
         in.bottom_feedback, true},
        {"chat", "common.tabAreaContextMenu.bottomButtons.chat",
         in.bottom_chat, in.bottom_chat_offered},
    };
    std::vector<PhiMenuItem> buttons;
    for (const auto& entry : kButtons) {
      if (!entry.offered) {
        continue;
      }
      PhiMenuItem item =
          PhiMenuItem::Command("area.bottomButton", PhiStr(entry.label));
      item.target.id = entry.id;
      item.checked = entry.shown;
      buttons.push_back(std::move(item));
    }
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PhiMenuItem::Submenu(
        PhiStr("common.tabAreaContextMenu.bottomButtonsSubmenu"),
        std::move(buttons)));
  };
  if (in.incognito && !in.incognito_space) {
    // Incognito shells have no Spaces: the active-Space block never appears.
    append_bottom_buttons();
    return spec;
  }
  // The active Space's own theme and profile, in the Mac's order
  // (appendActiveSpaceMenuItems): rename, icon, theme, profile, delete.
  //
  // Change Profile — the Mac's radio list. Re-binding respawns the Space's
  // window, which the default Space's cannot be, so its rows read the
  // binding out but stay disabled.
  std::vector<PhiMenuItem> profiles;
  for (const PhiMenuChoice& profile : in.profiles) {
    PhiMenuItem item = PhiMenuItem::Command("area.profile", profile.label);
    item.target.id = profile.id;
    item.target.text = profile.label;
    item.checked = profile.id == in.active_profile;
    item.enabled = in.can_reprofile;
    profiles.push_back(std::move(item));
  }
  if (profiles.empty()) {
    PhiMenuItem none;
    none.label = PhiStr("menuBar.noProfiles");
    none.enabled = false;
    profiles.push_back(std::move(none));
  }
  // The way to a second profile starts where the profile is chosen, even
  // when the only entry is the current one (PHI-2540 #51).
  profiles.push_back(PhiMenuItem::Separator());
  profiles.push_back(PhiMenuItem::Command(
      "area.newProfile", PhiStr("appMenu.newProfile")));
  items.push_back(PhiMenuItem::Separator());
  items.push_back(PhiMenuItem::Command("area.newSpace", PhiStr("contextMenu.newSpace")));
  // An Incognito Space keeps the generated name and the fixed-dark theme.
  PhiMenuItem rename =
      PhiMenuItem::Command("area.renameSpace", PhiStr("contextMenu.renameSpace"));
  rename.enabled = !in.incognito_space;
  items.push_back(std::move(rename));
  // The Mac's tab-area wording: "Change Space Icon…", "Edit Theme…".
  items.push_back(
      PhiMenuItem::Command("area.changeIcon", PhiStr("app.tabAreaMenu.changeIcon")));
  // Edit theme… opens the Mac's editor panel (swatch row + saturation
  // slider) rather than a list of theme names.
  PhiMenuItem theme = PhiMenuItem::Command(
      "area.setTheme", PhiStr("app.activeSpaceContextMenu.themeSubmenuTitle"));
  theme.enabled = !in.incognito_space;
  items.push_back(std::move(theme));
  items.push_back(PhiMenuItem::Submenu(
      PhiStr("app.activeSpaceContextMenu.profileSubmenuTitle"),
      std::move(profiles)));
  PhiMenuItem del =
      PhiMenuItem::Command("area.deleteSpace", PhiStr("contextMenu.deleteSpace"));
  del.enabled = in.can_delete_space;
  items.push_back(std::move(del));
  if (in.incognito_space) {
    // The Incognito Space's own end (asked first by the shell).
    items.push_back(PhiMenuItem::Separator());
    items.push_back(PhiMenuItem::Command(
        "area.closeIncognitoSpace",
        PhiStr("app.spacesMenu.closeActiveIncognitoSpace")));
  }
  append_bottom_buttons();
  return spec;
}

// --- The Spaces strip ------------------------------------------------------

PhiMenuSpec PhiBuildAgentChipMenu() {
  PhiMenuSpec spec;
  spec.items.push_back(PhiMenuItem::Command("agent.finish", PhiStr("contextMenu.finishTask")));
  return spec;
}

PhiMenuSpec PhiBuildSpaceSwitcherMenu(const std::vector<PhiMenuChoice>& spaces,
                                      const std::vector<PhiMenuChoice>& agents,
                                      const std::string& watched_agent,
                                      const std::string& active_space,
                                      bool with_new_space,
                                      bool with_new_profile) {
  PhiMenuSpec spec;
  spec.items = ChoiceRows(spaces, "space.switch");
  for (PhiMenuItem& item : spec.items) {
    if (item.target.id == active_space) {
      // Bold (the default item) marks the active Space: a row with a bitmap
      // shows no check mark.
      item.checked = true;
      item.default_item = true;
    }
  }
  if (!agents.empty()) {
    // The agent Spaces after the user's, past a rule, as the strip groups
    // them — the compact pip's only road to watch mode.
    spec.items.push_back(PhiMenuItem::Separator());
    std::vector<PhiMenuItem> rows = ChoiceRows(agents, "agent.watch");
    for (PhiMenuItem& item : rows) {
      if (item.target.id == watched_agent) {
        item.checked = true;
        item.default_item = true;
      }
      spec.items.push_back(std::move(item));
    }
  }
  if (!with_new_space) {
    return spec;
  }
  // "New Space…" after a rule, wearing the plus (the Mac's spaceSwitcherMenu
  // newSpaceItem): it opens the create form — inline in a docked sidebar,
  // else in the standalone window.
  spec.items.push_back(PhiMenuItem::Separator());
  PhiMenuItem new_space = PhiMenuItem::Command("space.new", PhiStr("contextMenu.newSpace"));
  new_space.glyph = L"\uE710";  // MDL2 Add.
  spec.items.push_back(std::move(new_space));
  if (!with_new_profile) {
    return spec;
  }
  // The Mac's create panel offers a fresh Profile for the new Space; here it
  // is the second row (profile creation is asynchronous — the Space follows
  // once the profile exists).
  spec.items.push_back(PhiMenuItem::Command(
      "space.newWithProfile", PhiStr("contextMenu.newSpaceWithNewProfile")));
  return spec;
}

// --- The sidebar's profile button ------------------------------------------

PhiMenuSpec PhiBuildProfileMenu(const PhiProfileMenuInputs& in) {
  // The Mac's populateProfileMenu, row for row. The chords arrive resolved
  // (a rebindable command shows the user's binding, as the ⋯ menu does)
  // rather than from the decor table, which only knows the defaults.
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  const auto row = [&](const char* key, const char* label_key,
                       const std::wstring& chord) {
    PhiMenuItem item = PhiMenuItem::Command(key, PhiStr(label_key));
    item.shortcut = chord;
    items.push_back(std::move(item));
  };
  row("profile.downloads", "profile.menu.downloads", in.downloads_chord);
  row("profile.bookmarks", "profile.menu.bookmarks", in.bookmarks_chord);
  row("profile.extensions", "profile.menu.extensions", in.extensions_chord);
  items.push_back(PhiMenuItem::Separator());
  row("profile.newTab", "profile.menu.newTab", in.new_tab_chord);
  row("profile.newIncognitoSpace", "profile.menu.newIncognitoSpace",
      in.new_incognito_space_chord);
  row("profile.newIncognitoWindow", "profile.menu.newIncognitoWindow",
      in.new_incognito_window_chord);
  items.push_back(PhiMenuItem::Separator());
  row("profile.settings", "profile.menu.settings", in.settings_chord);
  if (kPhiSupportsAuthentication && !in.signed_in) {
    // Guest Mode / signed out: the Mac's trailing Sign in (its
    // supportsAuthentication && !isAuthenticated).
    row("profile.signIn", "profile.menu.signIn", std::wstring());
  }
  return spec;
}

// --- The omnibox field -----------------------------------------------------

PhiMenuSpec PhiBuildOmniboxFieldMenu(bool has_selection,
                                     bool has_text,
                                     bool clipboard_text,
                                     bool can_undo) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  if (clipboard_text) {
    items.push_back(PhiMenuItem::Command("edit.pasteAndGo",
                                         PhiStr("contextMenu.edit.pasteAndGo")));
    items.push_back(PhiMenuItem::Separator());
  }
  PhiMenuItem undo = PhiMenuItem::Command("edit.undo", PhiStr("contextMenu.edit.undo"));
  undo.enabled = can_undo;
  items.push_back(std::move(undo));
  items.push_back(PhiMenuItem::Separator());
  PhiMenuItem cut = PhiMenuItem::Command("edit.cut", PhiStr("contextMenu.edit.cut"));
  cut.enabled = has_selection;
  items.push_back(std::move(cut));
  PhiMenuItem copy = PhiMenuItem::Command("edit.copy", PhiStr("contextMenu.edit.copy"));
  copy.enabled = has_selection;
  items.push_back(std::move(copy));
  PhiMenuItem paste = PhiMenuItem::Command("edit.paste", PhiStr("contextMenu.edit.paste"));
  paste.enabled = clipboard_text;
  items.push_back(std::move(paste));
  PhiMenuItem erase = PhiMenuItem::Command("edit.delete", PhiStr("contextMenu.edit.delete"));
  erase.enabled = has_selection;
  items.push_back(std::move(erase));
  items.push_back(PhiMenuItem::Separator());
  PhiMenuItem all = PhiMenuItem::Command("edit.selectAll", PhiStr("contextMenu.edit.selectAll"));
  all.enabled = has_text;
  items.push_back(std::move(all));
  return spec;
}

// --- The address bar's site menu ------------------------------------------

PhiMenuSpec PhiBuildSiteMenu(const PhiSiteMenuInputs& in) {
  PhiMenuSpec spec;
  std::vector<PhiMenuItem>& items = spec.items;
  std::vector<PhiMenuItem> settings;
  settings.push_back(PhiMenuItem::Command(
      "site.clearCache", PhiStr("browser.addressBarMenu.clearCacheAction")));
  settings.push_back(PhiMenuItem::Command(
      "site.clearCookies", PhiStr("browser.addressBarMenu.clearCookiesAction")));
  settings.push_back(PhiMenuItem::Separator());
  settings.push_back(PhiMenuItem::Command(
      "site.moreSettings",
      PhiStr("browser.addressBarMenu.openBrowserSettingsAction")));
  PhiMenuItem settings_item = PhiMenuItem::Submenu(
      PhiStr("browser.addressBarMenu.siteSettingsAction"), std::move(settings));
  settings_item.glyph = L"\uE713";  // MDL2 Settings, the Mac's gearshape.
  items.push_back(std::move(settings_item));
  if (in.content_blocking_row) {
    // The page picks the rule set up on its next load (the shell reloads).
    PhiMenuItem blocking = PhiMenuItem::Command(
        "site.contentBlocking",
        PhiStr("browser.addressBarMenu.contentBlocking.toggle"));
    blocking.glyph = fluent::kShield;
    blocking.checked = in.content_blocking_on;
    items.push_back(std::move(blocking));
  }
  if (!in.adaptive_site.empty()) {
    // The Mac's submenu: On / Off for every website, and with it on a check
    // item that leaves this website out.
    std::vector<PhiMenuItem> tint;
    PhiMenuItem on = PhiMenuItem::Command(
        "site.adaptiveTint.on",
        PhiStr("browser.addressBarMenu.adaptiveDarkMode.on"));
    on.checked = in.adaptive_on;
    tint.push_back(std::move(on));
    PhiMenuItem off = PhiMenuItem::Command(
        "site.adaptiveTint.off",
        PhiStr("browser.addressBarMenu.adaptiveDarkMode.off"));
    off.checked = !in.adaptive_on;
    tint.push_back(std::move(off));
    if (in.adaptive_on) {
      tint.push_back(PhiMenuItem::Separator());
      PhiMenuItem site = PhiMenuItem::Command(
          "site.adaptiveTint.site",
          PhiStr("browser.addressBarMenu.adaptiveDarkMode.turnOffForSite"));
      site.checked = in.adaptive_site_off;
      tint.push_back(std::move(site));
    }
    PhiMenuItem adaptive = PhiMenuItem::Submenu(
        PhiStr("browser.addressBarMenu.adaptiveDarkMode.title"),
        std::move(tint));
    adaptive.glyph = fluent::kColor;
    items.push_back(std::move(adaptive));
  }
  items.push_back(PhiMenuItem::Separator());
  PhiMenuItem full_url = PhiMenuItem::Command(
      "site.showFullUrl", PhiStr("browser.addressBarMenu.showFullURLToggle"));
  full_url.checked = in.always_show_url_path;
  items.push_back(std::move(full_url));
  if (!in.security.empty()) {
    // The Mac's status row: a lock when the connection is secure, the red
    // error mark (a danger row) for anything else; a click opens the
    // certificate when the page has one.
    items.push_back(PhiMenuItem::Separator());
    const bool secure = in.security == "secure";
    const char* label =
        secure                         ? "browser.addressBarMenu.security.secureStatus"
        : in.security == "partial"     ? "browser.addressBarMenu.security.partiallySecureStatus"
        : in.security == "insecure"    ? "browser.addressBarMenu.security.notSecureStatus"
                                       : "browser.addressBarMenu.security.unknownStatus";
    items.push_back(PhiMenuItem::Command(
        secure ? "site.security" : "site.securityWarning", PhiStr(label)));
  }
  return spec;
}

// --- The bookmark bar ------------------------------------------------------

namespace {

void AppendBookmarkNodes(const std::vector<PhiMenuBookmarkNode>& rows,
                         size_t skip,
                         int depth,
                         size_t* leaves,
                         std::vector<PhiMenuItem>* into) {
  size_t at = 0;
  for (const PhiMenuBookmarkNode& row : rows) {
    if (at++ < skip || *leaves >= 200) {
      continue;
    }
    if (row.folder) {
      if (depth >= 4) {
        continue;
      }
      std::vector<PhiMenuItem> children;
      AppendBookmarkNodes(row.children, 0, depth + 1, leaves, &children);
      into->push_back(PhiMenuItem::Submenu(row.title, std::move(children)));
    } else if (!row.url.empty()) {
      ++*leaves;
      PhiMenuItem item = PhiMenuItem::Command("bar.open", row.title);
      item.target.id = row.guid;
      item.target.url = row.url;
      into->push_back(std::move(item));
    }
  }
}

}  // namespace

PhiMenuSpec PhiBuildBookmarkBarMenu(
    const std::vector<PhiMenuBookmarkNode>& roots,
    size_t skip_first) {
  PhiMenuSpec spec;
  size_t leaves = 0;
  AppendBookmarkNodes(roots, skip_first, 0, &leaves, &spec.items);
  return spec;
}

// --- Showing one -----------------------------------------------------------

#if defined(_WIN32)

namespace {

// The Fluent decorations by KEY (docs/windows-native-ui.md §3.5): the
// chord in the right column, the destructive rows in red, an icon on the
// primary rows. Kept out of the pure builders so the host test pins the
// order alone; the painter reads them from the row.
struct RowDecor {
  const char* key;
  const wchar_t* shortcut;
  bool danger;
  const wchar_t* icon;
};
constexpr RowDecor kRowDecor[] = {
    {"area.newTab", L"Ctrl+T", false, fluent::kAdd},
    {"area.reopen", L"Ctrl+Shift+T", false, fluent::kClock},
    {"area.newRootFolder", nullptr, false, fluent::kFolder},
    {"area.bookmarkAll", L"Ctrl+Shift+D", false, fluent::kFavoriteStar},
    {"area.newSpace", nullptr, false, fluent::kAdd},
    {"area.renameSpace", nullptr, false, fluent::kRename},
    {"area.changeIcon", nullptr, false, fluent::kEmoji},
    {"area.setTheme", nullptr, false, fluent::kColor},
    {"area.deleteSpace", nullptr, true, fluent::kDelete},
    {"space.new", nullptr, false, fluent::kAdd},
    {"tab.pin", nullptr, false, fluent::kPin},
    {"tab.duplicate", nullptr, false, fluent::kCopy},
    {"tab.copyUrl", L"Ctrl+Shift+C", false, fluent::kLink},
    {"site.security", nullptr, false, fluent::kLock},
    {"site.securityWarning", nullptr, true, fluent::kStatusError},
    {"tab.moveToNewWindow", nullptr, false, fluent::kOpenInNewWindow},
    {"edit.undo", L"Ctrl+Z", false, fluent::kUndo},
    {"edit.cut", L"Ctrl+X", false, fluent::kCut},
    {"edit.copy", L"Ctrl+C", false, fluent::kCopy},
    {"edit.paste", L"Ctrl+V", false, fluent::kPaste},
    {"edit.pasteAndGo", nullptr, false, fluent::kGo},
    {"edit.delete", nullptr, false, nullptr},
    {"edit.selectAll", L"Ctrl+A", false, nullptr},
    {"tab.bookmark", L"Ctrl+D", false, fluent::kFavoriteStar},
    {"tab.close", nullptr, false, fluent::kCancel},
    {"tab.closeActivePane", L"Ctrl+W", false, fluent::kCancel},
    {"tab.closeOthers", nullptr, false, nullptr},
    {"multi.duplicate", nullptr, false, fluent::kCopy},
    {"multi.copyLinks", L"Ctrl+Shift+C", false, fluent::kLink},
    {"multi.addToBookmarks", nullptr, false, fluent::kFavoriteStar},
    {"multi.close", L"Ctrl+W", false, fluent::kCancel},
    {"multi.deleteBookmarks", nullptr, true, fluent::kDelete},
    {"tab.closeBefore", nullptr, false, nullptr},
    {"tab.closeAfter", nullptr, false, nullptr},
    {"tab.removeSplit", nullptr, false, nullptr},
    {"pin.open", nullptr, false, fluent::kOpenInNewWindow},
    {"pin.copyUrl", nullptr, false, fluent::kLink},
    {"pin.rename", nullptr, false, fluent::kRename},
    {"pin.unpin", nullptr, false, fluent::kUnpin},
    {"pin.close", L"Ctrl+W", false, fluent::kCancel},
    {"bm.open", nullptr, false, fluent::kOpenInNewWindow},
    {"bm.copyUrl", nullptr, false, fluent::kLink},
    {"bm.rename", nullptr, false, fluent::kRename},
    {"bm.changeIcon", nullptr, false, fluent::kEmoji},
    {"bm.newFolder", nullptr, false, fluent::kFolder},
    {"bm.duplicate", nullptr, false, fluent::kCopy},
    {"bm.remove", nullptr, true, fluent::kDelete},
    {"bar.newRootFolder", nullptr, false, fluent::kFolder},
    {"bar.open", nullptr, false, fluent::kGlobe},
    {"group.rename", nullptr, false, fluent::kRename},
    {"group.ungroup", nullptr, false, nullptr},
    {"group.close", nullptr, true, fluent::kCancel},
    {"group.closeBefore", nullptr, false, nullptr},
    {"group.closeAfter", nullptr, false, nullptr},
    {"agent.finish", nullptr, true, nullptr},
    {"feedback.open", L"Enter", false, fluent::kOpenFile},
    {"feedback.reveal", nullptr, false, fluent::kOpenFolder},
    {"feedback.remove", L"Del", true, fluent::kDelete},
    // The profile button's rows wear the ⋯ menu's icons for the same
    // commands; their chords come resolved on the row (PhiBuildProfileMenu).
    {"profile.downloads", nullptr, false, fluent::kDownload},
    {"profile.bookmarks", nullptr, false, fluent::kFavoriteStar},
    {"profile.extensions", nullptr, false, fluent::kPuzzle},
    {"profile.newTab", nullptr, false, fluent::kAdd},
    {"profile.newIncognitoSpace", nullptr, false, fluent::kIncognito},
    {"profile.newIncognitoWindow", nullptr, false, fluent::kIncognito},
    {"profile.settings", nullptr, false, fluent::kSettings},
    {"profile.signIn", nullptr, false, fluent::kContact},
};

const RowDecor* DecorFor(const std::string& key) {
  for (const RowDecor& decor : kRowDecor) {
    if (key == decor.key) {
      return &decor;
    }
  }
  return nullptr;
}

// Flattens the spec into an HMENU of owner-drawn rows, numbering the
// actionable rows from 1 so TPM_RETURNCMD's answer indexes `actions`
// directly. Submenus are owned by their parent, so the caller destroys
// exactly one handle; the rows live in `store` for the loop.
bool AppendSpec(HMENU menu,
                const std::vector<PhiMenuItem>& items,
                std::vector<const PhiMenuItem*>* actions,
                PhiMenuRowStore* store) {
  for (const PhiMenuItem& item : items) {
    if (item.separator) {
      store->AppendSeparator(menu);
      continue;
    }
    if (item.submenu) {
      HMENU sub = ::CreatePopupMenu();
      if (!sub) {
        return false;
      }
      if (!AppendSpec(sub, item.items, actions, store)) {
        ::DestroyMenu(sub);
        return false;
      }
      PhiMenuRow* row = store->AppendSubmenu(menu, sub, item.label);
      row->height_dip = 32;
      row->picture = item.glyph;
      continue;
    }
    // A label-only row (the "no profiles" placeholder) carries no key and
    // takes id 0, which TrackPopupMenu can never return.
    UINT id = 0;
    if (!item.key.empty()) {
      actions->push_back(&item);
      id = static_cast<UINT>(actions->size());
    }
    PhiMenuRow* row = store->AppendCommand(menu, id, item.label, nullptr,
                                           item.enabled);
    row->height_dip = 32;
    row->picture = item.glyph;
    row->favicon = item.favicon;
    row->favicon_width = item.favicon_width;
    row->favicon_height = item.favicon_height;
    row->hint = item.hint;
    row->shortcut = item.shortcut;
    if (!item.hint.empty()) {
      // A two-line row (the switcher, §5.3): 40 dip in a 300 dip flyout.
      row->height_dip = 40;
      row->min_width_dip = 300;
    }
    if (const RowDecor* decor = DecorFor(item.key)) {
      if (decor->shortcut && row->shortcut.empty()) {
        row->shortcut = decor->shortcut;
      }
      row->danger = decor->danger;
      if (decor->icon) {
        row->icon = decor->icon;
      }
    }
    UINT state = item.enabled ? MFS_ENABLED : MFS_DISABLED;
    if (!item.enabled && !item.grey_when_disabled) {
      // Inert but not greyed: the design retires that state — a disabled
      // row reads disabled (docs/windows-native-ui.md §3.5).
      state = MFS_DISABLED;
    }
    if (item.checked) {
      state |= MFS_CHECKED;
    }
    if (item.default_item) {
      state |= MFS_DEFAULT;
    }
    MENUITEMINFOW info = {sizeof(info)};
    info.fMask = MIIM_STATE;
    info.fState = state;
    ::SetMenuItemInfoW(menu, ::GetMenuItemCount(menu) - 1, TRUE, &info);
  }
  return true;
}

}  // namespace

PhiMenuAction PhiRunPopupMenu(const PhiMenuSpec& spec,
                              const PhiPopupMenuRequest& request) {
  PhiMenuAction action;
  if (!request.owner) {
    return action;
  }
  HMENU menu = ::CreatePopupMenu();
  if (!menu) {
    return action;
  }
  // Pointers into `spec`, which outlives the loop: the SPEC is a value the
  // caller built from a snapshot, so nothing here reaches into a rebuildable
  // cache (docs/architecture-review.md §3.1 principle 4).
  std::vector<const PhiMenuItem*> actions;
  PhiMenuRowStore rows;
  const bool built = AppendSpec(menu, spec.items, &actions, &rows);
  UINT chosen = 0;
  if (built) {
    if (request.palette) {
      PhiMenuApplyTheme(menu, *request.palette);
    }
    // The nested loop: a PhiModalScope, so the coordinator parks pipe verbs
    // and the shell parks its own close until the menu is down.
    PhiModalScope modal;
    chosen = static_cast<UINT>(PhiTrackPopupMenu(
        menu, request.align | TPM_RETURNCMD, request.x, request.y, 0,
        request.owner, nullptr));
  }
  ::DestroyMenu(menu);  // Owns every submenu it was given.
  if (chosen >= 1 && chosen <= actions.size()) {
    const PhiMenuItem* item = actions[chosen - 1];
    action.key = item->key;
    action.target = item->target;
  }
  return action;
}

#endif  // defined(_WIN32)

}  // namespace phi_client
