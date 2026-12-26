// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_STORE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_STORE_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"

struct sqlite3;

namespace phi_client {

// The Mac's TabArchiveRecord (Sources/States/TabArchive/TabArchiveRecord.swift,
// 52a6f6e2): one idle tab or split Auto Archive closed. `payload` on disk is
// this record as the Mac's Codable JSON, so the two stores read alike.
struct PhiTabArchiveRecord {
  struct Member {
    std::string url;
    std::string title;
  };
  std::string id;
  int64_t archived_at_ms = 0;
  // Latest pane activity used for the idle decision; 0 = unknown.
  int64_t last_active_at_ms = 0;
  std::string source_profile_id;
  std::string source_space_id;
  std::string source_space_name;
  bool from_kiosk = false;
  // "autoArchived" | "manuallyArchived" (its own column, as V15's ZREASON).
  std::string reason = "autoArchived";
  std::vector<Member> members;
  std::string split_layout;  // "" for a single page.
  double split_ratio = 0.5;
  std::vector<double> split_fractions;  // Splits wider than two.
  bool pending = false;

  // The pane shares a restore re-forms the split with.
  std::vector<double> PaneFractions() const;
  std::string PayloadJson() const;
  static bool FromPayload(const std::string& json, PhiTabArchiveRecord* out);
};

// TabArchivePreference: per profile. `idle_minutes` 0 is Off; a negative
// value is seconds (the Mac's developer-only sub-minute settings).
struct PhiTabArchivePreference {
  int idle_minutes = 0;
  int64_t enabled_at_ms = 0;  // 0 = never enabled.
  int64_t IntervalMs() const;
  bool IsDue(int64_t last_used_ms, int64_t now_ms) const;
};

// Evidence of an interrupted restore. It does not establish whether the
// browser created tabs and must not by itself authorize release.
struct PhiTabArchiveRestoreHold {
  std::string operation;
  std::string space_id;
  std::vector<std::string> entry_ids;
};

// URL policy (TabArchiveRecord.isArchivableURL / closesWithoutArchive).
bool PhiTabArchiveIsArchivableUrl(const std::string& url);
bool PhiTabArchiveClosesWithoutArchive(const std::string& url);
// TabArchiveActivity.key: profile, Space and URL joined by U+001F.
std::string PhiTabArchiveActivityKey(const std::string& profile_id,
                                     const std::string& space_id,
                                     const std::string& url);

// The three local V15 models (TabArchiveModel, TabArchivePreferenceModel,
// TabArchiveActivityModel) as SQLite tables. They live in their OWN file,
// <account>/localDB/TabArchive.sqlite, beside the account's LocalStore: that
// store is the shared phi-client-core's (format 13, synced entities), and the
// archive is local only — none of these rows is ever synced. One store per
// data account; the coordinator reopens it with the account.
class PhiTabArchiveStore {
 public:
  PhiTabArchiveStore();
  ~PhiTabArchiveStore();
  PhiTabArchiveStore(const PhiTabArchiveStore&) = delete;
  PhiTabArchiveStore& operator=(const PhiTabArchiveStore&) = delete;

  // `dir` is the account's localDB folder (UTF-8). Closes any open store.
  bool Open(const std::string& dir);
  void Close();
  bool is_open() const { return db_ != nullptr; }
  // Changes each Open, so a caller can tell the account moved under it.
  uint64_t generation() const { return generation_; }

  // --- Archives ---
  bool Save(const PhiTabArchiveRecord& record);
  // Every record in one transaction: all saved, or none.
  bool Save(const std::vector<PhiTabArchiveRecord>& records);
  bool Remove(const std::vector<std::string>& ids);
  // A reserved restore is an ambiguous outcome after interruption. Only an
  // exact completion may remove its records; an unknown outcome remains held.
  bool ReserveRestore(const std::string& operation,
                      const std::string& space,
                      const std::vector<PhiTabArchiveRecord>& records);
  bool CompleteRestore(const std::string& operation,
                       const std::vector<std::string>& succeeded);
  // Returns false on read failure, not an answer that there is no hold.
  bool HasUnresolvedRestore(bool* held) const;
  // An empty optional means no hold; false means the evidence is unreadable.
  bool ReadUnresolvedRestore(std::optional<PhiTabArchiveRestoreHold>* hold) const;
  std::optional<PhiTabArchiveRecord> Get(const std::string& id) const;
  // Newest first; `include_pending` false hides records whose close is in
  // flight. Empty `profile_id` = every profile.
  std::vector<PhiTabArchiveRecord> List(const std::string& profile_id,
                                        bool include_pending) const;
  // A profile's archives go with the profile.
  bool RemoveProfile(const std::string& profile_id);

  // --- Preferences ---
  std::map<std::string, PhiTabArchivePreference> Preferences() const;
  // Turning Auto Archive on starts the idle clock now (enabledAt), so tabs
  // already idle are not closed at once; Off clears it.
  bool SetPreference(const std::string& profile_id,
                     int idle_minutes,
                     int64_t now_ms);

  // --- Activity ---
  std::map<std::string, int64_t> Activity(
      const std::set<std::string>& keys) const;
  bool SaveActivity(
      const std::map<std::string, std::pair<std::string, int64_t>>& updates);
  bool PruneActivity(int64_t before_ms);

 private:
  bool Exec(const char* sql) const;

  RAW_PTR_EXCLUSION sqlite3* db_ = nullptr;
  uint64_t generation_ = 0;
};

// Tabs the user closed, archived when their profile's Auto Archive is on
// (GitHub issue 33). Each draft carries the source profile, Space, members
// and split shape; one whose profile is Off, or with a member URL that is
// not archivable, is skipped whole. The rest are saved committed (the tabs
// are already gone), reason "manuallyArchived", stamped `now_ms`, with ids
// from `new_id`, in one transaction. Returns the ids saved, in draft order
// (none if the transaction failed).
std::vector<std::string> PhiTabArchiveSaveClosed(
    PhiTabArchiveStore& store,
    std::vector<PhiTabArchiveRecord> drafts,
    int64_t now_ms,
    const std::function<std::string()>& new_id);

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_STORE_H_
