// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#ifndef PHIBROWSER_WIN_CLIENT_PHI_DATA_CORE_RUNTIME_H_
#define PHIBROWSER_WIN_CLIENT_PHI_DATA_CORE_RUNTIME_H_
#include <memory>
#include <optional>
#include <string>
#include <span>
#include "datacore/codec/host_v1.h"
#include "third_party/phi_data_core/phi_core.h"
namespace phi_client::data_core {
namespace host = phi_datacore::host_v1;
// Bound from the exact pinned library. No dynamic search-path loading.
struct CoreApi {
  decltype(&phi_core_info_v1) info = nullptr;
  decltype(&phi_core_open_v1) open = nullptr;
  decltype(&phi_core_poll_v1) poll = nullptr;
  decltype(&phi_core_submit_v1) submit = nullptr;
  decltype(&phi_core_complete_effect_v1) complete_effect = nullptr;
  decltype(&phi_core_begin_close_v1) begin_close = nullptr;
  decltype(&phi_core_join_close_v1) join_close = nullptr;
  decltype(&phi_core_buffer_free_v1) free_buffer = nullptr;
  decltype(&phi_core_complete_effect_secret_v1) complete_secret = nullptr;
};
// An unsupported platform operation proves no absence and performs no work.
// In particular, unreadable credentials are unavailable, never missing.
host::EffectCompletion DeclinedEffect(const host::Effect& effect);
// Single owner/thread. Callers supply schema-validated messages and decode every
// returned event, including the terminal JoinResult. No secret API is exposed.
// Destruction joins before releasing the fence; retire on a worker, not the UI.
class AccountRuntime {
 public:
  explicit AccountRuntime(CoreApi api) : api_(api) {}
  ~AccountRuntime();
  AccountRuntime(const AccountRuntime&) = delete;
  AccountRuntime& operator=(const AccountRuntime&) = delete;
  bool Open(const host::OpenRequest& request, std::shared_ptr<void> fence);
  bool Poll(std::optional<host::Event>* event);
  enum class SubmitResult { kAccepted, kBusy, kRefused };
  SubmitResult TrySubmit(const host::Submission& request, uint64_t* ticket);
  bool Submit(const host::Submission& request, uint64_t* ticket);
  enum class EffectResult { kAccepted, kExpired, kFailed };
  EffectResult TryCompleteEffect(const host::EffectCompletion& completion);
  bool CompleteEffect(const host::EffectCompletion& completion) {
    return TryCompleteEffect(completion)==EffectResult::kAccepted;
  }
  // Device key crosses only the secret ABI; caller wipes its own 32-byte copy.
  EffectResult TryCompleteDeviceKey(const host::EffectToken& token, std::span<const uint8_t> key);
  bool CompleteDeviceKey(const host::EffectToken& token, std::span<const uint8_t> key) {
    return TryCompleteDeviceKey(token,key)==EffectResult::kAccepted;
  }
  // Starts retirement once. An empty successful join is STILL RUNNING.
  // Returns true only when the terminal join has retired this handle.
  bool Close(uint32_t wait_ms, std::optional<host::JoinResult>* terminal);
  bool close_failed() const { return close_status_ != PHI_CORE_OK; }
  bool open() const { return handle_ != 0; }
 private:
  bool CopyAndFree(PhiBuffer* buffer, std::string* output);
  bool Compatible();
  CoreApi api_;
  uint32_t close_status_ = PHI_CORE_OK;
  uint64_t handle_ = 0;
  bool closing_ = false;
  bool close_started_ = false;
  bool close_decoded_ = true;
  std::shared_ptr<void> fence_;
};
}
#endif
