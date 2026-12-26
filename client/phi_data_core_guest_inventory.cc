// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_guest_inventory.h"
#include <algorithm>
#include <cstddef>
#include <tuple>

namespace phi_client::data_core {
namespace {
constexpr size_t kMaxRecords = 100000;
constexpr size_t kMaxIdentityBytes = 16384;
constexpr size_t kMaxTotalBytes = 64 * 1024 * 1024;
using Record = GuestInventoryRecord;
bool IdentityLess(const Record* a, const Record* b) {
  return std::tie(a->family, a->key) < std::tie(b->family, b->key);
}
bool Index(const std::vector<Record>& records, std::vector<const Record*>* index) {
  if (records.size() > kMaxRecords) return false;
  size_t total = 0;
  index->reserve(records.size());
  for (const auto& r : records) {
    if (r.family.empty() || r.key.empty() || r.family.size() > kMaxIdentityBytes ||
        r.key.size() > kMaxIdentityBytes || r.family.find('\0') != std::string::npos ||
        r.key.find('\0') != std::string::npos) return false;
    for (size_t n : {r.family.size(), r.key.size(), r.payload.size()}) {
      if (n > kMaxTotalBytes - total) return false;
      total += n;
    }
    index->push_back(&r);
  }
  std::sort(index->begin(), index->end(), IdentityLess);
  for (size_t i = 1; i < index->size(); ++i)
    if (!IdentityLess((*index)[i - 1], (*index)[i])) return false;
  return true;
}
}
bool GuestInventoriesEqual(const std::vector<GuestInventoryRecord>& source,
                           const std::vector<GuestInventoryRecord>& destination) {
  // An empty comparison has no independent completeness witness. Do not
  // turn it into evidence that a guest transfer succeeded.
  if (source.empty() || source.size() != destination.size()) return false;
  std::vector<const Record*> a, b;
  if (!Index(source, &a) || !Index(destination, &b)) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i]->family != b[i]->family || a[i]->key != b[i]->key ||
        a[i]->payload != b[i]->payload) return false;
  return true;
}
}
