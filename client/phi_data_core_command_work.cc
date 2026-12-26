// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_command_work.h"
#include "client/phi_data_core_trace.h"
namespace phi_client::data_core {
CommandWork::CommandWork(const BrowserStore& store, ProfileWork::Post post,std::function<void()> committed)
    :store_(store),post_(std::move(post)),committed_(std::move(committed)) {
  if(auto s=store.snapshot()){account_=s->account;store_id_=s->store;generation_=s->generation;}
}
CommandWork::~CommandWork(){alive_.reset();}
bool CommandWork::Current()const {
  auto s=store_.snapshot();
  return !retired_ && s && store_.route()==BrowserStore::Route::kCore &&
      s->account==account_ && s->store==store_id_ && s->generation==generation_;
}
bool CommandWork::Submit(std::string op,host::Command command,Done done){
  if(!Current() || !post_ || !done || used_.contains(op) || pending_.size()>=128 || used_.size()>=65536)return false;
  auto submission=store_.Command(op,std::move(command));if(!submission)return false;
  used_.insert(op);
  pending_.emplace(op,Pending{0,store_.snapshot()->revision,{},std::move(done)});
  std::weak_ptr<int> alive=alive_;
  if(!post_(std::move(*submission),[this,alive,op](bool ok,uint64_t ticket){
      if(!alive.expired())Accepted(op,ok,ticket);
    })){pending_.erase(op);return false;}
  return true;
}
void CommandWork::Accepted(const std::string& op,bool ok,uint64_t ticket){
  Trace("command admitted="+std::to_string(ok)+" ticket="+std::to_string(ticket)+" current="+std::to_string(Current()));
  if(!Current()){Retire();return;}
  auto it=pending_.find(op);if(it==pending_.end())return;
  if(!ok || !ticket){Finish(op,Status::kRefused);return;}
  if(it->second.ticket){Retire();return;}
  for(const auto& [other,p]:pending_)if(other!=op && p.ticket==ticket){Retire();return;}
  it->second.ticket=ticket;
}
void CommandWork::Completed(const host::Completed& c){
  if(!Current()){Retire();return;}
  if(!c.ticket)return;
  auto it=pending_.begin();while(it!=pending_.end() && it->second.ticket!=c.ticket)++it;
  if(it==pending_.end() || it->second.outcome)return;
  auto op=it->first;
  const auto* outcome=std::get_if<host::Completed::kOutcome>(&c.result);
  if(!outcome || outcome->revision<it->second.submitted_revision || outcome->kind.index()==0){Finish(op,Status::kUnresolved);return;}
  it->second.outcome=*outcome;
  if(outcome->kind.index()==host::Outcome::kRejected){Finish(op,Status::kRefused);return;}
  ViewChanged();
}
void CommandWork::ViewChanged(){
  if(retired_)return;
  if(!Current()){Retire();return;}
  auto s=store_.snapshot();if(!s->stale.empty())return;
  std::vector<std::string> ready;
  for(const auto& [op,p]:pending_)if(p.outcome && s->revision>=p.outcome->revision)ready.push_back(op);
  std::weak_ptr<int> alive=alive_;
  for(const auto& op:ready){Finish(op,Status::kCompleted);if(alive.expired())return;}
}
void CommandWork::Finish(const std::string& op,Status status){
  Trace("command finish status="+std::to_string(static_cast<int>(status)));
  auto it=pending_.find(op);if(it==pending_.end())return;
  auto p=std::move(it->second);pending_.erase(it);
  const bool changed=status==Status::kCompleted && p.outcome && p.outcome->kind.index()!=host::Outcome::kUnchanged;
  auto committed=committed_;std::weak_ptr<int> alive=alive_;
  p.done({status,op,std::move(p.outcome)});
  if(changed && !alive.expired() && committed)committed();
}
void CommandWork::Retire(){
  Trace("command owner retired route="+std::to_string(static_cast<int>(store_.route())));
  if(retired_)return;
  retired_=true;auto pending=std::move(pending_);pending_.clear();
  for(auto& [op,p]:pending)p.done({Status::kRetired,op,std::move(p.outcome)});
}
}
