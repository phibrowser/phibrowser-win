// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_RESTORE_SETTLEMENT_H_
#define PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_RESTORE_SETTLEMENT_H_

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace phi_client {
// In-memory completion of an already-dispatched restore. A failed removal
// never authorizes another browser dispatch. This is not a crash journal.
struct PhiTabArchiveRestoreSettlement {
  bool dispatched = false;
  std::vector<std::string> removal_ids;
  std::set<std::string> succeeded;
  std::string error;

  void Latch(std::vector<std::string> ids, std::set<std::string> success,
             std::string error_key) {
    dispatched = true;
    removal_ids = std::move(ids);
    succeeded = std::move(success);
    error = std::move(error_key);
  }

  template <typename Remove>
  bool Persist(Remove remove) const {
    return dispatched && remove(removal_ids);
  }
};
}
#endif
