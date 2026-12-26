// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_RETIREMENT_BARRIER_H_
#define PHI_DATA_CORE_RETIREMENT_BARRIER_H_
#include <atomic>
#include <cstddef>

namespace phi_client::data_core {
// Shared across successive account bindings. Retirement is reserved on the UI
// thread before cancellation callbacks, and finished only after Stop joins.
class RetirementBarrier {
 public:
  bool idle() const { return pending_.load(std::memory_order_acquire) == 0; }
  void Begin() { pending_.fetch_add(1, std::memory_order_acq_rel); }
  void Finished() { pending_.fetch_sub(1, std::memory_order_acq_rel); }
 private:
  std::atomic<std::size_t> pending_{0};
};
}
#endif
