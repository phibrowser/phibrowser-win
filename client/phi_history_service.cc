// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_history_service.h"

#include <optional>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"

namespace phi_client {

namespace {

std::string Text(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

PhiHistoryVisit VisitOf(const base::DictValue& dict) {
  PhiHistoryVisit visit;
  visit.id = Text(dict, "id");
  visit.url = Text(dict, "url");
  visit.title = Text(dict, "title");
  visit.time = dict.FindDouble("time").value_or(0);
  return visit;
}

std::vector<std::string> Strings(const base::DictValue& dict,
                                 const char* key) {
  std::vector<std::string> out;
  if (const base::ListValue* list = dict.FindList(key)) {
    for (const base::Value& value : *list) {
      if (value.is_string()) {
        out.push_back(value.GetString());
      }
    }
  }
  return out;
}

std::string IdsJson(const std::vector<std::string>& ids) {
  base::ListValue list;
  for (const std::string& id : ids) {
    list.Append(id);
  }
  std::string json;
  base::JSONWriter::Write(list, &json);
  return json;
}

}  // namespace

// static
PhiHistoryService& PhiHistoryService::Get() {
  // Process-wide, never destroyed (the framework outlives every page).
  static PhiHistoryService* const service = new PhiHistoryService();
  return *service;
}

PhiHistoryService::PhiHistoryService() = default;
PhiHistoryService::~PhiHistoryService() = default;

void PhiHistoryService::Init(phi_framework::PhiFramework* framework) {
  framework_ = framework;
}

int64_t PhiHistoryService::Query(const std::string& profile_id,
                                  const PhiHistoryQuery& query,
                                  PageDone done) {
  if (!framework_) {
    done(PhiHistoryResults());
    return 0;
  }
  base::DictValue json;
  json.Set("kind", query.kind);
  json.Set("keyword", query.keyword);
  json.Set("host", query.host);
  json.Set("begin", query.begin);
  json.Set("end", query.end);
  base::ListValue days;
  for (double day : query.day_starts) {
    days.Append(day);
  }
  json.Set("dayStarts", std::move(days));
  json.Set("groupId", query.group_id);
  json.Set("anchorVisitId", query.anchor_visit_id);
  json.Set("older", query.older);
  json.Set("cursor", query.cursor);
  json.Set("limit", query.limit);
  std::string text;
  base::JSONWriter::Write(json, &text);
  const int64_t id = framework_->QueryHistory(profile_id.c_str(), text.c_str());
  pending_[id] = [done = std::move(done)](int status,
                                          const std::string& payload) {
    PhiHistoryResults page;
    page.status = static_cast<PhiHistoryStatus>(status);
    if (std::optional<base::DictValue> dict =
            base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC)) {
      page.next_cursor = Text(*dict, "nextCursor");
      if (const base::ListValue* visits = dict->FindList("visits")) {
        for (const base::Value& value : *visits) {
          if (value.is_dict()) {
            page.visits.push_back(VisitOf(value.GetDict()));
          }
        }
      }
      if (const base::ListValue* groups = dict->FindList("groups")) {
        for (const base::Value& value : *groups) {
          if (!value.is_dict()) {
            continue;
          }
          const base::DictValue& entry = value.GetDict();
          PhiHistoryGroup group;
          group.id = Text(entry, "id");
          group.day_start = entry.FindDouble("dayStart").value_or(0);
          group.count =
              static_cast<int>(entry.FindDouble("count").value_or(0));
          if (const base::DictValue* latest = entry.FindDict("latest")) {
            group.latest = VisitOf(*latest);
          }
          page.groups.push_back(std::move(group));
        }
      }
    }
    done(page);
  };
  return id;
}

void PhiHistoryService::Cancel(const std::string& profile_id,
                               int64_t request_id) {
  if (framework_ && request_id > 0 && pending_.count(request_id)) {
    framework_->CancelHistoryRequest(profile_id.c_str(), request_id);
  }
}

int64_t PhiHistoryService::Delete(const std::string& profile_id,
                                  const std::vector<std::string>& visit_ids,
                                  DeletionDone done) {
  if (!framework_) {
    done(PhiHistoryDeletion());
    return 0;
  }
  const int64_t id = framework_->DeleteHistoryVisits(
      profile_id.c_str(), IdsJson(visit_ids).c_str());
  pending_[id] = [done = std::move(done)](int status,
                                          const std::string& payload) {
    PhiHistoryDeletion result;
    result.status = static_cast<PhiHistoryStatus>(status);
    if (std::optional<base::DictValue> dict =
            base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC)) {
      result.deleted = Strings(*dict, "deleted");
      result.already_gone = Strings(*dict, "alreadyGone");
      result.failed = Strings(*dict, "failed");
    }
    done(result);
  };
  return id;
}

int64_t PhiHistoryService::Existing(const std::string& profile_id,
                                    const std::vector<std::string>& visit_ids,
                                    ExistingDone done) {
  if (!framework_) {
    done(PhiHistoryStatus::kUnavailable, {});
    return 0;
  }
  const int64_t id = framework_->ExistingHistoryVisits(
      profile_id.c_str(), IdsJson(visit_ids).c_str());
  pending_[id] = [done = std::move(done)](int status,
                                          const std::string& payload) {
    std::set<std::string> existing;
    if (std::optional<base::DictValue> dict =
            base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC)) {
      for (std::string& visit_id : Strings(*dict, "existing")) {
        existing.insert(std::move(visit_id));
      }
    }
    done(static_cast<PhiHistoryStatus>(status), existing);
  };
  return id;
}

int64_t PhiHistoryService::Clear(const std::string& profile_id,
                                 int period,
                                 bool include_site_data_and_cache,
                                 StatusDone done) {
  if (!framework_) {
    done(PhiHistoryStatus::kUnavailable);
    return 0;
  }
  const int64_t id = framework_->ClearHistoryData(
      profile_id.c_str(), period, include_site_data_and_cache);
  pending_[id] = [done = std::move(done)](int status, const std::string&) {
    done(static_cast<PhiHistoryStatus>(status));
  };
  return id;
}

std::string PhiHistoryService::NormalizeHost(const std::string& input) {
  if (!framework_) {
    return std::string();
  }
  const char* host = framework_->NormalizeHistoryHost(input.c_str());
  return host ? std::string(host) : std::string();
}

int PhiHistoryService::AddObserver(ChangeObserver observer) {
  const int token = next_observer_++;
  observers_[token] = std::move(observer);
  return token;
}

void PhiHistoryService::RemoveObserver(int token) {
  observers_.erase(token);
}

void PhiHistoryService::OnReply(int64_t request_id,
                                int status,
                                const char* payload) {
  auto it = pending_.find(request_id);
  if (it == pending_.end()) {
    return;
  }
  auto done = std::move(it->second);
  pending_.erase(it);
  done(status, payload ? std::string(payload) : std::string());
}

void PhiHistoryService::OnChanged(const char* profile_id, int change) {
  const std::string id = profile_id ? profile_id : "";
  // A copy: an observer may remove itself (its page closing).
  const std::map<int, ChangeObserver> observers = observers_;
  for (const auto& [token, observer] : observers) {
    if (observers_.count(token)) {
      observer(id, change);
    }
  }
}

}  // namespace phi_client
