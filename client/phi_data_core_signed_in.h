// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_SIGNED_IN_H_
#define PHI_DATA_CORE_SIGNED_IN_H_
#include "client/phi_data_core_runtime.h"
#include <functional>
#if defined(_WIN32)
namespace phi_client::data_core {
// Worker-owned, immutable account binding. HTTP receives only relative paths;
// its adapter adds this account's token and fixed origin, never the core.
// Unimplemented destructive/profile effects are explicitly unavailable.
class SignedInEffects {
 public:
  using Http=std::function<host::HttpAnswer(const host::HttpRequest&)>;
  using Profiles=std::function<std::optional<std::vector<host::NativeProfile>>() >;
  // Native effects are posted to the browser UI, whose asynchronous reply
  // goes through BrowserHost::CompleteEffect. False uses the refusal mapping.
  using Native=std::function<bool(const host::Effect&)>;
  SignedInEffects(std::wstring device_key,Http http,Profiles profiles,Native native = {})
      :device_key_(std::move(device_key)),http_(std::move(http)),profiles_(std::move(profiles)),native_(std::move(native)){}
  bool Handle(AccountRuntime& runtime,const host::Effect& effect);
 private:
  bool ReadKey(AccountRuntime& runtime,const host::Effect& effect);
  const std::wstring device_key_; Http http_; Profiles profiles_; Native native_;
};
}
#endif
#endif
