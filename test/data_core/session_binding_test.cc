#include "client/phi_data_core_session_binding.h"
#include <cassert>
#include <deque>
#include <cstdio>
#include <condition_variable>
#include <mutex>
#include <thread>
using namespace phi_client::data_core;
struct Fake:SessionBinding::Runtime{
 int starts=0,stops=0;bool start=true;
 bool Start()override{++starts;return start;}
 bool Post(host::Submission,ProfileWork::Admission)override{return false;}
 bool Complete(host::EffectCompletion)override{return true;}
 void Stop()override{++stops;}
};
struct SlowStop:SessionBinding::Runtime{
 std::mutex mutex;std::condition_variable changed;bool entered=false,released=false;
 bool Start()override{return true;}
 bool Post(host::Submission,ProfileWork::Admission)override{return false;}
 bool Complete(host::EffectCompletion)override{return false;}
 void Stop()override{std::unique_lock lock(mutex);entered=true;changed.notify_all();changed.wait(lock,[this]{return released;});}
};
struct OwnedStop:SessionBinding::Runtime{
 std::shared_ptr<bool> destroyed;explicit OwnedStop(std::shared_ptr<bool> d):destroyed(std::move(d)){}
 ~OwnedStop()override{*destroyed=true;}
 bool Start()override{return true;}
 bool Post(host::Submission,ProfileWork::Admission)override{return false;}
 bool Complete(host::EffectCompletion)override{return false;}
 void Stop()override{}
};
int main(){
 UiSession ui;std::deque<std::function<void()>> queue,retire;
 auto dispatch=[&](std::function<void()> f){queue.push_back(std::move(f));};
 auto retirement=[&](std::function<void()> f){retire.push_back(std::move(f));};
 auto runtime=std::make_shared<Fake>();UiSession::HostCallbacks callbacks;int made=0;
 SessionBinding::Factory factory=[&](const std::string& account,uint64_t generation,UiSession::HostCallbacks c){assert(account=="synthetic" && generation);callbacks=std::move(c);++made;return runtime;};
 auto binding=std::make_unique<SessionBinding>(ui,dispatch,retirement);
 auto first_lifetime=binding->lifetime();assert(!first_lifetime.expired());
 assert(binding->Start("synthetic",1,factory));assert(runtime->starts==1);assert(!binding->Start("synthetic",2,factory));assert(made==1);
 binding->Retire();assert(first_lifetime.expired());assert(binding->retiring());assert(ui.store().route()==BrowserStore::Route::kUnavailable);assert(!runtime->stops);assert(!binding->Complete({}));assert(!binding->Start("synthetic",2,factory));
 auto join=std::move(retire.front());retire.pop_front();join();assert(runtime->stops==1 && !binding->retiring());
 assert(binding->Start("synthetic",2,factory));auto second_lifetime=binding->lifetime();assert(!second_lifetime.expired() && first_lifetime.expired());binding.reset();assert(second_lifetime.expired());assert(runtime->stops==1 && retire.size()==1);retire.front()();retire.pop_front();assert(runtime->stops==2);
 while(!queue.empty()){auto f=std::move(queue.front());queue.pop_front();f();}
 SessionBinding failed(ui,dispatch,retirement);runtime->start=false;
 assert(!failed.Start("synthetic",3,factory));assert(failed.retiring() && ui.store().route()==BrowserStore::Route::kUnavailable);retire.front()();retire.pop_front();assert(!failed.retiring() && runtime->stops==3);
 SessionBinding no_runtime(ui,dispatch,retirement);auto failed_lifetime=no_runtime.lifetime();
 assert(!no_runtime.Start("synthetic",4,[](const auto&,auto,auto){return std::shared_ptr<SessionBinding::Runtime>{};}));assert(failed_lifetime.expired());
 UiSession occupied;assert(occupied.Bind("other",1,[](host::Submission,ProfileWork::Admission){return true;}));
 SessionBinding bind_failed(occupied,dispatch,retirement);auto unbound_lifetime=bind_failed.lifetime();
 assert(!bind_failed.Start("synthetic",1,factory));assert(unbound_lifetime.expired());assert(occupied.store().account()=="other");occupied.Retire();
 // A replacement object must not bypass the old object's join barrier, even
 // if retirement cancellation reenters the coordinator before enqueue runs.
 UiSession switched;auto barrier=std::make_shared<RetirementBarrier>();
 auto old=std::make_unique<SessionBinding>(switched,dispatch,retirement,barrier);
 runtime->start=true;assert(old->Start("synthetic",1,factory));
 bool attempted=false;switched.SetViewChanged([&]{
  if(attempted)return;attempted=true;
  SessionBinding reentrant(switched,dispatch,retirement,barrier);
  assert(!reentrant.Start("synthetic",2,factory));
 });
 old->Retire();assert(attempted && !barrier->idle());old.reset();
 SessionBinding successor(switched,dispatch,retirement,barrier);
 assert(!successor.Start("synthetic",2,factory));
 assert(!retire.empty());auto stopped=std::move(retire.front());retire.pop_front();stopped();
 assert(barrier->idle());assert(successor.Start("synthetic",2,factory));
 successor.Retire();assert(!barrier->idle());retire.front()();retire.pop_front();assert(barrier->idle());
 // Check the actual join boundary too: a worker that has entered Stop but has
 // not returned must still exclude a new binding on the UI thread.
 UiSession slow_ui;auto slow_barrier=std::make_shared<RetirementBarrier>();auto slow=std::make_shared<SlowStop>();
 SessionBinding::Factory slow_factory=[&](const auto&,auto,auto){return slow;};
 SessionBinding slow_old(slow_ui,dispatch,retirement,slow_barrier);assert(slow_old.Start("slow",1,slow_factory));
 slow_old.Retire();auto stop_work=std::move(retire.front());retire.pop_front();std::thread worker(std::move(stop_work));
 {std::unique_lock lock(slow->mutex);slow->changed.wait(lock,[&]{return slow->entered;});}
 SessionBinding slow_next(slow_ui,dispatch,retirement,slow_barrier);assert(!slow_barrier->idle());assert(!slow_next.Start("slow",2,slow_factory));
 {std::lock_guard lock(slow->mutex);slow->released=true;}slow->changed.notify_all();worker.join();assert(slow_barrier->idle());
 assert(slow_next.Start("slow",2,slow_factory));slow_next.Retire();retire.front()();retire.pop_front();assert(slow_barrier->idle());
 UiSession owned_ui;auto owned_barrier=std::make_shared<RetirementBarrier>();auto destroyed=std::make_shared<bool>(false);
 SessionBinding owned(owned_ui,dispatch,retirement,owned_barrier);
 assert(owned.Start("owned",1,[destroyed](const auto&,auto,auto){return std::make_shared<OwnedStop>(destroyed);}));
 owned.Retire();assert(!*destroyed && !owned_barrier->idle());retire.front()();retire.pop_front();
 assert(*destroyed && owned_barrier->idle());
 // Even when the worker finishes before cancellation callbacks run, a
 // reentrant replacement must wait until the UI retirement itself completes.
 UiSession fast_ui;auto fast_barrier=std::make_shared<RetirementBarrier>();
 auto fast_retire=[](std::function<void()> work){std::thread worker(std::move(work));worker.join();};
 SessionBinding fast(fast_ui,dispatch,fast_retire,fast_barrier);
 assert(fast.Start("synthetic",1,factory));bool fast_checked=false;
 fast_ui.SetViewChanged([&]{
  fast_checked=true;assert(!fast_barrier->idle());
  SessionBinding next(fast_ui,dispatch,fast_retire,fast_barrier);
  assert(!next.Start("synthetic",2,factory));
 });
 fast.Retire();assert(fast_checked && fast_barrier->idle());
 UiSession destroy_ui;auto destroy_barrier=std::make_shared<RetirementBarrier>();
 auto destroy_binding=std::make_unique<SessionBinding>(destroy_ui,dispatch,retirement,destroy_barrier);
 assert(destroy_binding->Start("synthetic",1,factory));
 destroy_ui.SetViewChanged([&]{assert(!retire.empty());destroy_binding.reset();});
 destroy_binding->Retire();assert(!destroy_binding && !destroy_barrier->idle());
 retire.front()();retire.pop_front();assert(destroy_barrier->idle());
 // A late native reply must hold up the next account after Stop joins.
 UiSession accounts;
 auto native_barrier=std::make_shared<RetirementBarrier>();
 SessionBinding first(accounts,dispatch,retirement,native_barrier);
 assert(first.Start("synthetic",1,factory));
 bool released=false;
 auto writer=std::shared_ptr<int>(new int(1),[&](int* p){
   assert(!native_barrier->idle());released=true;delete p;
 });
 auto operation=std::make_shared<RetirementBarrier::NativeOperation>(native_barrier,std::move(writer));
 first.Retire();retire.front()();retire.pop_front();
 SessionBinding second(accounts,dispatch,retirement,native_barrier);
 auto other=[&](const auto& account,auto generation,auto){
   assert(account=="second" && generation==2 && released);return runtime;
 };
 assert(!second.Start("second",2,other));
 operation.reset();
 assert(released && native_barrier->idle());
 assert(second.Start("second",2,other));
 assert(accounts.store().account()=="second");
 second.Retire();retire.front()();retire.pop_front();
 std::puts("PASS runtime binding: immutable account/generation, no duplicate mount, immediate UI retirement, background join barrier, failed start and destruction");
}
