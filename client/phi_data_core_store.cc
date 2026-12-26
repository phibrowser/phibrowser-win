// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_store.h"
namespace phi_client::data_core {
bool BrowserStore::Bind(std::string account, uint64_t generation) {
  if (account.empty() || !generation || generation <= generation_ ||
      (route_ != Route::kLegacy && !retired_)) return false;
  account_ = std::move(account);
  generation_ = generation;
  sequence_ = 0;
  snapshot_.reset();
  display_snapshot_.reset();
  route_ = Route::kWaiting;
  retired_ = false;
  return true;
}
bool BrowserStore::Install(std::shared_ptr<const StoreSnapshot> next) {
  if (!next || route_ == Route::kLegacy || route_ == Route::kUnavailable || next->account != account_ ||
      next->generation != generation_ || next->sequence <= sequence_ ||
      next->revision < 0 ||
      (snapshot_ && (next->store != snapshot_->store ||
                     next->revision < snapshot_->revision))) return false;
  if (next->available && (next->store.empty() || !next->profiles ||
      !next->spaces || !next->pins || !next->bookmarks || !next->rules ||
      !next->settings)) return false;
  sequence_ = next->sequence;
  route_ = next->available ? Route::kCore : Route::kUnavailable;
  snapshot_ = std::move(next);
  if (snapshot_->available && snapshot_->stale.empty()) display_snapshot_ = snapshot_;
  return true;
}
void BrowserStore::Retire() {
  route_ = Route::kUnavailable;
  retired_ = true;
  account_.clear();
  snapshot_.reset();
  display_snapshot_.reset();
}
std::optional<host::Submission> BrowserStore::Command(
    std::string operation, host::Command command) const {
  if (route_ != Route::kCore || !snapshot_ || !snapshot_->stale.empty() ||
      operation.size()!=16 || command.kind.index() == 0) return std::nullopt;
  host::ExecuteCommand execute;
  execute.operation = std::move(operation);
  execute.store = snapshot_->store;
  execute.expected_revision = snapshot_->revision;
  execute.command = std::move(command);
  host::Submission submission;
  submission.work = std::move(execute);
  return submission;
}
}
