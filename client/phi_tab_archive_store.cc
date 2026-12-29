// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_tab_archive_store.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "third_party/sqlite/sqlite3.h"

namespace phi_client {

namespace {

constexpr char kFilename[] = "TabArchive.sqlite";

// The V15 models, one table each (TabDataModelSchemaV15.swift).
constexpr char kSchema[] =
    "CREATE TABLE IF NOT EXISTS tabArchive ("
    " id TEXT PRIMARY KEY NOT NULL,"
    " profileId TEXT NOT NULL,"
    " spaceId TEXT NOT NULL,"
    " archivedAt INTEGER NOT NULL,"
    " reason TEXT NOT NULL DEFAULT 'autoArchived',"
    " payload TEXT NOT NULL,"
    " isPending INTEGER NOT NULL);"
    "CREATE INDEX IF NOT EXISTS tabArchiveProfile"
    " ON tabArchive(profileId, archivedAt);"
    "CREATE TABLE IF NOT EXISTS tabArchivePreference ("
    " profileId TEXT PRIMARY KEY NOT NULL,"
    " idleMinutes INTEGER NOT NULL DEFAULT 0,"
    " enabledAt INTEGER);"
    "CREATE TABLE IF NOT EXISTS tabArchiveActivity ("
    " key TEXT PRIMARY KEY NOT NULL,"
    " profileId TEXT NOT NULL,"
    " lastUsedAt INTEGER NOT NULL);"
    "CREATE TABLE IF NOT EXISTS phiArchiveRestore ("
    " operation TEXT PRIMARY KEY NOT NULL, spaceId TEXT NOT NULL,"
    " completed INTEGER NOT NULL CHECK(completed IN (0,1)));"
    "CREATE TABLE IF NOT EXISTS phiArchiveRestoreEntry ("
    " operation TEXT NOT NULL, entryId TEXT NOT NULL,"
    " restored INTEGER NOT NULL DEFAULT 0 CHECK(restored IN (0,1)),"
    " PRIMARY KEY(operation,entryId));";

std::string Lower(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
  });
  return out;
}

// Scheme, host and first path segment of `url` (lowercase), the parts the
// Mac's policy reads; false when there is no scheme.
bool SplitUrl(const std::string& url,
              std::string* scheme,
              std::string* host,
              std::string* first_segment) {
  const size_t colon = url.find(':');
  if (colon == std::string::npos || colon == 0) {
    return false;
  }
  *scheme = Lower(std::string_view(url).substr(0, colon));
  host->clear();
  first_segment->clear();
  std::string_view rest = std::string_view(url).substr(colon + 1);
  if (rest.substr(0, 2) != "//") {
    return true;
  }
  rest.remove_prefix(2);
  const size_t end = rest.find_first_of("/?#");
  std::string_view authority = rest.substr(0, end);
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) {
    authority.remove_prefix(at + 1);
  }
  if (const size_t port = authority.rfind(':');
      port != std::string_view::npos && authority.find(']') ==
                                            std::string_view::npos) {
    authority = authority.substr(0, port);
  }
  *host = Lower(authority);
  if (end != std::string_view::npos && rest[end] == '/') {
    std::string_view path = rest.substr(end + 1);
    *first_segment = Lower(path.substr(0, path.find_first_of("/?#")));
  }
  return true;
}

class Statement {
 public:
  Statement(sqlite3* db, const char* sql) {
    if (db) {
      sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr);
    }
  }
  ~Statement() { sqlite3_finalize(stmt_); }
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;

  bool ok() const { return stmt_ != nullptr; }
  void Text(int index, const std::string& value) {
    sqlite3_bind_text(stmt_, index, value.data(),
                      static_cast<int>(value.size()), SQLITE_TRANSIENT);
  }
  void Int(int index, int64_t value) { sqlite3_bind_int64(stmt_, index, value); }
  void Null(int index) { sqlite3_bind_null(stmt_, index); }
  int Step() { return sqlite3_step(stmt_); }
  void Reset() {
    sqlite3_reset(stmt_);
    sqlite3_clear_bindings(stmt_);
  }
  std::string ColumnText(int index) const {
    const unsigned char* text = sqlite3_column_text(stmt_, index);
    const int size = sqlite3_column_bytes(stmt_, index);
    return text ? std::string(reinterpret_cast<const char*>(text),
                              static_cast<size_t>(size))
                : std::string();
  }
  int64_t ColumnInt(int index) const {
    return sqlite3_column_int64(stmt_, index);
  }
  bool ColumnNull(int index) const {
    return sqlite3_column_type(stmt_, index) == SQLITE_NULL;
  }

 private:
  sqlite3_stmt* stmt_ = nullptr;
};

