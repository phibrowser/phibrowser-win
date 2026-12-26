// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/pins_view.h"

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

// Whether the split of three or four |pin| lists is whole in |rows|: every
// member is one of them and lists the same members (a unit arriving in parts
// is not, phi_host.proto PinRow.panes).
bool WholeUnit(const PinView& pin,
               const std::vector<PinView>& rows,
               const std::map<std::string, size_t>& at) {
  const std::set<std::string> members(pin.panes.begin(), pin.panes.end());
  if (members.size() != pin.panes.size() || !members.count(pin.id)) {
    return false;
  }
  for (const std::string& member : members) {
    const auto found = at.find(member);
    if (found == at.end()) {
      return false;
    }
    const std::vector<std::string>& listed = rows[found->second].panes;
    if (std::set<std::string>(listed.begin(), listed.end()) != members) {
      return false;
    }
  }
  return true;
}

// |rows| (one owner's, in snapshot order) in display order: each unit at its
// first member's place, its other members right after it in snapshot order
// (DC AccountSession.swift gridUnit(of:)). A unit is a pair (two Pins naming
// each other as partner) or a whole split of three or four (WholeUnit); a
// partner or a list that does not form one is dropped with the layout, and
// the row is a Pin alone.
std::vector<PinView> DisplayOrder(std::vector<PinView> rows) {
  std::map<std::string, size_t> at;
  for (size_t i = 0; i < rows.size(); ++i) {
    at.emplace(rows[i].id, i);
  }
  // Each row's unit: the indices of its members in snapshot order, empty
  // for a Pin alone.
  std::vector<std::vector<size_t>> unit(rows.size());
  for (size_t i = 0; i < rows.size(); ++i) {
    std::set<size_t> members;
    if (!rows[i].panes.empty()) {
      if (WholeUnit(rows[i], rows, at)) {
        for (const std::string& member : rows[i].panes) {
          members.insert(at.at(member));
        }
      }
    } else if (const auto partner = at.find(rows[i].partner);
               !rows[i].partner.empty() && partner != at.end() &&
               rows[partner->second].partner == rows[i].id &&
               rows[partner->second].panes.empty()) {
      members = {i, partner->second};
    }
    unit[i].assign(members.begin(), members.end());
  }
  for (size_t i = 0; i < rows.size(); ++i) {
    if (unit[i].empty()) {
      rows[i].partner.clear();
      rows[i].panes.clear();
      rows[i].layout.clear();
    }
  }
  std::vector<PinView> ordered;
  ordered.reserve(rows.size());
  std::vector<bool> taken(rows.size(), false);
  for (size_t i = 0; i < rows.size(); ++i) {
    if (taken[i]) {
      continue;
    }
    if (unit[i].empty()) {
      unit[i] = {i};
    }
    for (const size_t member : unit[i]) {
      if (!taken[member]) {
        taken[member] = true;
        ordered.push_back(std::move(rows[member]));
      }
    }
  }
  return ordered;
}

}  // namespace

const std::vector<PinView>& PinsView::Of(const OwnerKey& owner) const {
  static const std::vector<PinView>* const kNone = new std::vector<PinView>();
  const auto found = by_owner.find(owner);
  return found == by_owner.end() ? *kNone : found->second;
}

const PinView* PinsView::Find(const std::string& id) const {
  for (const auto& [owner, pins] : by_owner) {
    for (const PinView& pin : pins) {
      if (pin.id == id) {
        return &pin;
      }
    }
  }
  return nullptr;
}

PinsView FromSnapshot(const host_v1::PinsSnapshot& snapshot) {
  PinsView view;
  view.scope = snapshot.scope;
  view.scope_generation = snapshot.scope_generation;
  view.pending = snapshot.pending;
  std::map<OwnerKey, std::vector<PinView>> rows;
  for (const host_v1::PinRow& row : snapshot.pins) {
    std::optional<OwnerKey> owner =
        row.owner ? OwnerOf(*row.owner) : std::nullopt;
    if (!owner) {
      ++view.dropped;
      continue;
    }
    PinView pin;
    pin.id = row.id;
    pin.owner = *owner;
    pin.title = row.title;
    pin.url = row.url;
    pin.icon = row.icon.value_or(std::string());
    pin.partner = row.partner.value_or(std::string());
    pin.layout = row.layout.value_or(std::string());
    pin.panes = row.panes;
    pin.needs_metadata = row.needs_metadata;
    pin.image_primary = row.image_primary;
    pin.image_secondary = row.image_secondary;
    pin.revision = row.revision;
    rows[*owner].push_back(std::move(pin));
  }
  for (auto& [owner, pins] : rows) {
    view.by_owner.emplace(owner, DisplayOrder(std::move(pins)));
  }
  return view;
}

}  // namespace phi_datacore::model
