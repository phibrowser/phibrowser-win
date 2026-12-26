// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_GUEST_INVENTORY_H_
#define PHI_DATA_CORE_GUEST_INVENTORY_H_
#include <string>
#include <vector>

namespace phi_client::data_core {
// Canonical bytes supplied by a future snapshot/import implementation. The
// family and key identify a logical record; payload includes every field whose
// preservation is required. This type defines neither the set of families nor
// their encoding: both sides must use the same versioned canonical schema.
struct GuestInventoryRecord {
  std::string family, key, payload;
};
// Compares two complete inventories without assuming input order. Rejects
// empty inputs, duplicates and bounded-resource violations. Equality alone is not evidence
// that either inventory is complete, frozen, durable, or from the intended
// store; those properties must be established independently by the backend.
bool GuestInventoriesEqual(const std::vector<GuestInventoryRecord>& source,
                           const std::vector<GuestInventoryRecord>& destination);
}
#endif
