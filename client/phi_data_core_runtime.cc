// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#include "client/phi_data_core_runtime.h"
#include <algorithm>
#include "client/phi_data_core_trace.h"
#include <cstdlib>
namespace phi_client::data_core {
bool AccountRuntime::CopyAndFree(PhiBuffer* b, std::string* out) {
  struct Release {
    CoreApi& api;
    PhiBuffer* buffer;
    ~Release() { api.free_buffer(buffer); }
  } release{api_, b};
  const bool valid = b->len <= host::kMaxMessageBytes && (!b->len || b->data);
  if (valid && b->len) out->assign(reinterpret_cast<const char*>(b->data), b->len);
  return valid;
}
bool AccountRuntime::Compatible() {
  PhiBuffer buffer{};
  const auto status = api_.info(&buffer);
  std::string bytes;
  if (buffer.len > 1024) { api_.free_buffer(&buffer); return false; }
  if (!CopyAndFree(&buffer, &bytes) || status != PHI_CORE_OK) return false;
  const auto info = host::Decode<host::CoreInfo>(bytes);
  return info && info->abi_major == 1 && info->abi_minor == 70 &&
      info->host_schema == 1 && info->data_schema == 13 &&
      info->max_message_bytes == host::kMaxMessageBytes;
}
bool AccountRuntime::Open(const host::OpenRequest& request, std::shared_ptr<void> fence) {
  if (handle_ || !fence || !api_.info || !api_.open || !api_.poll ||
      !api_.submit || !api_.complete_effect || !api_.begin_close || !api_.join_close || !api_.free_buffer)
    return false;
  if (!Compatible()) return false;
  const auto bytes = host::Encode(request);
  if (bytes.empty() || bytes.size() > host::kMaxMessageBytes ||
      !host::Decode<host::OpenRequest>(bytes)) return false;
  uint64_t handle = 0;
  if (api_.open(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &handle)
      != PHI_CORE_OK || !handle) return false;
  handle_ = handle;
  fence_ = std::move(fence);
  closing_ = false;
  close_started_ = false;
  close_decoded_ = true;
  close_status_ = PHI_CORE_OK;
  return true;
}
bool AccountRuntime::Poll(std::optional<host::Event>* event) {
  if (!event) return false;
  event->reset();
  if (!handle_ || closing_) return false;
  PhiBuffer buffer{};
  const auto status = api_.poll(handle_, 0, &buffer);
  std::string bytes;
  if (!CopyAndFree(&buffer, &bytes) || status != PHI_CORE_OK) {
    closing_ = true;
    return false;
  }
  if (bytes.empty()) return true;
  auto decoded = host::Decode<host::Event>(bytes);
  if (!decoded || decoded->kind.index() == 0) {
    closing_ = true;
    return false;
  }
  *event = std::move(decoded);
  return true;
}
AccountRuntime::SubmitResult AccountRuntime::TrySubmit(
    const host::Submission& request, uint64_t* ticket) {
  if (!ticket) return SubmitResult::kRefused;
  *ticket = 0;
  if (!handle_ || closing_ || request.work.index() == 0) return SubmitResult::kRefused;
  const auto bytes = host::Encode(request);
  if (bytes.size() > host::kMaxMessageBytes || !host::Decode<host::Submission>(bytes))
    return SubmitResult::kRefused;
  uint64_t accepted = 0;
  const auto status = api_.submit(handle_, reinterpret_cast<const uint8_t*>(bytes.data()),
                                  bytes.size(), &accepted);
  if (status == PHI_CORE_BUSY) return SubmitResult::kBusy;
  if (status != PHI_CORE_OK || !accepted) return SubmitResult::kRefused;
  *ticket = accepted;
  return SubmitResult::kAccepted;
}
bool AccountRuntime::Submit(const host::Submission& request, uint64_t* ticket) {
  return TrySubmit(request, ticket) == SubmitResult::kAccepted;
}
bool AccountRuntime::Close(uint32_t wait_ms, std::optional<host::JoinResult>* terminal) {
  if (!terminal) return false;
  terminal->reset();
  if (!handle_) return close_decoded_;
  closing_ = true;
  if (!close_started_) {
    // As in Linux Mount, never repeat begin_close even when it fails.
    close_started_ = true;
    close_status_ = api_.begin_close(handle_, 0);
    if (close_status_ != PHI_CORE_OK) return false;
  }
  if (close_status_ != PHI_CORE_OK) return false;
  PhiBuffer buffer{};
  close_status_ = api_.join_close(handle_, wait_ms, &buffer);
  const bool ended = close_status_ == PHI_CORE_OK && buffer.data && buffer.len;
  // The ABI has retired the handle before it gives us the terminal allocation.
  if (ended) { handle_ = 0; fence_.reset(); close_decoded_ = false; }
  std::string bytes;
  if (!CopyAndFree(&buffer, &bytes) || !ended) return false;
  auto decoded = host::Decode<host::JoinResult>(bytes);
  if (!decoded || decoded->report == host::CloseReport::kUnspecified ||
      std::any_of(decoded->undelivered.begin(), decoded->undelivered.end(),
                  [](const host::Event& e) { return e.kind.index() == 0; })) return false;
  *terminal = std::move(decoded);
  close_decoded_ = true;
  return true;
}
namespace {
AccountRuntime::EffectResult EffectStatus(uint32_t status) {
  Trace("effect completion status="+std::to_string(status));
  if(status==PHI_CORE_OK)return AccountRuntime::EffectResult::kAccepted;
  // A concurrent core command may retire an effect already delivered to the
  // host. This exact status proves there is no waiting token to answer; it
  // does not authorize retrying the effect or the command that caused it.
  if(status==PHI_CORE_UNKNOWN_EFFECT)return AccountRuntime::EffectResult::kExpired;
  return AccountRuntime::EffectResult::kFailed;
}
}
AccountRuntime::EffectResult AccountRuntime::TryCompleteEffect(const host::EffectCompletion& completion) {
  if (!handle_ || closing_ || !completion.token || completion.result.index() == 0) return EffectResult::kFailed;
  const auto bytes = host::Encode(completion);
  if (bytes.size() > host::kMaxMessageBytes || !host::Decode<host::EffectCompletion>(bytes)) return EffectResult::kFailed;
  return EffectStatus(api_.complete_effect(handle_, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
}
AccountRuntime::EffectResult AccountRuntime::TryCompleteDeviceKey(const host::EffectToken& token, std::span<const uint8_t> key) {
  if(!handle_ || closing_ || !api_.complete_secret || !token.mount || !token.serial || key.size()!=32)return EffectResult::kFailed;
  return EffectStatus(api_.complete_secret(handle_,token.mount,token.serial,key.data(),key.size()));
}
AccountRuntime::~AccountRuntime() {
  // Retirement belongs on the owning worker, never the UI. An ABI failure
  // cannot release the fence or spin forever: terminate this broken process.
  while (handle_) {
    if (close_status_ != PHI_CORE_OK) std::abort();
    std::optional<host::JoinResult> terminal;
    Close(100, &terminal);
  }
}
}
