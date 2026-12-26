// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_PINS_VIEW_H_
#define DATACORE_MODEL_PINS_VIEW_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "datacore/codec/host_v1.h"
#include "datacore/model/owner.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// One Pin (phi_host.proto PinRow): the columns a reader shows, and those a
// later write or the image cache needs (revision, the image flags).
struct PinView {
  std::string id;
  OwnerKey owner;
  std::string title;
  std::string url;
  // The custom icon (SetPinIcon); "" for none, which shows the favicon.
  std::string icon;
  // The other Pin of a pair of the same owner and its layout; "" for none,
  // and when the row named a partner that is not a Pin of its owner naming
  // it back (no dangling link).
  std::string partner;
  std::string layout;
  // The members of a split of three or four panes, in pane order; empty for
  // a Pin alone, for a pair, and when the split is not whole in the snapshot
  // (a member missing, of another owner, or listing other members: each row
  // is then a Pin alone, with no layout).
  std::vector<std::string> panes;
  bool needs_metadata = false;
  bool image_primary = false;
  bool image_secondary = false;
  int64_t revision = 0;

  bool operator==(const PinView&) const = default;
};

// The PINS family: the scope, its generation (every Pin command names it),
// a pending scope request, and each owner's Pins in display order: the
// snapshot's order (index, then ID), with the other members of a pair or of a
// split of three or four moved right after its first member, in snapshot
// order (DC AccountSession.swift gridUnit, pinToBookmark).
struct PinsView {
  host_v1::PinScope scope = host_v1::PinScope::kUnspecified;
  int64_t scope_generation = 0;
  std::optional<host_v1::PendingPinScope> pending;
  std::map<OwnerKey, std::vector<PinView>> by_owner;
  // Rows left out: no owner.
  size_t dropped = 0;

  bool operator==(const PinsView&) const = default;

  // |owner|'s Pins in display order; empty for an owner without any.
  const std::vector<PinView>& Of(const OwnerKey& owner) const;
  // The Pin |id| under any owner (its owner is PinView.owner); null when no
  // owner lists it.
  const PinView* Find(const std::string& id) const;
};

PinsView FromSnapshot(const host_v1::PinsSnapshot& snapshot);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_PINS_VIEW_H_
