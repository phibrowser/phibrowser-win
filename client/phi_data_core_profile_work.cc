// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_profile_work.h"
#include "client/phi_data_core_trace.h"
namespace phi_client::data_core {
ProfileWork::ProfileWork(const BrowserStore& store, Post post,std::function<void()> committed)
    : store_(store), post_(std::move(post)),committed_(std::move(committed)) {
  if (auto s = store.snapshot()) {
    account_=s->account; store_id_=s->store; generation_=s->generation;
  }
}
ProfileWork::~ProfileWork() { alive_.reset(); }
bool ProfileWork::Add(std::string op, std::string name, Done done) {
  return Begin(std::move(op), {}, std::move(name), false, std::move(done));
}
bool ProfileWork::Rename(std::string op, std::string profile, std::string name, Done done) {
  return Begin(std::move(op), std::move(profile), std::move(name), true, std::move(done));
}
bool ProfileWork::Begin(std::string op, std::string profile, std::string name, bool rename, Done done) {
  auto s=store_.snapshot();
  if (retired_ || !post_ || !done || !s || store_.route()!=BrowserStore::Route::kCore ||
      s->account!=account_ || s->store!=store_id_ || s->generation!=generation_ ||
      s->stale.Has(host::Family::kProfiles) || !s->profiles || op.size()!=16 ||
      name.empty() || name.size()>16384 || name.find('\0')!=std::string::npos ||
      pending_.size()>=128 || used_.size()>=65536 || used_.contains(op)) return false;
  if (rename) {
    bool found=false;
    for (const auto& p:s->profiles->profiles)
      if (p.id==profile) found=p.available && !p.device_only;
    if (!found) return false;
  }
  host::Submission submission;
  if (rename) submission.work=host::RenameLocalProfile{op,store_id_,profile,name};
  else submission.work=host::AddProfile{op,store_id_,name};
  used_.insert(op);
  pending_.emplace(op,Pending{rename,false,0,std::move(profile),std::move(name),std::move(done)});
  const std::weak_ptr<int> alive=alive_;
  if (!post_(std::move(submission),[this,alive,op](bool ok,uint64_t ticket) {
        if (!alive.expired()) Accepted(op,ok,ticket);
      })) {
    pending_.erase(op); // False admission promises no callback.
    return false;
  }
  return true;
}
void ProfileWork::Accepted(const std::string& op, bool ok, uint64_t ticket) {
  if (!Current()) { Retire(); return; }
  auto it=pending_.find(op);
  if (it==pending_.end() || retired_) return;
  if (!ok || !ticket) { Finish(op,Status::kRefused); return; }
  // Duplicate or conflicting transport admission cannot redirect a receipt.
  if (it->second.ticket) { Retire(); return; }
  for (const auto& [other,p]:pending_)
    if (other!=op && p.ticket==ticket) { Retire(); return; }
  it->second.ticket=ticket;
}
void ProfileWork::Completed(const host::Completed& completed) {
  if (!Current()) { Retire(); return; }
  if (!completed.ticket || retired_) return;
  auto it=pending_.begin();
  while (it!=pending_.end() && it->second.ticket!=completed.ticket) ++it;
  if (it==pending_.end() || it->second.receipt) return;
  Trace("profile completion kind="+std::to_string(completed.result.index()));
  if(auto* failure=std::get_if<host::Completed::kFailed>(&completed.result))Trace("profile failure="+std::to_string(static_cast<int>(failure->code)));
  if(auto* addition=std::get_if<host::Completed::kProfileAddition>(&completed.result))Trace("profile addition outcome="+std::to_string(static_cast<int>(addition->outcome)));
  const auto op=it->first;
  auto& p=it->second;
  // Native name checks race with core sync reconciliation. Re-enter only
  // the exact idempotent creation operation in this same mount; core will
  // look up any durable dispatch. Never mint a new ID or retry an unknown
  // completion, and bound conflicts rather than looping indefinitely.
  const auto* failed=std::get_if<host::Completed::kFailed>(&completed.result);
  if(!p.rename && failed && failed->code==host::StoreErrorCode::kStaleSession && p.stale_retries++<3){
    host::Submission retry;retry.work=host::AddProfile{op,store_id_,p.name};
    p.ticket=0;const std::weak_ptr<int> alive=alive_;
    if(!post_(std::move(retry),[this,alive,op](bool ok,uint64_t ticket){if(!alive.expired())Accepted(op,ok,ticket);}))
      Finish(op,Status::kUnresolved);
    return;
  }
  Status failure=Status::kUnresolved;
  if (!p.rename) {
    if (auto* a=std::get_if<host::Completed::kProfileAddition>(&completed.result)) {
      if (a->outcome==host::ProfileAdditionOutcome::kAdded && !a->profile.empty() && !a->name.empty()) {
        p.profile=a->profile; p.name=a->name; p.receipt=true;
      } else if (a->outcome!=host::ProfileAdditionOutcome::kUnresolved) failure=Status::kRefused;
    }
  } else if (auto* a=std::get_if<host::Completed::kLocalProfileRename>(&completed.result)) {
    if ((a->outcome==host::LocalProfileRenameOutcome::kRenamed ||
         a->outcome==host::LocalProfileRenameOutcome::kUnchanged) && !a->name.empty()) {
      p.name=a->name; p.receipt=true;
    } else if (a->outcome!=host::LocalProfileRenameOutcome::kUnresolved) failure=Status::kRefused;
  }
  if (!p.receipt) { Finish(op,failure); return; }
  ViewChanged();
}
bool ProfileWork::Current() const {
  auto s=store_.snapshot();
  return !retired_ && s && s->account==account_ && s->store==store_id_ &&
      s->generation==generation_ && store_.route()==BrowserStore::Route::kCore;
}
void ProfileWork::ViewChanged() {
  if (retired_) return;
  auto s=store_.snapshot();
  if (!s || s->account!=account_ || s->store!=store_id_ || s->generation!=generation_ ||
      store_.route()!=BrowserStore::Route::kCore) { Retire(); return; }
  if (s->stale.Has(host::Family::kProfiles) || !s->profiles) return;
  std::vector<std::string> ready;
  for (const auto& [op,p]:pending_) if (p.receipt) {
    for (const auto& row:s->profiles->profiles)
      if (row.id==p.profile && row.available && !row.device_only && row.display_name==p.name) {
        ready.push_back(op); break;
      }
  }
  // A callback may destroy/retire this owner. Do not touch it afterwards.
  const std::weak_ptr<int> alive=alive_;
  for (const auto& op:ready) {
    Finish(op,Status::kApplied);
    if (alive.expired()) return;
  }
}
void ProfileWork::Finish(const std::string& op, Status status) {
  auto it=pending_.find(op); if (it==pending_.end()) return;
  auto p=std::move(it->second); pending_.erase(it);
  auto committed=committed_;std::weak_ptr<int> alive=alive_;
  p.done({status,op,std::move(p.profile),std::move(p.name)});
  if(status==Status::kApplied && !alive.expired() && committed)committed();
}
void ProfileWork::Retire() {
  if (retired_) return;
  retired_=true;
  auto cancelled=std::move(pending_); pending_.clear();
  // Everything this loop uses is detached before the first client callback.
  for (auto& [op,p]:cancelled)
    p.done({Status::kRetired,op,std::move(p.profile),std::move(p.name)});
}
}
