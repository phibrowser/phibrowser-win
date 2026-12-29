// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_CLOSE_POLICY_H_
#define PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_CLOSE_POLICY_H_

#include <cstdint>

namespace phi_client {

// Latches the outcome before attempting persistence, so a retry cannot turn
// a refused close into a successful one (or write to another account).
class PhiTabArchiveClosePolicy {
 public:
  explicit PhiTabArchiveClosePolicy(uint64_t generation)
      : generation_(generation) {}

  template <typename Commit, typename Remove>
  bool Settle(bool settled, bool timed_out, uint64_t generation,
              Commit commit, Remove remove) {
    if (generation != generation_) return false;
    if (outcome_ == Outcome::kWaiting) {
      if (settled) outcome_ = Outcome::kCommit;
      else if (timed_out) outcome_ = Outcome::kRemove;
      else return false;
    }
    return outcome_ == Outcome::kCommit ? commit() : remove();
  }

 private:
  enum class Outcome { kWaiting, kCommit, kRemove };
  uint64_t generation_;
  Outcome outcome_ = Outcome::kWaiting;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_CLOSE_POLICY_H_
