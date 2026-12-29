// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_profile_service.h"

#include <optional>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/rand_util.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "base/strings/utf_string_conversions.h"
#include "client/phi_client_analytics.h"
#include "client/phi_preferences.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {
constexpr char kCreateFailedReply[] =
    "{\"ok\":false,\"error\":\"create_failed\"}";
std::string OperationId() {
  std::string id(16, '\0'); base::RandBytes(id.data(), id.size()); return id;
}

// Two display names are one name in any case (the Mac's
// caseInsensitiveCompare in displayNameExists).
bool SameName(const std::string& a, const std::string& b) {
  return ::CompareStringOrdinal(base::UTF8ToWide(a).c_str(), -1,
                                base::UTF8ToWide(b).c_str(), -1,
                                TRUE) == CSTR_EQUAL;
}
bool CoreOwns(const PhiProfileService::Host& host) {
  const auto* store = host.CoreProfileStore();
  return store && store->route() != data_core::BrowserStore::Route::kLegacy;
}
std::shared_ptr<const data_core::model::ProfilesView> CoreView(const PhiProfileService::Host& host, bool fresh = false) {
  const auto* store = host.CoreProfileStore();
  if (!store || store->route() != data_core::BrowserStore::Route::kCore) return {};
  const auto view = fresh ? store->snapshot() : store->display_snapshot();
  if (!view || view->stale.Has(data_core::host::Family::kProfiles)) return {};
  return view->profiles;
}
std::vector<PhiProfileSummary> CoreList(const PhiProfileService::Host& host, std::optional<bool> device_only) {
  std::vector<PhiProfileSummary> out;
  if (auto view = CoreView(host)) for (const auto& profile : view->profiles) {
    if (profile.available && (!device_only || profile.device_only == *device_only))
      out.push_back({profile.id, profile.display_name.value_or(profile.id)});
  }
  return out;
}
}  // namespace

PhiProfileService::PhiProfileService(phi_framework::PhiFramework& framework,
                                     Host& host)
    : framework_(framework), host_(host) {}

PhiProfileService::~PhiProfileService() { alive_.reset(); }

void PhiProfileService::FailCreation(const PendingProfile& pending) {
  if (pending.then == PendingProfile::Then::kSyncPairing)
    host_.SyncPairingProfileCreated(pending.display_name, {});
  if (pending.then == PendingProfile::Then::kArcMigration)
    host_.ArcMigrationProfileCreated(pending.display_name, {});
  if (pending.pending_reply_id)
    host_.CompleteProfileReply(pending.pending_reply_id, kCreateFailedReply);
}

void PhiProfileService::RequestProfile(PendingProfile pending) {
  if (pending.display_name.empty()) { FailCreation(pending); return; }
  if (CoreOwns(host_)) {
    auto* work=host_.CoreProfileWork();
    // Composite legacy Space/import/agent workflows are still held until
    // their own stores use core commands. Never create a partial composite.
    if (!work || pending.agent_only || pending.agent_profile ||
        (pending.then!=PendingProfile::Then::kReplyOnly &&
         pending.then!=PendingProfile::Then::kFillForm) ||
        NameTaken(pending.display_name, {}, false)) { FailCreation(pending); return; }
    const std::weak_ptr<int> alive=alive_;
    if (!work->Add(OperationId(),pending.display_name,[this,alive,pending](data_core::ProfileWork::Result result) {
      if (alive.expired()) return;
      if (result.status!=data_core::ProfileWork::Status::kApplied) { FailCreation(pending); return; }
      host_.NoteProfilesChanged();
      if (alive.expired()) return;
      CompleteCreation(pending,result.profile);
    })) FailCreation(pending);
    return;
  }
  pending.deadline_tick = ::GetTickCount64() + kCreateTimeoutMs;
  const std::string name = pending.display_name;
  pending_.push_back(std::move(pending));
  host_.UpdateSweepTimer();
  framework_.CreateProfile(name.c_str());
}

