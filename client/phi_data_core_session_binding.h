// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_SESSION_BINDING_H_
#define PHI_DATA_CORE_SESSION_BINDING_H_
#include "client/phi_data_core_ui_session.h"
#include "client/phi_data_core_retirement_barrier.h"
#include <atomic>
namespace phi_client::data_core {
// UI-side lifetime owner. The runtime keeps its account/writer leases until
// Stop joins. UI and retirement dispatchers MUST enqueue, never run inline;
// the retirement dispatcher is a non-UI worker and drains during shutdown.
class SessionBinding {
 public:
  class Runtime {
   public:
    virtual ~Runtime()=default;
    virtual bool Start()=0;
    virtual bool Post(host::Submission,ProfileWork::Admission)=0;
    virtual bool Complete(host::EffectCompletion)=0;
    virtual void Stop()=0;
  };
  using Factory=std::function<std::shared_ptr<Runtime>(const std::string&,uint64_t,UiSession::HostCallbacks)>;
  SessionBinding(UiSession& ui,UiSession::Dispatch dispatch,UiSession::Dispatch retire,
                 std::shared_ptr<RetirementBarrier> barrier=std::make_shared<RetirementBarrier>())
      :ui_(ui),dispatch_(std::move(dispatch)),retire_(std::move(retire)),barrier_(std::move(barrier)){}
  ~SessionBinding(){Retire();}
  bool Start(std::string account,uint64_t generation,Factory factory);
  bool Complete(host::EffectCompletion answer);
  bool Post(host::Submission submission,ProfileWork::Admission accepted){return runtime_ && runtime_->Post(std::move(submission),std::move(accepted));}
  void Retire();
  bool retiring()const{return retiring_->load();}
  // UI-dispatched work must check this before touching the current binding.
  // Retirement invalidates it even when the old runtime has not joined yet.
  std::weak_ptr<void> lifetime()const{return lifetime_;}
 private:
  UiSession& ui_;
  UiSession::Dispatch dispatch_,retire_;
  std::shared_ptr<Runtime> runtime_;
  std::shared_ptr<RetirementBarrier> barrier_;
  std::shared_ptr<void> lifetime_=std::make_shared<int>(0);
  std::shared_ptr<std::atomic_bool> retiring_=std::make_shared<std::atomic_bool>(false);
};
}
#endif
