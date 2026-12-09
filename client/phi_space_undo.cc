// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_space_undo.h"

#include <algorithm>

#include "client/phi_sidebar_model.h"

namespace phi_client {

namespace {

// The fields a gesture can change; favicons and sync bookkeeping are not
// compared (a favicon arriving later is no gesture).
bool SameRow(const PhiRow& a, const PhiRow& b) {
  if (a.type != b.type || a.title != b.title || a.url != b.url ||
      a.profile_id != b.profile_id || a.space_id != b.space_id ||
      a.parent_guid != b.parent_guid || a.url_b != b.url_b ||
      a.title_b != b.title_b || a.icon != b.icon || a.layout != b.layout ||
      a.more.size() != b.more.size()) {
    return false;
  }
  for (size_t i = 0; i < a.more.size(); ++i) {
    if (a.more[i].url != b.more[i].url || a.more[i].title != b.more[i].title) {
      return false;
    }
  }
  return true;
}

std::map<std::string, std::vector<std::string>> ChildOrders(
    const std::map<std::string, PhiRow>& rows) {
  std::map<std::string, std::vector<std::pair<int, std::string>>> by_parent;
  for (const auto& [guid, row] : rows) {
    by_parent[PhiUndoParentKey(row)].push_back({row.index, guid});
  }
  std::map<std::string, std::vector<std::string>> orders;
  for (auto& [parent, children] : by_parent) {
    std::sort(children.begin(), children.end());
    std::vector<std::string>& order = orders[parent];
    for (const auto& child : children) {
      order.push_back(child.second);
    }
  }
  return orders;
}

// The ids of `a` that are in the longest common subsequence of `a` and `b`.
std::set<int> CommonOrder(const std::vector<int>& a, const std::vector<int>& b) {
  const size_t n = a.size();
  const size_t m = b.size();
  std::vector<std::vector<int>> lcs(n + 1, std::vector<int>(m + 1, 0));
  for (size_t i = n; i-- > 0;) {
    for (size_t j = m; j-- > 0;) {
      lcs[i][j] = a[i] == b[j] ? lcs[i + 1][j + 1] + 1
                               : std::max(lcs[i + 1][j], lcs[i][j + 1]);
    }
  }
  std::set<int> common;
  for (size_t i = 0, j = 0; i < n && j < m;) {
    if (a[i] == b[j]) {
      common.insert(a[i]);
      ++i;
      ++j;
    } else if (lcs[i + 1][j] >= lcs[i][j + 1]) {
      ++i;
    } else {
      ++j;
    }
  }
  return common;
}

template <typename Map, typename Key>
Key Follow(const Map& map, Key key) {
  // A chain is short; the bound only guards a cycle.
  for (int hops = 0; hops < 64; ++hops) {
    const auto it = map.find(key);
    if (it == map.end() || it->second == key) {
      break;
    }
    key = it->second;
  }
  return key;
}

template <typename Map, typename Key>
void Alias(Map& map, const Key& old, const Key& now) {
  Key at = old;
  for (int hops = 0; hops < 64 && at != now; ++hops) {
    const auto it = map.find(at);
    const Key next = it == map.end() ? at : it->second;
    map[at] = now;
    if (next == at) {
      break;
    }
    at = next;
  }
}

}  // namespace

std::string PhiUndoParentKey(const PhiRow& row) {
  if (row.type == PhiRowType::kPinnedTab) {
    return "p|" + row.profile_id + "|" + row.space_id;
  }
  return "b|" + row.space_id + "|" + row.parent_guid;
}

int PhiUndoDelta::RowsAdded() const {
  int added = 0;
  for (const auto& [guid, row] : rows_after) {
    const auto before = rows_before.find(guid);
    added += row && (before == rows_before.end() || !before->second) ? 1 : 0;
  }
  return added;
}

int PhiUndoDelta::RowsRemoved() const {
  int removed = 0;
  for (const auto& [guid, row] : rows_before) {
    const auto after = rows_after.find(guid);
    removed += row && (after == rows_after.end() || !after->second) ? 1 : 0;
  }
  return removed;
}

PhiUndoDelta PhiDiffUndoState(const PhiUndoState& before,
                              const PhiUndoState& after) {
  PhiUndoDelta delta;
  // Rows.
  std::set<std::string> guids;
  for (const auto& [guid, row] : before.rows) {
    guids.insert(guid);
  }
  for (const auto& [guid, row] : after.rows) {
    guids.insert(guid);
  }
  for (const std::string& guid : guids) {
    const auto b = before.rows.find(guid);
    const auto a = after.rows.find(guid);
    const bool in_b = b != before.rows.end();
    const bool in_a = a != after.rows.end();
    if (in_b && in_a && SameRow(b->second, a->second)) {
      continue;
    }
    delta.rows_before[guid] =
        in_b ? std::optional<PhiRow>(b->second) : std::nullopt;
    delta.rows_after[guid] =
        in_a ? std::optional<PhiRow>(a->second) : std::nullopt;
  }
  const auto orders_b = ChildOrders(before.rows);
  const auto orders_a = ChildOrders(after.rows);
  std::set<std::string> parents;
  for (const auto& [parent, order] : orders_b) {
    parents.insert(parent);
  }
  for (const auto& [parent, order] : orders_a) {
    parents.insert(parent);
  }
  for (const std::string& parent : parents) {
    const auto b = orders_b.find(parent);
    const auto a = orders_a.find(parent);
    const std::vector<std::string> empty;
    const std::vector<std::string>& ob = b == orders_b.end() ? empty : b->second;
    const std::vector<std::string>& oa = a == orders_a.end() ? empty : a->second;
    // Any difference: a reorder, or a row added or removed among siblings
    // (the replay then puts the siblings back around it as well).
    std::vector<std::string> kb;
    std::vector<std::string> ka;
    const std::set<std::string> sb(ob.begin(), ob.end());
    const std::set<std::string> sa(oa.begin(), oa.end());
    for (const std::string& guid : ob) {
      if (sa.count(guid)) {
        kb.push_back(guid);
      }
    }
    for (const std::string& guid : oa) {
      if (sb.count(guid)) {
        ka.push_back(guid);
      }
    }
    if (kb != ka || ob != oa) {
      delta.order_before[parent] = ob;
      delta.order_after[parent] = oa;
    }
  }
  // Tabs.
  std::set<int64_t> browsers;
  for (const auto& [browser, strip] : before.strips) {
    browsers.insert(browser);
  }
  for (const auto& [browser, strip] : after.strips) {
    browsers.insert(browser);
  }
  // Where each tab is on each side.
  std::map<int, const PhiUndoTab*> where_b;
  std::map<int, const PhiUndoTab*> where_a;
  std::map<int, int64_t> browser_b;
  std::map<int, int64_t> browser_a;
  for (const auto& [browser, strip] : before.strips) {
    for (const PhiUndoTab& tab : strip.tabs) {
      where_b[tab.id] = &tab;
      browser_b[tab.id] = browser;
    }
  }
  for (const auto& [browser, strip] : after.strips) {
    for (const PhiUndoTab& tab : strip.tabs) {
      where_a[tab.id] = &tab;
      browser_a[tab.id] = browser;
    }
  }
  std::set<int64_t> changed_browsers;
  const PhiUndoStrip none;
  for (const int64_t browser : browsers) {
    const auto b = before.strips.find(browser);
    const auto a = after.strips.find(browser);
    const PhiUndoStrip& sb = b == before.strips.end() ? none : b->second;
    const PhiUndoStrip& sa = a == after.strips.end() ? none : a->second;
    std::vector<int> ib;
    std::vector<int> ia;
    for (const PhiUndoTab& tab : sb.tabs) {
      ib.push_back(tab.id);
    }
    for (const PhiUndoTab& tab : sa.tabs) {
      ia.push_back(tab.id);
    }
    const std::set<int> common = CommonOrder(ib, ia);
    bool changed = false;
    const auto note = [&](int id) {
      delta.tabs.insert(id);
      changed = true;
    };
    for (const PhiUndoTab& tab : sb.tabs) {
      const auto other = where_a.find(tab.id);
      if (other == where_a.end() || browser_a[tab.id] != browser ||
          !common.count(tab.id) || other->second->group_id != tab.group_id ||
          other->second->tag != tab.tag) {
        note(tab.id);
      }
    }
    for (const PhiUndoTab& tab : sa.tabs) {
      if (!where_b.count(tab.id) || browser_b[tab.id] != browser ||
          !common.count(tab.id)) {
        note(tab.id);
      }
    }
    for (const phi_framework::GroupSnapshot& group : sb.groups) {
      for (const phi_framework::GroupSnapshot& later : sa.groups) {
        if (later.id == group.id &&
            (later.title != group.title || later.color != group.color)) {
          delta.groups.insert(group.id);
          changed = true;
        }
      }
    }
    if (changed) {
      changed_browsers.insert(browser);
    }
  }
  for (const int64_t browser : changed_browsers) {
    const auto b = before.strips.find(browser);
    const auto a = after.strips.find(browser);
    delta.strips_before[browser] = b == before.strips.end() ? none : b->second;
    delta.strips_after[browser] = a == after.strips.end() ? none : a->second;
  }
  return delta;
}

std::string PhiUndoIds::Row(const std::string& guid) const {
  return Follow(rows, guid);
}

int PhiUndoIds::Tab(int id) const {
  return Follow(tabs, id);
}

std::string PhiUndoIds::Group(const std::string& id) const {
  return Follow(groups, id);
}

void PhiUndoIds::AliasRow(const std::string& old, const std::string& now) {
  Alias(rows, old, now);
}

void PhiUndoIds::AliasTab(int old, int now) {
  Alias(tabs, old, now);
}

void PhiUndoIds::AliasGroup(const std::string& old, const std::string& now) {
  Alias(groups, old, now);
}

std::string PhiUndoIds::Tag(const std::string& tag) const {
  SidebarTag parsed;
  if (!ParseTag(tag, &parsed)) {
    return tag;
  }
  return TagForPane(Row(parsed.guid), parsed.pane);
}

}  // namespace phi_client
