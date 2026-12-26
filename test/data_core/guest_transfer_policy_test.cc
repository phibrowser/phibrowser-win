#include "client/phi_guest_transfer_policy.h"
#include <cassert>
#include <cstdio>
int main() {
  using phi_client::GuestTransferBlocked;
  assert(!GuestTransferBlocked(false, true));
  assert(!GuestTransferBlocked(false, false));
  assert(!GuestTransferBlocked(true, true));
  assert(GuestTransferBlocked(true, false));
  std::puts("PASS guest transfer route policy: non-legacy guest transfer blocked");
}
