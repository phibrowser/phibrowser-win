// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_JOURNAL_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_JOURNAL_H_

#include <map>
#include <set>
#include <string>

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
// A journal found unusable once stays refused: a `.blocked` file is left
// beside it, and the journal itself is left in place.
PhiArcJournalLoad PhiLoadArcJournal(const std::wstring& path,
                                    PhiArcJournal* out);
bool PhiSaveArcJournal(const std::wstring& path, const PhiArcJournal& journal);
// Moves an unreadable journal aside (kept beside it, renamed), once the user
// accepted that a rerun may copy again what it recorded. True when `path`
// is gone.
bool PhiSetArcJournalAside(const std::wstring& path);

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_ARC_MIGRATION_JOURNAL_H_
