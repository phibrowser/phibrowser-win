// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_JOURNAL_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_JOURNAL_H_

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "base/values.h"

namespace phi_client {

// What "Migrate from Arc…" has done for one account, kept next to the
// account's phi_arc_migrations marker. The ids of what it creates are
// derived (phi_arc_migration_ids.h), so a rerun finds them on its own; the
// journal adds what the ids cannot tell: which Phi profile an Arc profile
// went to (the framework picks profile ids), and which Arc items were
// landed, so one the user removed since is not brought back.

struct PhiArcJournalSpace {
  std::string target;              // The Phi Space id, set once it exists.
  std::set<std::string> landed;    // Arc item ids landed as its bookmarks.
};

struct PhiArcJournalProfile {
  enum class Data { kNone, kRequested, kDone };
  std::string target;              // The Phi profile id; "" = requested only.
  std::string requested_name;      // The name the profile was requested as.
  std::set<std::string> profiles_before;  // Profile ids at that request.
  Data data = Data::kNone;         // History, cookies and extensions.
  // When this profile's history import was last asked for (seconds since
  // 1970); 0 once its history is known to be on disk (PHI-2465). Chromium
  // writes imported history to disk up to 10 s after the importer reports
  // done, so a Phi killed before that has neither the history nor a way to
  // know: a later run looks for visits older than this in the profile and
  // imports the history again when there are none. Optional in the file
  // (absent = 0), so an older build still reads the journal.
  double history_at = 0;
  std::string pin_scope;           // PhiPinScopeName at the first pin write.
  std::map<std::string, PhiArcJournalSpace> spaces;  // By Arc Space id.
  // Arc ids landed as pins, by pin scope key (PhiArcPinScope).
  std::map<std::string, std::set<std::string>> pins;
};

struct PhiArcJournal {
  std::map<std::string, PhiArcJournalProfile> profiles;  // By Arc dir.
};

base::DictValue PhiArcJournalToDict(const PhiArcJournal& journal);
// False when `dict` is not a journal this build reads.
bool PhiArcJournalFromDict(const base::DictValue& dict, int schema,
                           PhiArcJournal* out);

// No migration may run on anything but kAbsent or kOk: without the journal
// a rerun would land a second copy of what it records.
enum class PhiArcJournalLoad {
  kAbsent,      // No migration recorded with a journal.
  kOk,
  kBusy,        // The file could not be opened (locked): try again later.
  kNewer,       // Written by a newer build: updating Phi reads it again.
  kUnreadable,  // Damaged: only PhiSetArcJournalAside() gets past it.
};

std::wstring PhiArcJournalPath(const std::wstring& account_dir);
// Only reads: nothing is written, whatever the outcome.
PhiArcJournalLoad PhiLoadArcJournal(const std::wstring& path,
                                    PhiArcJournal* out);
bool PhiSaveArcJournal(const std::wstring& path, const PhiArcJournal& journal);
// Moves an unreadable journal aside (kept beside it, renamed), once the user
// accepted that a rerun may copy again what it recorded. True when `path`
// is gone.
bool PhiSetArcJournalAside(const std::wstring& path);

// Writes journals off the UI thread, one at a time and in the order they
// were posted. A write still queued when a newer one for the same file comes
// in is dropped: each holds the whole journal, so the newer one covers it.
// After each write `notify` runs on the writer's thread (the owner posts
// itself a message from there) and TakeResults hands the outcomes over.
class PhiArcJournalWriter {
 public:
  struct Result {
    uint64_t seq = 0;  // The newest write this result covers.
    bool ok = false;
  };
  // How long the destructor waits for what is still queued (PHI-2465).
  static constexpr unsigned kStopTimeoutMs = 2000;

  explicit PhiArcJournalWriter(
      std::function<void()> notify,
      std::function<bool(const std::wstring&, const PhiArcJournal&)> write =
          PhiSaveArcJournal);
  // Writes what is still queued, then stops: at most kStopTimeoutMs. A
  // write still running then (a stalled disk) is left to finish on its own
  // and nothing is written after it; the destructor does not wait for it.
  ~PhiArcJournalWriter();

  PhiArcJournalWriter(const PhiArcJournalWriter&) = delete;
  PhiArcJournalWriter& operator=(const PhiArcJournalWriter&) = delete;

  // `seq` grows with each call.
  void Post(std::wstring path, PhiArcJournal journal, uint64_t seq);
  // Waits until everything posted so far is written (or failed), at most
  // `timeout_ms`; false on timeout.
  bool Flush(unsigned timeout_ms);
  std::vector<Result> TakeResults();

 private:
  struct Job {
    std::wstring path;
    PhiArcJournal journal;
    uint64_t seq = 0;
  };
  // Shared with the thread, which may outlive the writer (see above).
  struct State {
    std::function<void()> notify;
    std::function<bool(const std::wstring&, const PhiArcJournal&)> write;
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable idle;
    std::deque<Job> jobs;
    std::vector<Result> results;
    bool busy = false;
    bool stopping = false;
    bool finished = false;  // Run returned.
  };
  static void Run(std::shared_ptr<State> state);

  const std::shared_ptr<State> state_;
  std::thread thread_;  // Last: started once the rest is set.
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_JOURNAL_H_
