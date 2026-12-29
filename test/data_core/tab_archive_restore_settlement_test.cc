#include "client/phi_tab_archive_restore_settlement.h"
#include <cassert>
#include <cstdio>

int main() {
  phi_client::PhiTabArchiveRestoreSettlement pending;
  int attempts = 0;
  auto remove = [&](const std::vector<std::string>& ids) {
    assert(ids == std::vector<std::string>({"one", "two"}));
    return ++attempts == 2;
  };
  assert(!pending.Persist(remove));
  pending.Latch({"one", "two"}, {"one", "two"}, "");
  assert(!pending.Persist(remove));
  assert(pending.dispatched && pending.succeeded.size() == 2);
  assert(pending.Persist(remove));
  assert(attempts == 2);
  phi_client::PhiTabArchiveRestoreSettlement partial;
  partial.Latch({}, {}, "history.error.unavailable");
  bool empty_committed = false;
  assert(partial.Persist([&](const auto& ids) { empty_committed = ids.empty(); return true; }));
  assert(empty_committed && attempts == 2 && !partial.error.empty());
  std::puts("PASS archive restore settlement: removal retry without redispatch");
}
