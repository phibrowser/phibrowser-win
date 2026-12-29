// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_archive_admission.h"
#include <cassert>
#include <cstdio>

int main() {
  using phi_client::PhiArchiveAdmission;
  PhiArchiveAdmission gate;
  assert(gate.accepting());
  auto outer = gate.Observe();
  auto nested = gate.Observe();
  outer.reset();
  assert(!gate.BeginHandoff());
  nested.reset();
  {
    auto guard = gate.BeginHandoff();
    assert(guard && !gate.accepting() && !gate.BeginHandoff());
    auto observer = gate.Observe();
    assert(!gate.accepting());
  }
  assert(gate.accepting());
  auto guard = gate.BeginHandoff();
  assert(guard);
  gate.Retire();
  guard.reset();
  assert(!gate.accepting() && !gate.BeginHandoff());
  auto retired = gate.BeginHandoff(true);
  assert(retired && !gate.BeginHandoff(true));
  assert(!gate.Activate(std::make_shared<PhiArchiveAdmission::Token>()));
  assert(gate.Activate(retired) && !gate.accepting());
  retired.reset();
  assert(gate.accepting());
  {
    PhiArchiveAdmission other;
    guard = other.BeginHandoff();
  }
  guard.reset();
  std::puts("PASS archive admission, nested observers, retirement and teardown");
}
