// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_HISTORY_SERVICE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_HISTORY_SERVICE_H_

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"

namespace phi_framework {
class PhiFramework;
}

namespace phi_client {

// One visible top-level visit (the Mac's PhiHistoryVisit).
struct PhiHistoryVisit {
  std::string id;  // Opaque, only valid for its profile.
  std::string url;
  std::string title;
  double time = 0;  // Seconds since 1970.
};

// The matching visits of one full URL on one local day (PhiHistoryGroup).
struct PhiHistoryGroup {
  std::string id;
  PhiHistoryVisit latest;
  double day_start = 0;
  int count = 0;
};

// The framework's PhiHistoryStatus.
enum class PhiHistoryStatus : int {
  kOk = 0,
  kInvalidProfile = 1,
  kInvalidQuery = 2,
  kInvalidCursor = 3,
  kMissingAnchor = 4,
  kTooMany = 5,
  kUnavailable = 6,
  kCancelled = 7,
  kDisallowed = 8,
};

// What QueryHistory takes (phi_framework_api.h).
struct PhiHistoryQuery {
  std::string kind = "visits";  // visits | groups | groupVisits | context
  std::string keyword;
  std::string host;
  double begin = 0;
  double end = 0;
  std::vector<double> day_starts;
  std::string group_id;
  std::string anchor_visit_id;
  bool older = true;
  std::string cursor;
  int limit = 50;
};

struct PhiHistoryResults {
  PhiHistoryStatus status = PhiHistoryStatus::kUnavailable;
  std::vector<PhiHistoryVisit> visits;
  std::vector<PhiHistoryGroup> groups;
  std::string next_cursor;
};

struct PhiHistoryDeletion {
  PhiHistoryStatus status = PhiHistoryStatus::kUnavailable;
  std::vector<std::string> deleted;
  std::vector<std::string> already_gone;
  std::vector<std::string> failed;
};

// The client's side of the framework's native History calls (ABI 12): turns
// each request into a callback and fans OnHistoryChanged out. Process-wide,
// UI thread only, like the framework it fronts.
class PhiHistoryService {
 public:
  using PageDone = std::function<void(const PhiHistoryResults&)>;
  using DeletionDone = std::function<void(const PhiHistoryDeletion&)>;
  using ExistingDone =
      std::function<void(PhiHistoryStatus, const std::set<std::string>&)>;
  using StatusDone = std::function<void(PhiHistoryStatus)>;
  // profile id, change (0 visit added, 1 visits deleted).
  using ChangeObserver = std::function<void(const std::string&, int)>;

  static PhiHistoryService& Get();

  void Init(phi_framework::PhiFramework* framework);
  bool available() const { return framework_ != nullptr; }

  // Each returns the request id (0 when nothing started: `done` then runs
  // from the caller's turn with kUnavailable).
  int64_t Query(const std::string& profile_id,
                const PhiHistoryQuery& query,
                PageDone done);
  void Cancel(const std::string& profile_id, int64_t request_id);
  int64_t Delete(const std::string& profile_id,
                 const std::vector<std::string>& visit_ids,
                 DeletionDone done);
  int64_t Existing(const std::string& profile_id,
                   const std::vector<std::string>& visit_ids,
                   ExistingDone done);
  // `period`: 0 last hour … 4 all time (browsing_data::TimePeriod).
  int64_t Clear(const std::string& profile_id,
                int period,
                bool include_site_data_and_cache,
                StatusDone done);
  // "" when unusable.
  std::string NormalizeHost(const std::string& input);

  int AddObserver(ChangeObserver observer);
  void RemoveObserver(int token);

  // From the dispatcher.
  void OnReply(int64_t request_id, int status, const char* payload);
  void OnChanged(const char* profile_id, int change);

 private:
  PhiHistoryService();
  ~PhiHistoryService();

  RAW_PTR_EXCLUSION phi_framework::PhiFramework* framework_ = nullptr;
  std::map<int64_t, std::function<void(int, const std::string&)>> pending_;
  std::map<int, ChangeObserver> observers_;
  int next_observer_ = 1;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_HISTORY_SERVICE_H_
