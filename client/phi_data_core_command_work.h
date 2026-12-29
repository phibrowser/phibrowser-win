// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_COMMAND_WORK_H_
#define PHI_DATA_CORE_COMMAND_WORK_H_
#include "client/phi_data_core_profile_work.h"
namespace phi_client::data_core {
// UI-sequence command receipts. No optimistic writes to either persistence
// store. A successful outcome waits for a fresh publication at its revision.
// Post obeys ProfileWork's asynchronous, admission-before-completion contract.
// kCompleted means the command's typed outcome is durable and published; an
// outcome such as PinScopeRequested is still an intent, not its later effect.
class CommandWork {
 public:
  enum class Status { kCompleted, kRefused, kUnresolved, kRetired };
  struct Result { Status status; std::string operation; std::optional<host::Outcome> outcome; };
  using Done = std::function<void(Result)>;
  static const char* Failure(const Result& result){
    if(result.status==Status::kRetired)return "core_account_retired";
    if(result.status==Status::kRefused){
      if(!result.outcome)return "core_not_admitted";
      const auto* rejection=std::get_if<host::Outcome::kRejected>(&result.outcome->kind);
      return rejection && rejection->code==host::RejectionCode::kStaleRevision ? "core_write_conflict" : "core_command_rejected";
    }
    return "core_command_unsettled";
  }
  CommandWork(const BrowserStore& store, ProfileWork::Post post,std::function<void()> committed = {});
  ~CommandWork();
  bool Submit(std::string operation, host::Command command, Done done);
  void Completed(const host::Completed& completed);
  void ViewChanged();
  void Retire();
 private:
  struct Pending { uint64_t ticket=0; int64_t submitted_revision=0; std::optional<host::Outcome> outcome; Done done; };
  bool Current() const;
  void Accepted(const std::string& operation, bool ok, uint64_t ticket);
  void Finish(const std::string& operation, Status status);
  const BrowserStore& store_;
  ProfileWork::Post post_;
  std::function<void()> committed_;
  std::string account_, store_id_;
  uint64_t generation_=0;
  std::map<std::string,Pending> pending_;
  std::set<std::string> used_;
  std::shared_ptr<int> alive_=std::make_shared<int>(0);
  bool retired_=false;
};
}
#endif