double Seconds(int64_t ms) {
  return static_cast<double>(ms) / 1000.0;
}

int64_t Millis(double seconds) {
  return static_cast<int64_t>(std::llround(seconds * 1000.0));
}

}  // namespace

std::vector<double> PhiTabArchiveRecord::PaneFractions() const {
  if (!split_fractions.empty()) {
    return split_fractions;
  }
  return {split_ratio, 1.0 - split_ratio};
}

std::string PhiTabArchiveRecord::PayloadJson() const {
  // The Mac's Codable keys; dates as seconds since 1970.
  base::DictValue out;
  out.Set("id", id);
  out.Set("archivedAt", Seconds(archived_at_ms));
  if (last_active_at_ms > 0) {
    out.Set("lastActiveAt", Seconds(last_active_at_ms));
  }
  out.Set("sourceProfileId", source_profile_id);
  out.Set("sourceSpaceId", source_space_id);
  out.Set("sourceSpaceName", source_space_name);
  out.Set("fromKiosk", from_kiosk);
  base::ListValue list;
  for (const Member& member : members) {
    base::DictValue item;
    item.Set("url", member.url);
    item.Set("title", member.title);
    list.Append(std::move(item));
  }
  out.Set("members", std::move(list));
  if (!split_layout.empty()) {
    out.Set("splitLayout", split_layout);
    out.Set("splitRatio", split_ratio);
  }
  if (!split_fractions.empty()) {
    base::ListValue fractions;
    for (double fraction : split_fractions) {
      fractions.Append(fraction);
    }
    out.Set("splitFractions", std::move(fractions));
  }
  std::string json;
  base::JSONWriter::Write(out, &json);
  return json;
}

// static
bool PhiTabArchiveRecord::FromPayload(const std::string& json,
                                      PhiTabArchiveRecord* out) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!dict) {
    return false;
  }
  const auto text = [&](const char* key) {
    const std::string* value = dict->FindString(key);
    return value ? *value : std::string();
  };
  out->id = text("id");
  out->archived_at_ms = Millis(dict->FindDouble("archivedAt").value_or(0));
  out->last_active_at_ms =
      Millis(dict->FindDouble("lastActiveAt").value_or(0));
  out->source_profile_id = text("sourceProfileId");
  out->source_space_id = text("sourceSpaceId");
  out->source_space_name = text("sourceSpaceName");
  out->from_kiosk = dict->FindBool("fromKiosk").value_or(false);
  out->members.clear();
  if (const base::ListValue* members = dict->FindList("members")) {
    for (const base::Value& value : *members) {
      if (!value.is_dict()) {
        continue;
      }
      const std::string* url = value.GetDict().FindString("url");
      const std::string* title = value.GetDict().FindString("title");
      out->members.push_back(
          {url ? *url : std::string(), title ? *title : std::string()});
    }
  }
  out->split_layout = text("splitLayout");
  out->split_ratio = dict->FindDouble("splitRatio").value_or(0.5);
  out->split_fractions.clear();
  if (const base::ListValue* fractions = dict->FindList("splitFractions")) {
    for (const base::Value& value : *fractions) {
      if (value.is_double() || value.is_int()) {
        out->split_fractions.push_back(value.GetDouble());
      }
    }
  }
  return !out->id.empty() && !out->members.empty();
}

int64_t PhiTabArchivePreference::IntervalMs() const {
  return idle_minutes < 0 ? static_cast<int64_t>(-idle_minutes) * 1000
                          : static_cast<int64_t>(idle_minutes) * 60 * 1000;
}

bool PhiTabArchivePreference::IsDue(int64_t last_used_ms,
                                    int64_t now_ms) const {
  if (idle_minutes == 0 || enabled_at_ms == 0) {
    return false;
  }
  return now_ms - std::max(last_used_ms, enabled_at_ms) >= IntervalMs();
}

