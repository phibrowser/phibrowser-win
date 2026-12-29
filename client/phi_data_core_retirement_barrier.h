// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_RETIREMENT_BARRIER_H_
#define PHI_DATA_CORE_RETIREMENT_BARRIER_H_
#include <atomic>
#include <cstddef>
#include <memory>

namespace phi_client::data_core {
// Shared across successive account bindings. Retirement is reserved on the UI
// thread before cancellation callbacks, and finished only after Stop joins.
class RetirementBarrier {
 public:
  // A dispatched framework operation may finish after the runtime has
  // joined. Keep its writer lease through callback delivery, and release
  // the lease before admitting a successor, including on cancellation.
  class NativeOperation {
   public:
    NativeOperation(std::shared_ptr<RetirementBarrier> barrier,
                    std::shared_ptr<void> writer)
        : barrier_(std::move(barrier)), writer_(std::move(writer)) {
      barrier_->Begin();
    }
    NativeOperation(const NativeOperation&) = delete;
    NativeOperation& operator=(const NativeOperation&) = delete;
    ~NativeOperation() {
      writer_.reset();
      barrier_->Finished();
    }
   private:
    std::shared_ptr<RetirementBarrier> barrier_;
    std::shared_ptr<void> writer_;
  };

  bool idle() const { return pending_.load(std::memory_order_acquire) == 0; }
  void Begin() { pending_.fetch_add(1, std::memory_order_acq_rel); }
  void Finished() { pending_.fetch_sub(1, std::memory_order_acq_rel); }
 private:
  std::atomic<std::size_t> pending_{0};
};
}
#endif
