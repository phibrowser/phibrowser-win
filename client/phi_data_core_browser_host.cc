// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_browser_host.h"
#include "client/phi_data_core_trace.h"
#if defined(_WIN32)
#include <windows.h>
#include <chrono>
#include <cstdlib>
#include <atomic>
namespace phi_client::data_core {
class BrowserHost::PreparedUpgrade {
  friend class BrowserHost;
  host::OpenRequest request;
  std::wstring user_data,backup;
  uint64_t generation=0;
  struct Leases {std::shared_ptr<AccountWriterLease> writer;SyncIdentityLease identity;};
  std::shared_ptr<Leases> leases=std::make_shared<Leases>();
  std::atomic_bool claimed=false;
};
std::shared_ptr<BrowserHost::PreparedUpgrade> BrowserHost::PrepareUpgrade(
    WindowsKernelBridge::Version version,WindowsKernelBridge::Import import,const Upgrade& u){
  if(!u.validation.complete() || !u.quiesce || !u.generation || u.prepared)return {};
  auto prepared=std::make_shared<PreparedUpgrade>();
  WindowsKernelBridge kernel(version,import,u.request.backend_identity,u.request.account_storage_id,
      u.request.control_directory,u.proposed_target,
      [&]{return u.quiesce() && prepared->leases->identity.Acquire(u.request.backend_identity,u.request.account_storage_id);},
      [&](std::shared_ptr<AccountWriterLease> writer){prepared->leases->writer=std::move(writer);return bool(prepared->leases->writer);});
  WindowsUpgradeHost host(u.user_data,u.backup,kernel);
  if (!u.first_mount_directory.empty()) {
    const auto expected=u.user_data+L"\\Phi\\users\\"+u.first_mount_directory+L"\\dataCore";
    const auto& bytes=u.request.control_directory;
    if (bytes.empty() || bytes.size()>32768) return {};
    std::wstring path(bytes.size(),0);
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),
        static_cast<int>(bytes.size()),path.data(),static_cast<int>(path.size()));
    if (!n || std::wstring_view(path.data(),n)!=expected) return {};
  }
  if (u.cold_import && !u.active_only) host.SetColdPrimary(u.first_mount_directory);
  if (u.active_only) {
    if (!host.RemountActive(u.first_mount_directory, u.cold_import)) return {};
  } else if (DispatchUpgrade(LegacyStartupAllowed(u.user_data), u.validation, &host) != StartupStore::kCore) {
    return {};
  }
  prepared->request=u.request;prepared->user_data=u.user_data;prepared->backup=u.backup;prepared->generation=u.generation;
  return prepared;
}
std::shared_ptr<void> BrowserHost::RetainPreparedFence(const std::shared_ptr<PreparedUpgrade>& prepared){
  return prepared && !prepared->claimed.load() ? prepared->leases : nullptr;
}
BrowserHost::BrowserHost(CoreApi api,WindowsKernelBridge::Version version,
    WindowsKernelBridge::Import import,EffectHandler effects,EventSink sink,ViewSink views)
    : api_(api),version_(version),import_(import),effects_(std::move(effects)),sink_(std::move(sink)),views_(std::move(views)) {}
