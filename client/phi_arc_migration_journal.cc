// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_arc_migration_journal.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <utility>

#include "base/json/json_reader.h"
#include "base/logging.h"
#include "client/phi_file_io.h"

namespace phi_client {
namespace {

constexpr int kSchema = 1;

base::ListValue IdList(const std::set<std::string>& ids) {
  base::ListValue list;
  for (const std::string& id : ids) {
    list.Append(id);
  }
  return list;
}

// A list of strings.
bool ReadIdList(const base::Value& v, std::set<std::string>* out) {
  const base::ListValue* list = v.GetIfList();
  if (!list) {
    return false;
  }
  for (const base::Value& id : *list) {
    if (!id.is_string()) {
      return false;
    }
    out->insert(id.GetString());
  }
  return true;
}

// Every key PhiArcJournalToDict writes is required: a record missing one is
// not this format, and reading it as empty would undo the dedup.
bool ReadIds(const base::DictValue& d, std::string_view key,
             std::set<std::string>* out) {
  const base::Value* v = d.Find(key);
  return v && ReadIdList(*v, out);
}

bool ReadString(const base::DictValue& d, std::string_view key,
                std::string* out) {
  const base::Value* v = d.Find(key);
  if (!v || !v->is_string()) {
    return false;
  }
  *out = v->GetString();
  return true;
}

const char* DataName(PhiArcJournalProfile::Data data) {
  switch (data) {
    case PhiArcJournalProfile::Data::kRequested:
      return "requested";
    case PhiArcJournalProfile::Data::kDone:
      return "done";
    default:
      return "none";
  }
}

bool DataFromName(const std::string& name, PhiArcJournalProfile::Data* out) {
  if (name.empty() || name == "none") {
    *out = PhiArcJournalProfile::Data::kNone;
  } else if (name == "requested") {
    *out = PhiArcJournalProfile::Data::kRequested;
  } else if (name == "done") {
    *out = PhiArcJournalProfile::Data::kDone;
  } else {
    return false;
  }
  return true;
}

bool ReadProfile(const base::DictValue& d, PhiArcJournalProfile* p) {
  std::string data;
  if (!ReadString(d, "target", &p->target) ||
      !ReadString(d, "requestedName", &p->requested_name) ||
      !ReadIds(d, "profilesBefore", &p->profiles_before) ||
      !ReadString(d, "data", &data) || !DataFromName(data, &p->data) ||
      !ReadString(d, "pinScope", &p->pin_scope)) {
    return false;
  }
  if (const base::Value* at = d.Find("historyAt")) {
    if (!at->is_int() && !at->is_double()) {
      return false;
    }
    p->history_at = at->GetDouble();
  }
  {
    const base::Value* v = d.Find("spaces");
    const base::DictValue* spaces = v ? v->GetIfDict() : nullptr;
    if (!spaces) {
      return false;
    }
    for (const auto& [id, value] : *spaces) {
      const base::DictValue* s = value.GetIfDict();
      PhiArcJournalSpace space;
      if (!s || !ReadString(*s, "target", &space.target) ||
          !ReadIds(*s, "landed", &space.landed)) {
        return false;
      }
      p->spaces.emplace(id, std::move(space));
    }
  }
  {
    const base::Value* v = d.Find("pins");
    const base::DictValue* pins = v ? v->GetIfDict() : nullptr;
    if (!pins) {
      return false;
    }
    for (const auto& [key, value] : *pins) {
      std::set<std::string> ids;
      if (!ReadIdList(value, &ids)) {
        return false;
      }
      p->pins.emplace(key, std::move(ids));
    }
  }
  return true;
}

}  // namespace

base::DictValue PhiArcJournalToDict(const PhiArcJournal& journal) {
  base::DictValue profiles;
  for (const auto& [dir, p] : journal.profiles) {
    base::DictValue d;
    d.Set("target", p.target);
    d.Set("requestedName", p.requested_name);
    d.Set("profilesBefore", IdList(p.profiles_before));
    d.Set("data", DataName(p.data));
    d.Set("pinScope", p.pin_scope);
    if (p.history_at > 0) {
      d.Set("historyAt", p.history_at);
    }
    base::DictValue spaces;
    for (const auto& [id, s] : p.spaces) {
      base::DictValue sd;
      sd.Set("target", s.target);
      sd.Set("landed", IdList(s.landed));
      spaces.Set(id, std::move(sd));
    }
    d.Set("spaces", std::move(spaces));
    base::DictValue pins;
    for (const auto& [key, ids] : p.pins) {
      pins.Set(key, IdList(ids));
    }
    d.Set("pins", std::move(pins));
    profiles.Set(dir, std::move(d));
  }
  base::DictValue root;
  root.Set("profiles", std::move(profiles));
  return root;
}

bool PhiArcJournalFromDict(const base::DictValue& dict, int schema,
                           PhiArcJournal* out) {
  if (schema != kSchema) {
    return false;
  }
  PhiArcJournal journal;
  {
    const base::Value* v = dict.Find("profiles");
    const base::DictValue* profiles = v ? v->GetIfDict() : nullptr;
    if (!profiles) {
      return false;
    }
    for (const auto& [dir, value] : *profiles) {
      const base::DictValue* d = value.GetIfDict();
      PhiArcJournalProfile p;
      if (!d || !ReadProfile(*d, &p)) {
        return false;
      }
      journal.profiles.emplace(dir, std::move(p));
    }
  }
  *out = std::move(journal);
  return true;
}

std::wstring PhiArcJournalPath(const std::wstring& account_dir) {
  return account_dir + L"\\phi_arc_migration_journal.json";
}

PhiArcJournalLoad PhiLoadArcJournal(const std::wstring& path,
                                    PhiArcJournal* out) {
  // Read by hand rather than PhiReadJsonFile, which moves a bad file aside:
  // gone, it would read as "no migration yet" without the user knowing.
  // Nothing is written either: the next read decides again, so an update
  // (kNewer) or the user's choice (kUnreadable) is the way past it.
  std::string bytes;
  switch (PhiReadFile(path, &bytes)) {
    case PhiReadStatus::kNotFound:
      return PhiArcJournalLoad::kAbsent;
    case PhiReadStatus::kError:
      return PhiArcJournalLoad::kBusy;
    case PhiReadStatus::kOk:
      break;
  }
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
  const int schema = dict ? dict->FindInt("schema").value_or(0) : 0;
  if (schema > kSchema) {
    LOG(WARNING) << "[ArcMigration] the migration journal is schema "
                 << schema << ", newer than this build's " << kSchema;
    return PhiArcJournalLoad::kNewer;
  }
  if (dict && PhiArcJournalFromDict(*dict, schema, out)) {
    return PhiArcJournalLoad::kOk;
  }
  LOG(ERROR) << "[ArcMigration] the migration journal is not readable";
  return PhiArcJournalLoad::kUnreadable;
}

bool PhiSetArcJournalAside(const std::wstring& path) {
  PhiQuarantineFile(path, "unreadable Arc migration journal");
  return ::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
}

bool PhiSaveArcJournal(const std::wstring& path,
                       const PhiArcJournal& journal) {
  return PhiWriteJsonFile(path, PhiArcJournalToDict(journal), kSchema);
}

PhiArcJournalWriter::PhiArcJournalWriter(
    std::function<void()> notify,
    std::function<bool(const std::wstring&, const PhiArcJournal&)> write)
    : state_(std::make_shared<State>()) {
  state_->notify = std::move(notify);
  state_->write = std::move(write);
  thread_ = std::thread(&PhiArcJournalWriter::Run, state_);
}

PhiArcJournalWriter::~PhiArcJournalWriter() {
  bool finished;
  {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->stopping = true;
    state_->wake.notify_all();
    // Bounded (PHI-2465): a write stuck on the disk must not hold up exit.
    finished = state_->idle.wait_for(
        lock, std::chrono::milliseconds(kStopTimeoutMs),
        [this] { return state_->finished; });
    if (!finished) {
      state_->jobs.clear();  // Nothing more after the stuck one.
    }
  }
  if (finished) {
    thread_.join();
  } else {
    LOG(WARNING) << "[ArcMigration] journal writer still busy at exit";
    thread_.detach();  // It holds its own reference to the state.
  }
}

void PhiArcJournalWriter::Post(std::wstring path,
                               PhiArcJournal journal,
                               uint64_t seq) {
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->stopping) {
      return;
    }
    std::deque<Job>& jobs = state_->jobs;
    if (!jobs.empty() && jobs.back().path == path) {
      jobs.back().journal = std::move(journal);
      jobs.back().seq = std::max(jobs.back().seq, seq);
    } else {
      jobs.push_back(Job{std::move(path), std::move(journal), seq});
    }
  }
  state_->wake.notify_one();
}

