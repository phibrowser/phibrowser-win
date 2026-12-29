// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_session_binding.h"
namespace phi_client::data_core {
namespace {
// The runtime can stop before UI cancellation finishes. A successor must wait
// for both; scheduling first also avoids retaining a callback into an owner
// that UI cancellation can synchronously destroy.
struct RetirementCompletion {
  explicit RetirementCompletion(std::shared_ptr<RetirementBarrier> b):barrier(std::move(b)){}
  void Done(){if(remaining.fetch_sub(1,std::memory_order_acq_rel)==1)barrier->Finished();}
  std::shared_ptr<RetirementBarrier> barrier;
  std::atomic<unsigned> remaining{2};
};
}
bool SessionBinding::Start(std::string account,uint64_t generation,Factory factory){
  if(runtime_ || retiring() || !barrier_ || !barrier_->idle() || !factory || !dispatch_ || !retire_)return false;
  if(!lifetime_)lifetime_=std::make_shared<int>(0);
  auto link=std::make_shared<std::weak_ptr<Runtime>>();
  auto callbacks=ui_.BindQueued(account,generation,[link](host::Submission s,ProfileWork::Admission a){
    auto runtime=link->lock();return runtime && runtime->Post(std::move(s),std::move(a));
  },dispatch_);
  if(!callbacks){lifetime_.reset();return false;}
  runtime_=factory(account,generation,std::move(*callbacks));
  if(!runtime_){lifetime_.reset();ui_.Retire();return false;}
  *link=runtime_;
  if(!runtime_->Start()){Retire();return false;}
  return true;
}
bool SessionBinding::Complete(host::EffectCompletion answer){
  return runtime_ && runtime_->Complete(std::move(answer));
}
void SessionBinding::Retire(){
  lifetime_.reset();
  if(!runtime_)return;
  auto runtime=std::move(runtime_);auto flag=retiring_;auto enqueue=retire_;auto barrier=barrier_;
  auto completion=std::make_shared<RetirementCompletion>(barrier);
  barrier->Begin();
  flag->store(true);
  // Schedule while the dispatcher owner is still alive. The completion token
  // keeps the barrier raised if Stop wins the race with UI cancellation.
  enqueue([runtime=std::move(runtime),flag,completion]() mutable {
    runtime->Stop();
    // Runtime-owned callbacks can retain writer leases even after Stop joins.
    // Drop this owner before allowing a successor to attempt admission.
    runtime.reset();
    flag->store(false);
    completion->Done();
  });
  // Callbacks may destroy this binding. Do not access members afterward.
  ui_.Retire();
  completion->Done();
}
}