bool PhiTabArchiveClosesWithoutArchive(const std::string& url) {
  std::string scheme, host, segment;
  if (!SplitUrl(url, &scheme, &host, &segment)) {
    return false;
  }
  if (scheme == "about" || scheme == "blob" || scheme == "data" ||
      scheme == "javascript") {
    return true;
  }
  if (scheme != "chrome" && scheme != "phi") {
    return false;
  }
  // Chromium's debug URLs (kChromeDebugURLs), quit/restart, and pages with
  // nothing to restore.
  static constexpr std::array<std::string_view, 24> kHosts = {
      "newtab",          "conversation",
      "quit",            "restart",
      "badcastcrash",    "blink-oom",
      "checkcrash",      "crash",
      "crashdump",       "delayeduithreadhang",
      "gpuclean",        "gpucrash",
      "gpuhang",         "hang",
      "inducebrowsercrashforrealz", "inducebrowserdcheckforrealz",
      "kill",            "memory-exhaust",
      "memory-pressure-critical", "memory-pressure-moderate",
      "shorthang",       "uithreadhang",
      "v8-oom",          "webuijserror",
  };
  if (std::find(kHosts.begin(), kHosts.end(), host) != kHosts.end()) {
    return true;
  }
  // Settings subpages that open a destructive dialog on load.
  return host == "settings" &&
         (segment == "clearbrowserdata" ||
          segment == "resetprofilesettings" ||
          segment == "triggeredresetprofilesettings");
}

bool PhiTabArchiveIsArchivableUrl(const std::string& url) {
  std::string scheme, host, segment;
  if (PhiTabArchiveClosesWithoutArchive(url) ||
      !SplitUrl(url, &scheme, &host, &segment)) {
    return false;
  }
  return (scheme != "http" && scheme != "https") || !host.empty();
}

std::string PhiTabArchiveActivityKey(const std::string& profile_id,
                                     const std::string& space_id,
                                     const std::string& url) {
  return profile_id + '\x1F' + space_id + '\x1F' + url;
}

PhiTabArchiveStore::PhiTabArchiveStore() = default;

PhiTabArchiveStore::~PhiTabArchiveStore() {
  Close();
}

