// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_PROFILE_WORK_H_
#define PHI_DATA_CORE_PROFILE_WORK_H_
#include "client/phi_data_core_store.h"
#include <functional>
#include <map>
#include <set>

namespace phi_client::data_core {
// One UI sequence and one mount. Post must deliver admission before that
// ticket's Completed, on this same sequence (never inline). The owner retires
// this object before destroying its BrowserStore. Admission is not success:
// only a typed receipt AND a fresh matching view complete a profile mutation.
class ProfileWork {
 public:
  enum class Status { kApplied, kRefused, kUnresolved, kRetired };
  struct Result { Status status; std::string operation, profile, name; };
  using Done = std::function<void(Result)>;
  using Admission = std::function<void(bool, uint64_t)>;
  using Post = std::function<bool(host::Submission, Admission)>;
  ProfileWork(const BrowserStore& store, Post post,std::function<void()> committed = {});
  ~ProfileWork();
  bool Add(std::string operation, std::string name, Done done);
  bool Rename(std::string operation, std::string profile, std::string name, Done done);
  void Completed(const host::Completed& completed);
  void ViewChanged();
  void Retire();
 private:
  struct Pending {
    bool rename = false, receipt = false;
    uint64_t ticket = 0;
    std::string profile, name;
    Done done;
    unsigned stale_retries = 0;
  };
  bool Begin(std::string operation, std::string profile, std::string name, bool rename, Done done);
  void Accepted(const std::string& operation, bool ok, uint64_t ticket);
  void Finish(const std::string& operation, Status status);
  bool Current() const;
  const BrowserStore& store_;
  Post post_;
  std::function<void()> committed_;
  std::map<std::string, Pending> pending_;
  // IDs never recycled during this mount, even after a refused admission.
  std::set<std::string> used_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
  std::string account_, store_id_;
  uint64_t generation_ = 0;
  bool retired_ = false;
};
}
#endif