void PhiProfileService::OnProfileCreated(const char* profile_id) {
  if (CoreOwns(host_)) return;
  const std::string id = profile_id ? profile_id : "";
  LOG(INFO) << "[PhiClient] OnProfileCreated "
            << (id.empty() ? "(failed)" : id);
  // The Mac's profile_created: a USER profile landed (an agent's profile is
  // not a user action). The count only, of the user's profiles.
  const auto capture_created = [this, &id] {
    if (!id.empty() && !host_.IsAgentProfile(id, ProfileDisplayName(id))) {
      host_.CaptureAnalytics(
          kAnalyticsModuleProfiles, kEventProfileCreated,
          PhiProfileCountProperties(static_cast<int>(Profiles().size())));
    }
  };
  if (pending_.empty()) {
    capture_created();
    return;  // Settings' "New Profile" (CreateProfileNamed) asks for nothing.
  }
  // The request this profile answers: by the display name it was asked
  // under, and ONLY by that. A creation nobody here asked for (Settings'
  // "New Profile", a second window's) answers none, and a FAILED creation
  // carries no name to match — the framework reports the name only once
  // the attributes entry exists — so it consumes nothing either: taking
  // the oldest request instead handed another request's waiter the wrong
  // profile (or a failure). An unanswered request ends at its deadline
  // (ExpirePending), with the timeout reply.
  if (id.empty()) {
    LOG(ERROR) << "[PhiClient] a profile creation failed; its request (if "
                  "any) ends at its deadline";
    return;
  }
  const std::string name = ProfileDisplayName(id);
  auto pending = pending_.end();
  if (!name.empty()) {
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
      if (it->display_name == name) {
        pending = it;
        break;
      }
    }
  }
  if (pending == pending_.end()) {
    capture_created();
    return;  // Not one of ours.
  }
  PendingProfile request = std::move(*pending);
  pending_.erase(pending);
  // The agent-only mark goes on before anything else can see the profile —
  // the count, a list read, the reply — so nothing ever sees an agent's
  // profile as a user one.
  if (request.agent_only) {
    host_.MarkAgentOnlyProfile(id, request.agent_profile);
  }
  capture_created();
  host_.UpdateSweepTimer();
  CompleteCreation(std::move(request), id);
}

void PhiProfileService::CompleteCreation(PendingProfile request, const std::string& id) {
  switch (request.then) {
    case PendingProfile::Then::kReplyOnly: {
      base::DictValue out;
      out.Set("ok", true);
      out.Set("profileId", id);
      // Echoed so a driver can tell a build that predates agent-only
      // profiles (and made a USER profile) from one that honoured the flag.
      out.Set("agentOnly", request.agent_only);
      std::string json;
      base::JSONWriter::Write(out, &json);
      if (request.pending_reply_id)
        host_.CompleteProfileReply(request.pending_reply_id, std::move(json));
      return;
    }
    case PendingProfile::Then::kFillForm:
      // The create-Space form asked for it: the form's picker selects it,
      // and the Space follows when the form is submitted.
      host_.FillSpaceFormProfile(request.slot, id);
      return;
    case PendingProfile::Then::kOpenSpace:
      // "+ Space & profile": the Space binds the new profile — bindings are
      // immutable, which is why the Space waited for the basename — and the
      // slot enters it (a RequestBrowser, since the profile has no window).
      host_.OpenSpaceOnNewProfile(request.slot, id);
      return;
    case PendingProfile::Then::kSyncPairing:
      host_.SyncPairingProfileCreated(request.display_name, id);
      return;
    case PendingProfile::Then::kAgentWindow:
      host_.OpenAgentWindowOnProfile(std::move(request), id);
      return;
    case PendingProfile::Then::kArcMigration:
      host_.ArcMigrationProfileCreated(request.display_name, id);
      return;
  }
}

void PhiProfileService::ExpirePending(uint64_t now_ms,
                                      const char* timeout_reply) {
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (it->deadline_tick && it->deadline_tick <= now_ms) {
      LOG(ERROR) << "[PhiClient] profile creation timed out: '"
                 << it->display_name << "'";
      if (it->pending_reply_id) {
        host_.CompleteProfileReply(it->pending_reply_id, timeout_reply);
      }
      if (it->then == PendingProfile::Then::kSyncPairing) {
        host_.SyncPairingProfileCreated(it->display_name, std::string());
      }
      // Erased first: the migration may file its next request from inside
      // the callback.
      const PendingProfile expired = std::move(*it);
      it = pending_.erase(it);
      if (expired.then == PendingProfile::Then::kArcMigration) {
        host_.ArcMigrationProfileCreated(expired.display_name, std::string());
        it = pending_.begin();  // The callback may have appended.
      }
    } else {
      ++it;
    }
  }
}

std::vector<PhiProfileSummary> PhiProfileService::Profiles() const {
  if (CoreOwns(host_)) return CoreList(host_, false);
  std::vector<PhiProfileSummary> out = AllProfiles();
  std::erase_if(out, [this](const PhiProfileSummary& profile) {
    return host_.IsAgentProfile(profile.id, profile.name);
  });
  return out;
}

std::vector<PhiProfileSummary> PhiProfileService::AgentProfiles() const {
  if (CoreOwns(host_)) return CoreList(host_, true);
  std::vector<PhiProfileSummary> out = AllProfiles();
  std::erase_if(out, [this](const PhiProfileSummary& profile) {
    return !host_.IsAgentProfile(profile.id, profile.name);
  });
  return out;
}