bool PhiTabArchiveStore::Exec(const char* sql) const {
  return db_ && sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

bool PhiTabArchiveStore::Open(const std::string& dir) {
  Close();
  ++generation_;
  if (dir.empty()) {
    return false;
  }
  const std::string path = dir + "/" + kFilename;
  if (sqlite3_open_v2(path.c_str(), &db_,
                      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                          SQLITE_OPEN_FULLMUTEX,
                      nullptr) != SQLITE_OK) {
    Close();
    return false;
  }
  sqlite3_busy_timeout(db_, 2000);
  // sqlite3_exec reports success even when a journal-mode change returns a
  // different mode. Verify both settings before accepting writes; settlement
  // records cannot be called durable on an unverified connection.
  if (!Exec("PRAGMA journal_mode=WAL;") || !Exec("PRAGMA synchronous=FULL;")) {
    Close();
    return false;
  }
  bool durable = false;
  {
    Statement journal(db_, "PRAGMA journal_mode;");
    Statement sync(db_, "PRAGMA synchronous;");
    durable = journal.ok() && journal.Step() == SQLITE_ROW &&
              Lower(journal.ColumnText(0)) == "wal" && sync.ok() &&
              sync.Step() == SQLITE_ROW && sync.ColumnInt(0) == 2;
  }
  if (!durable || !Exec(kSchema)) {
    Close();
    return false;
  }
  return true;
}

void PhiTabArchiveStore::Close() {
  if (db_) {
    sqlite3_close(db_);
    db_ = nullptr;
  }
}

bool PhiTabArchiveStore::Save(const PhiTabArchiveRecord& record) {
  Statement insert(db_,
                   "INSERT OR REPLACE INTO tabArchive (id, profileId, spaceId,"
                   " archivedAt, reason, payload, isPending)"
                   " SELECT ?, ?, ?, ?, ?, ?, ? WHERE NOT EXISTS ("
                   " SELECT 1 FROM phiArchiveRestoreEntry e"
                   " JOIN phiArchiveRestore o ON o.operation=e.operation"
                   " WHERE e.entryId=? AND o.completed=0);");
  if (!insert.ok()) {
    return false;
  }
  insert.Text(1, record.id);
  insert.Text(2, record.source_profile_id);
  insert.Text(3, record.source_space_id);
  insert.Int(4, record.archived_at_ms);
  insert.Text(5, record.reason.empty() ? "autoArchived" : record.reason);
  insert.Text(6, record.PayloadJson());
  insert.Int(7, record.pending ? 1 : 0);
  insert.Text(8, record.id);
  return insert.Step() == SQLITE_DONE && sqlite3_changes(db_) == 1;
}

bool PhiTabArchiveStore::Save(const std::vector<PhiTabArchiveRecord>& records) {
  if (!Exec("BEGIN;")) {
    return false;
  }
  for (const PhiTabArchiveRecord& record : records) {
    if (!Save(record)) {
      Exec("ROLLBACK;");
      return false;
    }
  }
  if (Exec("COMMIT;")) {
    return true;
  }
  // A failed COMMIT can leave the transaction open: end it, or the next
  // BEGIN on this connection fails.
  Exec("ROLLBACK;");
  return false;
}

bool PhiTabArchiveStore::Remove(const std::vector<std::string>& ids) {
  Statement held(db_, "SELECT EXISTS(SELECT 1 FROM phiArchiveRestoreEntry e "
                      "JOIN phiArchiveRestore o ON o.operation=e.operation "
                      "WHERE e.entryId=? AND o.completed=0);");
  Statement remove(db_, "DELETE FROM tabArchive WHERE id = ?;");
  if (!held.ok() || !remove.ok() || !Exec("BEGIN IMMEDIATE;")) {
    return false;
  }
  for (const std::string& id : ids) {
    held.Text(1, id);
    if (held.Step() != SQLITE_ROW || held.ColumnInt(0) != 0) {
      Exec("ROLLBACK;");
      return false;
    }
    held.Reset();
    remove.Text(1, id);
    if (remove.Step() != SQLITE_DONE) {
      Exec("ROLLBACK;");
      return false;
    }
    remove.Reset();
  }
  if (Exec("COMMIT;")) {
    return true;
  }
  Exec("ROLLBACK;");
  return false;
}

bool PhiTabArchiveStore::HasUnresolvedRestore(bool* held) const {
  if (!held) return false;
  Statement query(db_, "SELECT EXISTS(SELECT 1 FROM phiArchiveRestore WHERE completed=0);");
  if (!query.ok() || query.Step() != SQLITE_ROW) return false;
  *held = query.ColumnInt(0) != 0;
  return true;
}

bool PhiTabArchiveStore::ReadUnresolvedRestore(
    std::optional<PhiTabArchiveRestoreHold>* hold) const {
  if (!hold || !Exec("BEGIN;")) return false;
  auto fail = [&] { Exec("ROLLBACK;"); return false; };
  std::optional<PhiTabArchiveRestoreHold> result;
  {
    Statement op(db_, "SELECT operation,spaceId FROM phiArchiveRestore WHERE completed=0;");
    if (!op.ok()) return fail();
    int step = op.Step();
    if (step == SQLITE_ROW) {
      result.emplace();
      result->operation = op.ColumnText(0);
      result->space_id = op.ColumnText(1);
      if (result->operation.empty() || result->space_id.empty() || op.Step() != SQLITE_DONE)
        return fail();
      Statement entries(db_, "SELECT e.entryId FROM phiArchiveRestoreEntry e "
                             "JOIN tabArchive a ON a.id=e.entryId "
                             "WHERE e.operation=? AND e.restored=0 AND a.isPending=0 ORDER BY e.entryId;");
      Statement count(db_, "SELECT count(*) FROM phiArchiveRestoreEntry WHERE operation=?;");
      if (!entries.ok() || !count.ok()) return fail();
      entries.Text(1, result->operation);
      while ((step = entries.Step()) == SQLITE_ROW) {
        auto id = entries.ColumnText(0);
        if (id.empty()) return fail();
        result->entry_ids.push_back(std::move(id));
      }
      count.Text(1, result->operation);
      if (step != SQLITE_DONE || count.Step() != SQLITE_ROW || result->entry_ids.empty() ||
          count.ColumnInt(0) != static_cast<int64_t>(result->entry_ids.size())) return fail();
    } else if (step != SQLITE_DONE) {
      return fail();
    }
  }
  if (!Exec("COMMIT;")) return fail();
  *hold = std::move(result);
  return true;
}

bool PhiTabArchiveStore::ReserveRestore(const std::string& operation,
                                        const std::string& space,
                                        const std::vector<PhiTabArchiveRecord>& records) {
  std::set<std::string> ids;
  for (const auto& record : records) {
    if (record.id.empty() || record.pending || !ids.insert(record.id).second) return false;
  }
  if (operation.empty() || space.empty() || ids.empty() || !Exec("BEGIN IMMEDIATE;")) return false;
  auto fail = [&] { Exec("ROLLBACK;"); return false; };
  bool held = false;
  if (!HasUnresolvedRestore(&held) || held) return fail();
  Statement op(db_, "INSERT INTO phiArchiveRestore(operation,spaceId,completed) VALUES(?,?,0);");
  Statement available(db_, "SELECT profileId,spaceId,archivedAt,reason,payload,isPending FROM tabArchive WHERE id=?;");
  Statement entry(db_, "INSERT INTO phiArchiveRestoreEntry(operation,entryId,restored) VALUES(?,?,0);");
  if (!op.ok() || !available.ok() || !entry.ok()) return fail();
  op.Text(1, operation); op.Text(2, space);
  if (op.Step() != SQLITE_DONE) return fail();
  for (const auto& record : records) {
    available.Text(1, record.id);
    PhiTabArchiveRecord current;
    if (available.Step() != SQLITE_ROW || available.ColumnInt(5) ||
        available.ColumnText(0) != record.source_profile_id ||
        available.ColumnText(1) != record.source_space_id ||
        available.ColumnInt(2) != record.archived_at_ms ||
        available.ColumnText(3) != record.reason ||
        !PhiTabArchiveRecord::FromPayload(available.ColumnText(4), &current) ||
        current.id != record.id || current.PayloadJson() != record.PayloadJson()) return fail();
    available.Reset();
    entry.Text(1, operation); entry.Text(2, record.id);
    if (entry.Step() != SQLITE_DONE) return fail();
    entry.Reset();
  }
  if (Exec("COMMIT;")) return true;
  return fail();
}

bool PhiTabArchiveStore::CompleteRestore(const std::string& operation,
                                         const std::vector<std::string>& succeeded) {
  if (operation.empty() ||
      std::set<std::string>(succeeded.begin(), succeeded.end()).size() != succeeded.size() ||
      !Exec("BEGIN IMMEDIATE;")) return false;
  auto fail = [&] { Exec("ROLLBACK;"); return false; };
  Statement op(db_, "SELECT completed FROM phiArchiveRestore WHERE operation=?;");
  Statement entries(db_, "SELECT entryId,restored FROM phiArchiveRestoreEntry WHERE operation=?;");
  if (!op.ok() || !entries.ok()) return fail();
  op.Text(1, operation);
  if (op.Step() != SQLITE_ROW) return fail();
  const bool completed = op.ColumnInt(0) != 0;
  entries.Text(1, operation);
  std::set<std::string> all, recorded;
  int step = SQLITE_ROW;
  while ((step = entries.Step()) == SQLITE_ROW) {
    const auto id = entries.ColumnText(0);
    all.insert(id);
    if (entries.ColumnInt(1)) recorded.insert(id);
  }
  const std::set<std::string> wanted(succeeded.begin(), succeeded.end());
  if (step != SQLITE_DONE || all.empty() ||
      !std::includes(all.begin(), all.end(), wanted.begin(), wanted.end())) return fail();
  if (completed) {
    if (recorded != wanted) return fail();
    if (Exec("COMMIT;")) return true;
    return fail();
  }
  Statement remove(db_, "DELETE FROM tabArchive WHERE id=?;");
  Statement mark(db_, "UPDATE phiArchiveRestoreEntry SET restored=1 WHERE operation=? AND entryId=?;");
  Statement finish(db_, "UPDATE phiArchiveRestore SET completed=1 WHERE operation=? AND completed=0;");
  if (!remove.ok() || !mark.ok() || !finish.ok()) return fail();
  for (const auto& id : wanted) {
    remove.Text(1, id);
    if (remove.Step() != SQLITE_DONE || sqlite3_changes(db_) != 1) return fail();
    remove.Reset();
    mark.Text(1, operation); mark.Text(2, id);
    if (mark.Step() != SQLITE_DONE || sqlite3_changes(db_) != 1) return fail();
    mark.Reset();
  }
  finish.Text(1, operation);
  if (finish.Step() != SQLITE_DONE || sqlite3_changes(db_) != 1) return fail();
  if (Exec("COMMIT;")) return true;
  return fail();
}

std::optional<PhiTabArchiveRecord> PhiTabArchiveStore::Get(
    const std::string& id) const {
  Statement select(db_,
                   "SELECT payload, reason, isPending FROM tabArchive"
                   " WHERE id = ?;");
  if (!select.ok()) {
    return std::nullopt;
  }
  select.Text(1, id);
  if (select.Step() != SQLITE_ROW) {
    return std::nullopt;
  }
  PhiTabArchiveRecord record;
  if (!PhiTabArchiveRecord::FromPayload(select.ColumnText(0), &record)) {
    return std::nullopt;
  }
  record.reason = select.ColumnText(1);
  record.pending = select.ColumnInt(2) != 0;
  return record;
}

std::vector<PhiTabArchiveRecord> PhiTabArchiveStore::List(
    const std::string& profile_id,
    bool include_pending) const {
  std::vector<PhiTabArchiveRecord> out;
  Statement select(db_,
                   "SELECT payload, reason, isPending FROM tabArchive"
                   " WHERE (?1 = '' OR profileId = ?1)"
                   " ORDER BY archivedAt DESC, id DESC;");
  if (!select.ok()) {
    return out;
  }
  select.Text(1, profile_id);
  while (select.Step() == SQLITE_ROW) {
    PhiTabArchiveRecord record;
    if (!PhiTabArchiveRecord::FromPayload(select.ColumnText(0), &record)) {
      continue;
    }
    record.reason = select.ColumnText(1);
    record.pending = select.ColumnInt(2) != 0;
    if (record.pending && !include_pending) {
      continue;
    }
    out.push_back(std::move(record));
  }
  return out;
}

bool PhiTabArchiveStore::RemoveProfile(const std::string& profile_id) {
  if (!Exec("BEGIN IMMEDIATE;")) return false;
  Statement held(db_, "SELECT EXISTS(SELECT 1 FROM phiArchiveRestoreEntry e "
                      "JOIN phiArchiveRestore o ON o.operation=e.operation "
                      "JOIN tabArchive a ON a.id=e.entryId "
                      "WHERE o.completed=0 AND a.profileId=?);");
  if (!held.ok()) { Exec("ROLLBACK;"); return false; }
  held.Text(1, profile_id);
  if (held.Step() != SQLITE_ROW || held.ColumnInt(0)) {
    Exec("ROLLBACK;"); return false;
  }
  Statement archives(db_, "DELETE FROM tabArchive WHERE profileId = ?;");
  Statement prefs(db_,
                  "DELETE FROM tabArchivePreference WHERE profileId = ?;");
  Statement activity(db_,
                     "DELETE FROM tabArchiveActivity WHERE profileId = ?;");
  if (!archives.ok() || !prefs.ok() || !activity.ok()) {
    Exec("ROLLBACK;");
    return false;
  }
  archives.Text(1, profile_id);
  prefs.Text(1, profile_id);
  activity.Text(1, profile_id);
  if (archives.Step() == SQLITE_DONE && prefs.Step() == SQLITE_DONE &&
      activity.Step() == SQLITE_DONE && Exec("COMMIT;")) return true;
  Exec("ROLLBACK;");
  return false;
}

std::map<std::string, PhiTabArchivePreference>
PhiTabArchiveStore::Preferences() const {
  std::map<std::string, PhiTabArchivePreference> out;
  Statement select(db_,
                   "SELECT profileId, idleMinutes, enabledAt"
                   " FROM tabArchivePreference;");
  if (!select.ok()) {
    return out;
  }
  while (select.Step() == SQLITE_ROW) {
    PhiTabArchivePreference preference;
    preference.idle_minutes = static_cast<int>(select.ColumnInt(1));
    preference.enabled_at_ms = select.ColumnNull(2) ? 0 : select.ColumnInt(2);
    out[select.ColumnText(0)] = preference;
  }
  return out;
}

bool PhiTabArchiveStore::SetPreference(const std::string& profile_id,
                                       int idle_minutes,
                                       int64_t now_ms) {
  if (!db_ || profile_id.empty()) {
    return false;
  }
  const std::map<std::string, PhiTabArchivePreference> all = Preferences();
  const auto it = all.find(profile_id);
  const bool was_on = it != all.end() && it->second.idle_minutes != 0;
  int64_t enabled_at = it != all.end() ? it->second.enabled_at_ms : 0;
  if (idle_minutes == 0) {
    enabled_at = 0;
  } else if (!was_on || enabled_at == 0) {
    enabled_at = now_ms;
  }
  Statement upsert(db_,
                   "INSERT OR REPLACE INTO tabArchivePreference"
                   " (profileId, idleMinutes, enabledAt) VALUES (?, ?, ?);");
  if (!upsert.ok()) {
    return false;
  }
  upsert.Text(1, profile_id);
  upsert.Int(2, idle_minutes);
  if (enabled_at) {
    upsert.Int(3, enabled_at);
  } else {
    upsert.Null(3);
  }
  return upsert.Step() == SQLITE_DONE;
}

std::map<std::string, int64_t> PhiTabArchiveStore::Activity(
    const std::set<std::string>& keys) const {
  std::map<std::string, int64_t> out;
  Statement select(db_,
                   "SELECT lastUsedAt FROM tabArchiveActivity WHERE key = ?;");
  if (!select.ok()) {
    return out;
  }
  for (const std::string& key : keys) {
    select.Text(1, key);
    if (select.Step() == SQLITE_ROW) {
      out[key] = select.ColumnInt(0);
    }
    select.Reset();
  }
  return out;
}

bool PhiTabArchiveStore::SaveActivity(
    const std::map<std::string, std::pair<std::string, int64_t>>& updates) {
  Statement upsert(db_,
                   "INSERT OR REPLACE INTO tabArchiveActivity"
                   " (key, profileId, lastUsedAt) VALUES (?, ?, ?);");
  if (!upsert.ok() || !Exec("BEGIN;")) {
    return false;
  }
  for (const auto& [key, value] : updates) {
    upsert.Text(1, key);
    upsert.Text(2, value.first);
    upsert.Int(3, value.second);
    if (upsert.Step() != SQLITE_DONE) {
      Exec("ROLLBACK;");
      return false;
    }
    upsert.Reset();
  }
  return Exec("COMMIT;");
}

bool PhiTabArchiveStore::PruneActivity(int64_t before_ms) {
  Statement prune(db_, "DELETE FROM tabArchiveActivity WHERE lastUsedAt < ?;");
  if (!prune.ok()) {
    return false;
  }
  prune.Int(1, before_ms);
  return prune.Step() == SQLITE_DONE;
}

std::vector<std::string> PhiTabArchiveSaveClosed(
    PhiTabArchiveStore& store,
    std::vector<PhiTabArchiveRecord> drafts,
    int64_t now_ms,
    const std::function<std::string()>& new_id) {
  std::vector<std::string> saved;
  if (drafts.empty()) {
    return saved;
  }
  // A split with a pane that can't be archived (a New Tab page): each of its
  // other panes is archived as a page of its own, rather than none of them.
  std::vector<PhiTabArchiveRecord> units;
  for (PhiTabArchiveRecord& record : drafts) {
    if (record.members.size() < 2 ||
        std::all_of(record.members.begin(), record.members.end(),
                    [](const PhiTabArchiveRecord::Member& member) {
                      return PhiTabArchiveIsArchivableUrl(member.url);
                    })) {
      units.push_back(std::move(record));
      continue;
    }
    for (const PhiTabArchiveRecord::Member& member : record.members) {
      if (!PhiTabArchiveIsArchivableUrl(member.url)) {
        continue;
      }
      PhiTabArchiveRecord page;
      page.source_profile_id = record.source_profile_id;
      page.source_space_id = record.source_space_id;
      page.source_space_name = record.source_space_name;
      page.from_kiosk = record.from_kiosk;
      page.members.push_back(member);
      units.push_back(std::move(page));
    }
  }
  std::vector<PhiTabArchiveRecord> records;
  const std::map<std::string, PhiTabArchivePreference> preferences =
      store.Preferences();
  for (PhiTabArchiveRecord& record : units) {
    const auto pref = preferences.find(record.source_profile_id);
    if (pref == preferences.end() || pref->second.idle_minutes == 0 ||
        record.members.empty() ||
        !std::all_of(record.members.begin(), record.members.end(),
                     [](const PhiTabArchiveRecord::Member& member) {
                       return PhiTabArchiveIsArchivableUrl(member.url);
                     })) {
      continue;
    }
    record.id = new_id();
    record.archived_at_ms = now_ms;
    // Closed by hand: in use until that moment.
    record.last_active_at_ms = now_ms;
    record.reason = "manuallyArchived";
    record.pending = false;
    saved.push_back(record.id);
    records.push_back(std::move(record));
  }
  // One commit for the whole close (Clear All Tabs can close many).
  if (records.empty() || !store.Save(records)) {
    saved.clear();
  }
  return saved;
}

}  // namespace phi_client
