// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_arc_migration_journal.h"

#include <windows.h>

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

PhiArcJournalWriter::PhiArcJournalWriter(std::function<void()> notify)
    : notify_(std::move(notify)), thread_([this] { Run(); }) {}

PhiArcJournalWriter::~PhiArcJournalWriter() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  wake_.notify_all();
  thread_.join();
}

void PhiArcJournalWriter::Post(std::wstring path,
                               PhiArcJournal journal,
                               uint64_t seq) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!jobs_.empty() && jobs_.back().path == path) {
      jobs_.back().journal = std::move(journal);
      jobs_.back().seq = seq;
    } else {
      jobs_.push_back(Job{std::move(path), std::move(journal), seq});
    }
  }
  wake_.notify_one();
}

bool PhiArcJournalWriter::Flush(unsigned timeout_ms) {
  std::unique_lock<std::mutex> lock(mutex_);
  return idle_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                        [this] { return jobs_.empty() && !busy_; });
}

std::vector<PhiArcJournalWriter::Result> PhiArcJournalWriter::TakeResults() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<Result> results;
  results.swap(results_);
  return results;
}

void PhiArcJournalWriter::Run() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (true) {
    wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
    if (jobs_.empty()) {
      return;  // Stopping, with everything written.
    }
    Job job = std::move(jobs_.front());
    jobs_.pop_front();
    busy_ = true;
    lock.unlock();
    const bool ok = PhiSaveArcJournal(job.path, job.journal);
    if (!ok) {
      LOG(ERROR) << "[ArcMigration] journal write failed";
    }
    lock.lock();
    busy_ = false;
    results_.push_back(Result{job.seq, ok});
    idle_.notify_all();
    if (notify_) {
      lock.unlock();
      notify_();
      lock.lock();
    }
  }
}

}  // namespace phi_client
