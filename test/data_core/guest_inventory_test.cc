#include "client/phi_data_core_guest_inventory.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
int main() {
  std::vector<GuestInventoryRecord> a{{"pins", "1", std::string("a\0b", 3)},
                                      {"spaces", "2", "payload"}};
  auto b = a;
  std::swap(b[0], b[1]);
  assert(GuestInventoriesEqual(a, b));
  b[0].payload = "changed";
  assert(!GuestInventoriesEqual(a, b));
  b = a; b.pop_back(); assert(!GuestInventoriesEqual(a, b));
  b = a; b[1].key = "other"; assert(!GuestInventoriesEqual(a, b));
  b = a; b[1] = b[0]; assert(!GuestInventoriesEqual(b, b));
  b = a; b[0].key.clear(); assert(!GuestInventoriesEqual(b, b));
  b = a; b[0].family = std::string("a\0b", 3); assert(!GuestInventoriesEqual(b, b));
  b = a; b[0].payload = std::string(64 * 1024 * 1024, 'x'); assert(!GuestInventoriesEqual(b, b));
  assert(!GuestInventoriesEqual({}, {}));
  std::puts("PASS guest inventory comparison");
}
