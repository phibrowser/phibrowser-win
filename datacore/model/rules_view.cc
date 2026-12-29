// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/rules_view.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <variant>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

namespace {

// The rule's target, false when the row names none.
bool TargetOf(const host_v1::RuleRow& row, RuleView* rule) {
  if (!row.target) {
    return false;
  }
  switch (row.target->kind.index()) {
    case host_v1::RuleTarget::kDefaultSpace:
      rule->target = RuleView::Target::kDefaultSpace;
      return true;
    case host_v1::RuleTarget::kSpace:
      rule->target = RuleView::Target::kSpace;
      rule->space = std::get<host_v1::RuleTarget::kSpace>(row.target->kind);
      return true;
    case host_v1::RuleTarget::kKiosk:
      rule->target = RuleView::Target::kKiosk;
      return true;
    case host_v1::RuleTarget::kIncognito:
      rule->target = RuleView::Target::kIncognito;
      return true;
    default:
      return false;
  }
}

}  // namespace

RulesView FromSnapshot(const host_v1::RulesSnapshot& snapshot) {
  RulesView view;
  // How many rules of each target came before (the snapshot lists each
  // target's group in its order).
  std::map<std::pair<RuleView::Target, std::string>, int64_t> seen;
  for (const host_v1::RuleRow& row : snapshot.rules) {
    RuleView rule;
    if (!TargetOf(row, &rule)) {
      ++view.dropped;
      continue;
    }
    rule.id = row.id;
    rule.host = row.host;
    rule.path_prefix = row.path_prefix;
    rule.ask = row.ask;
    rule.sort_order = seen[{rule.target, rule.space}]++;
    view.rules.push_back(std::move(rule));
  }
  return view;
}

}  // namespace phi_datacore::model