bool PhiProfileService::NameTaken(const std::string& name,
                                  const std::string& excluding,
                                  bool for_agent) const {
  if (CoreOwns(host_) && !CoreView(host_, true)) return true;
  if (name.empty()) {
    return false;
  }
  // A user profile must not take the dedicated agent profile's reserved
  // name: it would be hidden as that profile. An agent may (that is how the
  // dedicated profile is made).
  if (!for_agent && SameName(name, PhiPreferences::kAgentProfileName)) {
    return true;
  }
  for (const PhiProfileSummary& profile :
       for_agent ? AllProfiles() : Profiles()) {
    if (profile.id != excluding && SameName(profile.name, name)) {
      return true;
    }
  }
  return false;
}

std::vector<PhiProfileSummary> PhiProfileService::AllProfiles() const {
  if (CoreOwns(host_)) return CoreList(host_, {});
  std::vector<PhiProfileSummary> out;
  std::optional<base::Value> parsed = base::JSONReader::Read(
      framework_.ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_list()) {
    return out;
  }
  for (const base::Value& value : parsed->GetList()) {
    if (!value.is_dict()) {
      continue;
    }
    const std::string* id = value.GetDict().FindString("id");
    const std::string* name = value.GetDict().FindString("name");
    if (id) {
      // A nameless profile shows as its id, as it always has.
      out.push_back({*id, name ? *name : *id});
    }
  }
  return out;
}

std::vector<std::string> PhiProfileService::ProfileSummaries() const {
  std::vector<std::string> out;
  for (const PhiProfileSummary& profile : Profiles()) {
    out.push_back(profile.id + "\t" + profile.name);
  }
  return out;
}

std::string PhiProfileService::ProfileDisplayName(
    const std::string& profile_id) const {
  if (CoreOwns(host_)) {
    for (const auto& profile : CoreList(host_, {})) if (profile.id == profile_id) return profile.name;
    return {};
  }
  if (profile_id.empty()) {
    return std::string();
  }
  std::optional<base::Value> profiles = base::JSONReader::Read(
      framework_.ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!profiles || !profiles->is_list()) {
    return std::string();
  }
  for (const base::Value& v : profiles->GetList()) {
    const base::DictValue* d = v.GetIfDict();
    const std::string* id = d ? d->FindString("id") : nullptr;
    const std::string* name = d ? d->FindString("name") : nullptr;
    if (id && *id == profile_id) {
      return name ? *name : std::string();
    }
  }
  return std::string();
}

bool PhiProfileService::KnowsProfile(const std::string& profile_id) const {
  if (CoreOwns(host_)) {
    for (const auto& profile : CoreList(host_, {})) if (profile.id == profile_id) return true;
    return false;
  }
  std::optional<base::Value> profiles = base::JSONReader::Read(
      framework_.ListProfilesJson(), base::JSON_PARSE_RFC);
  if (!profiles || !profiles->is_list()) {
    return false;
  }
  for (const base::Value& v : profiles->GetList()) {
    const base::DictValue* d = v.GetIfDict();
    const std::string* id = d ? d->FindString("id") : nullptr;
    if (id && *id == profile_id) {
      return true;
    }
  }
  return false;
}

void PhiProfileService::CreateProfileNamed(const std::string& name) {
  if (CoreOwns(host_)) {
    PendingProfile request; request.display_name=name;
    RequestProfile(std::move(request)); return;
  }
  // The user's own "New Profile": never under the agent profile's name
  // (it would be hidden as that profile).
  if (!name.empty() && !SameName(name, PhiPreferences::kAgentProfileName)) {
    framework_.CreateProfile(name.c_str());
  }
}

bool PhiProfileService::RenameProfileById(const std::string& profile_id,
                                          const std::string& name) {
  if (profile_id.empty() || name.empty()) {
    return false;
  }
  // Refuse an id the framework does not know — the rename callback is
  // fire-and-forget, so the check has to happen here.
  if (!KnowsProfile(profile_id)) {
    return false;
  }
  // A user profile never takes the agent profile's reserved name: it would
  // vanish from the user's lists as that profile.
  if (SameName(name, PhiPreferences::kAgentProfileName) &&
      !host_.IsAgentProfile(profile_id, ProfileDisplayName(profile_id))) {
    return false;
  }
  if (CoreOwns(host_)) {
    auto* work=host_.CoreProfileWork();
    const std::weak_ptr<int> alive=alive_;
    return work && work->Rename(OperationId(),profile_id,name,[this,alive](data_core::ProfileWork::Result result) {
      if (!alive.expired() && result.status==data_core::ProfileWork::Status::kApplied)
        host_.NoteProfilesChanged();
    });
  }
  framework_.RenameProfile(profile_id.c_str(), name.c_str());
  host_.NoteProfilesChanged();
  return true;
}