bool PhiArcJournalWriter::Flush(unsigned timeout_ms) {
  std::unique_lock<std::mutex> lock(state_->mutex);
  return state_->idle.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                               [this] {
                                 return state_->jobs.empty() && !state_->busy;
                               });
}

std::vector<PhiArcJournalWriter::Result> PhiArcJournalWriter::TakeResults() {
  std::lock_guard<std::mutex> lock(state_->mutex);
  std::vector<Result> results;
  results.swap(state_->results);
  return results;
}

// static
void PhiArcJournalWriter::Run(std::shared_ptr<State> state) {
  std::unique_lock<std::mutex> lock(state->mutex);
  while (true) {
    state->wake.wait(lock,
                     [&state] { return state->stopping || !state->jobs.empty(); });
    if (state->jobs.empty()) {
      break;  // Stopping, with everything written.
    }
    Job job = std::move(state->jobs.front());
    state->jobs.pop_front();
    state->busy = true;
    lock.unlock();
    const bool ok = state->write(job.path, job.journal);
    if (!ok) {
      LOG(ERROR) << "[ArcMigration] journal write failed";
    }
    lock.lock();
    state->busy = false;
    state->results.push_back(Result{job.seq, ok});
    state->idle.notify_all();
    // Once stopping, nobody reads the notice: posting it to a message
    // window that may be gone cost up to a second per write (PHI-2465).
    if (state->notify && !state->stopping) {
      lock.unlock();
      state->notify();
      lock.lock();
    }
  }
  state->finished = true;
  state->idle.notify_all();
}

}  // namespace phi_client