BrowserHost::~BrowserHost(){Stop();}
bool BrowserHost::Start(Upgrade upgrade) {
  std::lock_guard lock(mutex_);
  if(started_ || !upgrade.generation || !upgrade.validation.complete() || !upgrade.quiesce || !sink_)return false;
  if(upgrade.prepared){
    const auto& p=upgrade.prepared;
    if(p->request!=upgrade.request || p->user_data!=upgrade.user_data || p->backup!=upgrade.backup ||
        p->generation!=upgrade.generation || p->claimed.exchange(true))return false;
  }
  started_=true;worker_=std::thread([this,upgrade=std::move(upgrade)]()mutable{Run(std::move(upgrade));});return true;
}
bool BrowserHost::Post(host::Submission submission,Accepted accepted) {
  std::lock_guard lock(mutex_);
  if(!started_ || (resolved_ && !ready_) || stop_ || submission.work.index()==0 || !accepted || work_.size()>=256)return false;
  work_.push_back({std::move(submission),std::move(accepted)});changed_.notify_one();return true;
}
bool BrowserHost::CompleteEffect(host::EffectCompletion answer,std::function<void(bool)> accepted) {
  std::lock_guard lock(mutex_);
  if(!started_ || stop_ || !answer.token || !answer.result.index() || replies_.size()>=256)return false;
  replies_.push_back({std::move(answer),std::move(accepted)});changed_.notify_one();return true;
}
bool BrowserHost::DrainEffect(AccountRuntime& runtime) {
  std::optional<EffectReply> reply;
  {std::lock_guard lock(mutex_);if(stop_ || replies_.empty())return false;reply=std::move(replies_.front());replies_.pop_front();}
  // Expired tokens are expected after a cancelled review or account retirement.
  // They are refused individually, not turned into a new mount failure.
  bool ok=runtime.CompleteEffect(reply->answer);
  if(reply->accepted)reply->accepted(ok);
  return true;
}
bool BrowserHost::WaitReady(uint32_t ms) {
  std::unique_lock lock(mutex_);changed_.wait_for(lock,std::chrono::milliseconds(ms),[&]{return resolved_;});return ready_ && !stop_;
}
void BrowserHost::Ready(bool ready) {
  std::lock_guard lock(mutex_);ready_=ready;resolved_=true;changed_.notify_all();
}
void BrowserHost::Stop() {
  Trace("host stop requested");
  {std::lock_guard lock(mutex_);stop_=true;changed_.notify_all();}
  if(worker_.joinable())worker_.join();
}
void BrowserHost::Publish(bool available) {
  auto next = std::make_shared<StoreSnapshot>();
  next->account=account_; next->store=store_; next->generation=generation_;
  next->available=available;
  if(model_) {
    next->revision=model_->revision();
    next->profiles=model_->profiles(); next->spaces=model_->spaces();
    next->pins=model_->pins(); next->bookmarks=model_->bookmarks();
    next->rules=model_->rules(); next->settings=model_->settings();
    for(auto family:{host::Family::kProfiles,host::Family::kSpaces,host::Family::kPins,
                    host::Family::kBookmarks,host::Family::kRules,host::Family::kSettings}) {
      model::Families one; one.Add(family);
      if(model_->stale(family) || model_->Pending(one)) next->stale.Add(family);
    }
  }
  if(published_ && published_->available==next->available &&
      published_->revision==next->revision && published_->stale==next->stale &&
      published_->profiles==next->profiles && published_->spaces==next->spaces &&
      published_->pins==next->pins && published_->bookmarks==next->bookmarks &&
      published_->rules==next->rules && published_->settings==next->settings) return;
  next->sequence=++sequence_;
  Trace("publish available="+std::to_string(available)+" revision="+std::to_string(next->revision)+" sequence="+std::to_string(next->sequence));
  published_=next;
  if(views_) views_(std::move(next));
}
bool BrowserHost::CanSubmit(const host::Submission& submission) const {
  if(!model_ || !model_->loaded() || model_->failed()) return false;
  if(const auto* command=std::get_if<host::Submission::kExecute>(&submission.work)) {
    // Recheck queued UI writes on the owner thread. Account switches, pending
    // refreshes and stale revisions cannot be "fixed" by rebinding a command.
    return published_ && published_->available && published_->stale.empty() &&
        command->store==store_ && command->expected_revision &&
        *command->expected_revision==model_->revision();
  }
  if (const auto* add=std::get_if<host::Submission::kAddProfile>(&submission.work))
    return published_ && published_->available && add->store==store_ &&
        !published_->stale.Has(host::Family::kProfiles);
  if (const auto* rename=std::get_if<host::Submission::kRenameLocalProfile>(&submission.work)) {
    if (!published_ || !published_->available || rename->store!=store_ ||
        published_->stale.Has(host::Family::kProfiles)) return false;
    for (const auto& p:model_->profiles()->profiles)
      if (p.id==rename->profile) return p.available && !p.device_only;
    return false;
  }
  return true;
}
bool BrowserHost::Dispatch(AccountRuntime& runtime,const host::Event& e,bool closing) {
  Trace("event "+std::to_string(e.kind.index())+" closing="+std::to_string(closing));
  if(auto* effect=std::get_if<host::Event::kEffect>(&e.kind)) {
    if(closing)return true; // Core already retired these tokens.
    Trace("effect kind="+std::to_string(effect->kind.index()));
    return effects_?effects_(runtime,*effect):runtime.TryCompleteEffect(DeclinedEffect(*effect))!=AccountRuntime::EffectResult::kFailed;
  }
  if(auto* completed=std::get_if<host::Event::kCompleted>(&e.kind)){
    if(auto* requested=std::get_if<host::Completed::kSyncRequested>(&completed->result))Trace("sync requested ticket="+std::to_string(completed->ticket)+" outcome="+std::to_string(static_cast<int>(requested->outcome)));
    if(auto* failed=std::get_if<host::Completed::kFailed>(&completed->result))Trace("completion failed ticket="+std::to_string(completed->ticket)+" error="+std::to_string(static_cast<int>(failed->code)));
  }
  if(auto* report=std::get_if<host::Event::kSyncReport>(&e.kind))Trace("sync report running="+std::to_string(report->round_running)+" problem="+std::to_string(static_cast<int>(report->problem))+" failed="+std::to_string(report->failed_rounds)+" success="+std::to_string(report->last_success_ms.value_or(0)));
  bool internal=false;
  if(!closing) {
    if(auto* ready=std::get_if<host::Event::kMountReady>(&e.kind)) {
      if(model_)return false;
      store_=ready->store;
      model_=std::make_unique<model::ReadModel>(store_,[&runtime](const host::Submission& s) {
        uint64_t ticket=0;
        auto result=runtime.TrySubmit(s,&ticket);
        using Status=model::ReadModel::SubmitStatus;
        return model::ReadModel::Submitted{result==AccountRuntime::SubmitResult::kAccepted?
            Status::kAccepted:result==AccountRuntime::SubmitResult::kBusy?Status::kBusy:Status::kRefused,ticket};
      },[](const std::string& diagnostic){Trace("read model: "+diagnostic);});
      host::Changed initial; initial.revision=ready->revision;
      model_->OnChanged(initial); model_->Begin();
    } else if(model_) {
      if(auto* changed=std::get_if<host::Event::kChanged>(&e.kind))model_->OnChanged(*changed);
      if(auto* completed=std::get_if<host::Event::kCompleted>(&e.kind))internal=model_->OnCompleted(*completed);
    }
    if(model_ && model_->loaded())Publish(!model_->failed());
  }
  if(!internal)sink_(e);
  return (!model_ || !model_->failed()) && e.kind.index()!=host::Event::kMountUnavailable && e.kind.index()!=host::Event::kClosed;
}
void BrowserHost::Run(Upgrade upgrade) {
  account_=upgrade.request.account_storage_id; generation_=upgrade.generation;
  SyncIdentityLease identity;
  AccountRuntime runtime(api_);
  auto mount=[&](std::shared_ptr<AccountWriterLease> fence) {
    if(!RollbackHoldAbsent(upgrade.user_data))return false;
    if(!runtime.Open(upgrade.request,std::move(fence)))return false;
    // Open accepting a handle is NOT MountReady. Refusal/cancellation closes
    // under the same fence and can never choose a legacy store.
    for(;;) {
      {std::lock_guard lock(mutex_);if(stop_)return false;}
      DrainEffect(runtime);
      std::optional<host::Event> e;
      if(!runtime.Poll(&e))return false;
      if(e) {
        if(!Dispatch(runtime,*e,false))return false;
        if(model_ && model_->loaded() && !model_->Pending(model::Families::All()))return true;
      } else {std::unique_lock lock(mutex_);changed_.wait_for(lock,std::chrono::milliseconds(5),[&]{return stop_ || !replies_.empty();});}
    }
  };
  bool mounted=false;
  if(upgrade.prepared){
    // The one-shot grant was made while Chromium startup was excluded. It
    // owns the same leases continuously across native profile startup. Do not
    // recapture a backup from now-open native stores or start a second import.
    mounted=mount(upgrade.prepared->leases->writer);
  }else{
    WindowsKernelBridge kernel(version_,import_,upgrade.request.backend_identity,
        upgrade.request.account_storage_id,upgrade.request.control_directory,upgrade.proposed_target,
        [&]{return upgrade.quiesce() && identity.Acquire(upgrade.request.backend_identity,account_);},mount);
    WindowsUpgradeHost host(upgrade.user_data,upgrade.backup,kernel);
    mounted=upgrade.active_only ? host.RemountActive() : DispatchUpgrade(LegacyStartupAllowed(upgrade.user_data),upgrade.validation,&host)==StartupStore::kCore;
  }
  Ready(mounted);
  while(mounted) {
    std::optional<Work> work;
    {std::lock_guard lock(mutex_);if(stop_)break;if(!work_.empty()){work=std::move(work_.front());work_.pop_front();}}
    if(work){uint64_t ticket=0;bool ok=CanSubmit(work->submission) && runtime.Submit(work->submission,&ticket);Trace("admit kind="+std::to_string(work->submission.work.index())+" ok="+std::to_string(ok)+" ticket="+std::to_string(ticket));work->accepted(ok,ticket);}
    const bool replied=DrainEffect(runtime);
    std::optional<host::Event> e;
    if(!runtime.Poll(&e)){Trace("poll failure");break;}
    if(e && !Dispatch(runtime,*e,false)){Trace("dispatch failure event="+std::to_string(e->kind.index()));break;}
    if(!work && !e && !replied){std::unique_lock lock(mutex_);changed_.wait_for(lock,std::chrono::milliseconds(5),[&]{return stop_ || !work_.empty() || !replies_.empty();});}
  }
  Ready(false);
  if(model_)model_->Stop();
  Publish(false);
  std::deque<Work> cancelled;
  std::deque<EffectReply> cancelled_replies;
  {std::lock_guard lock(mutex_);stop_=true;cancelled.swap(work_);cancelled_replies.swap(replies_);}
  for(auto& reply:cancelled_replies)if(reply.accepted)reply.accepted(false);
  for(auto& work:cancelled)work.accepted(false,0);
  while(runtime.open()) {
    std::optional<host::JoinResult> terminal;
    if(runtime.close_failed())std::abort();
    if(runtime.Close(100,&terminal)) {
      if(terminal)for(const auto& e:terminal->undelivered)Dispatch(runtime,e,true);
      break;
    }
  }
  // A copied factory/plan may outlive retirement. It must not retain writer
  // ownership after the sole claimed runtime has actually joined close.
  if(upgrade.prepared)upgrade.prepared->leases.reset();
}
}
#endif