void PhiProfileService::RenameProfileWithReply(const std::string& profile_id,
    const std::string& name, int reply_id) {
  if (!CoreOwns(host_)) {
    host_.CompleteProfileReply(reply_id,RenameProfileById(profile_id,name)?"{\"ok\":true}":"{\"ok\":false}"); return;
  }
  auto* work=host_.CoreProfileWork();
  const std::weak_ptr<int> alive=alive_;
  if (!work || name.empty() || SameName(name,PhiPreferences::kAgentProfileName) ||
      !work->Rename(OperationId(),profile_id,name,[this,alive,reply_id](data_core::ProfileWork::Result result) {
        if (alive.expired()) return;
        const bool applied=result.status==data_core::ProfileWork::Status::kApplied;
        if (applied) host_.NoteProfilesChanged();
        if (alive.expired()) return;
        host_.CompleteProfileReply(reply_id,applied?"{\"ok\":true}":"{\"ok\":false,\"error\":\"rename_unconfirmed\"}");
      })) host_.CompleteProfileReply(reply_id,"{\"ok\":false,\"error\":\"rename_unavailable\"}");
}

bool PhiProfileService::DeleteProfileById(const std::string& profile_id) {
  if (CoreOwns(host_)) return false;
  // Default is permanent, and a profile still bound to a Space stays — the
  // Spaces must be re-profiled or deleted first.
  if (profile_id.empty() || profile_id == "Default") {
    return false;
  }
  if (host_.AnySpaceUsesProfile(profile_id)) {
    return false;
  }
  framework_.DeleteProfile(profile_id.c_str());
  host_.NoteProfilesChanged();
  return true;
}

PhiProfileService::SyncStatusRows PhiProfileService::SyncStatus(
    std::optional<sync::ContextStatus> native) const {
  SyncStatusRows out;
  const std::vector<PhiProfileSummary> profiles = Profiles();
  if (!profiles.empty()) {
    out.required.insert("phi");
    out.rows.push_back("phi");
  }
  if (native) {
    out.contexts.push_back(*native);
  }
  for (const PhiProfileSummary& profile : profiles) {
    if (std::optional<sync::ContextStatus> status =
            ProfileSyncStatus(profile.id)) {
      out.required.insert(profile.id);
      out.rows.push_back(profile.id);
      out.contexts.push_back(*status);
    }
  }
  return out;
}

std::optional<sync::ContextStatus> PhiProfileService::ProfileSyncStatus(
    const std::string& profile_id,
    std::vector<std::string>* categories) const {
  const char* json = framework_.ProfileSyncStatusJson(profile_id.c_str());
  if (!json) {
    return std::nullopt;
  }
  sync::ContextStatus unknown;
  unknown.id = profile_id;
  std::optional<base::Value> parsed =
      base::JSONReader::Read(json, base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_dict()) {
    return unknown;
  }
  const base::DictValue& dict = parsed->GetDict();
  const std::string* phase = dict.FindString("phase");
  const base::ListValue* enabled = dict.FindList("enabled_categories");
  if (!phase || !enabled) {
    return unknown;
  }
  if (categories) {
    for (const base::Value& category : *enabled) {
      if (category.is_string()) {
        categories->push_back(category.GetString());
      }
    }
  }
  return sync::DecodeProfileStatus(profile_id,
                                   dict.FindInt("version").value_or(0), *phase,
                                   dict.FindDouble("last_success_ms"),
                                   PhiNowUnixMs());
}

std::vector<PhiSearchEngineRow> PhiProfileService::SearchEngines(
    const std::string& profile_id) const {
  std::vector<PhiSearchEngineRow> out;
  std::optional<base::Value> parsed = base::JSONReader::Read(
      framework_.ListSearchEnginesJson(profile_id.c_str()),
      base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_list()) {
    return out;
  }
  for (const base::Value& value : parsed->GetList()) {
    if (!value.is_dict()) {
      continue;
    }
    const std::string* keyword = value.GetDict().FindString("keyword");
    const std::string* name = value.GetDict().FindString("name");
    if (!keyword) {
      continue;
    }
    // A nameless engine shows as its keyword, as it always has.
    out.push_back({*keyword, name && !name->empty() ? *name : *keyword,
                   value.GetDict().FindBool("default").value_or(false)});
  }
  return out;
}

bool PhiProfileService::SetSearchEngine(const std::string& profile_id,
                                        const std::string& keyword) {
  return framework_.SetDefaultSearchEngine(profile_id.c_str(), keyword.c_str());
}

std::string PhiProfileService::DownloadDirectory(
    const std::string& profile_id) const {
  return framework_.DownloadDirectoryUtf8(profile_id.c_str());
}

bool PhiProfileService::SetDownloadDirectory(const std::string& profile_id,
                                             const std::string& dir) {
  return framework_.SetDownloadDirectory(profile_id.c_str(), dir.c_str());
}

}  // namespace phi_client
