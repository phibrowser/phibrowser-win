// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_tab_archive_close_policy.h"

#include <cassert>
#include <cstdio>

int main() {
  using phi_client::PhiTabArchiveClosePolicy;
  int commits = 0;
  int removals = 0;
  PhiTabArchiveClosePolicy closed(1);
  auto commit = [&] { return ++commits == 2; };
  auto remove = [&] { ++removals; return true; };
  assert(!closed.Settle(false, false, 1, commit, remove));
  assert(!closed.Settle(true, false, 1, commit, remove));
  assert(!closed.Settle(true, true, 2, commit, remove));
  assert(closed.Settle(false, true, 1, commit, remove));
  assert(commits == 2 && removals == 0);

  commits = removals = 0;
  PhiTabArchiveClosePolicy refused(3);
  auto successful_commit = [&] { ++commits; return true; };
  auto flaky_remove = [&] { return ++removals == 2; };
  assert(!refused.Settle(false, true, 3, successful_commit, flaky_remove));
  assert(!refused.Settle(true, true, 4, successful_commit, flaky_remove));
  assert(refused.Settle(true, true, 3, successful_commit, flaky_remove));
  assert(commits == 0 && removals == 2);
  std::puts("PASS archive close retry: latched outcomes, failed writes and wrong-generation refusal");
}
