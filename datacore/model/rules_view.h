// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_RULES_VIEW_H_
#define DATACORE_MODEL_RULES_VIEW_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// One URL rule (phi_host.proto RuleRow).
struct RuleView {
  enum class Target { kDefaultSpace, kSpace, kKiosk, kIncognito };
  std::string id;
  std::string host;
  std::optional<std::string> path_prefix;
  Target target = Target::kDefaultSpace;
  std::string space;  // kSpace: the Space's ID.
  bool ask = false;
  // Its index among the rules of its target, from 0 (DC data_read.rs: "A
  // rule's sort_order is its index among the live rules of its target").
  int64_t sort_order = 0;

  bool operator==(const RuleView&) const = default;
};

// The RULES family in the snapshot's order: grouped by target, each group in
// its order.
struct RulesView {
  std::vector<RuleView> rules;
  // Rows left out: no target.
  size_t dropped = 0;

  bool operator==(const RulesView&) const = default;
};

RulesView FromSnapshot(const host_v1::RulesSnapshot& snapshot);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_RULES_VIEW_H_
