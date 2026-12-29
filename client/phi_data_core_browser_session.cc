// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_browser_session.h"
#if defined(_WIN32)
namespace phi_client::data_core {
namespace {
class Runtime final:public SessionBinding::Runtime {
 public:
  Runtime(CoreApi api,WindowsKernelBridge::Version version,WindowsKernelBridge::Import import,
          BrowserHost::EffectHandler effects,BrowserHost::Upgrade upgrade,UiSession::HostCallbacks callbacks)
      :host_(api,version,import,std::move(effects),std::move(callbacks.event),std::move(callbacks.view)),upgrade_(std::move(upgrade)){}
  bool Start()override{return host_.Start(std::move(upgrade_));}
  bool Post(host::Submission s,ProfileWork::Admission a)override{return host_.Post(std::move(s),std::move(a));}
  bool Complete(host::EffectCompletion a)override{return host_.CompleteEffect(std::move(a));}
  void Stop()override{host_.Stop();}
 private:BrowserHost host_;BrowserHost::Upgrade upgrade_;
};
}
SessionBinding::Factory BrowserRuntimeFactory(CoreApi api,WindowsKernelBridge::Version version,
    WindowsKernelBridge::Import import,BrowserHost::EffectHandler effects,BrowserHost::Upgrade upgrade){
  auto used=std::make_shared<std::atomic_bool>(false);
  const auto bound_account=upgrade.request.account_storage_id;
  const auto bound_generation=upgrade.generation;
  return [api,version,import,effects=std::move(effects),upgrade=std::move(upgrade),used,bound_account,bound_generation](const std::string& account,uint64_t generation,UiSession::HostCallbacks callbacks)mutable -> std::shared_ptr<SessionBinding::Runtime>{
    // std::function is copyable; all copies must consume the same attempt.
    if(account!=bound_account || generation!=bound_generation || used->exchange(true))return {};
    return std::make_shared<Runtime>(api,version,import,std::move(effects),std::move(upgrade),std::move(callbacks));
  };
}
}
#endif
