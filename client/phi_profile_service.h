// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_PROFILE_SERVICE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_PROFILE_SERVICE_H_

#include <windows.h>

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "base/values.h"
#include "client/phi_ids.h"
#include "client/phi_data_core_store.h"
#include "client/phi_data_core_profile_work.h"
#include "client/phi_settings_types.h"
#include "client/phi_sync_status.h"
#include "client/phi_window_registry.h"

namespace phi_framework {
class PhiFramework;
}  // namespace phi_framework

namespace phi_client {

// Chromium profiles (docs/architecture-review.md §3.4, lane 1 §1.2 cluster
// 14): the asynchronous creation with request tokens, rename and delete,
// the profile listing reads, the per-profile search engines and download
// directory.
//
// Invariant (§3.4): NO POLLING. A CreateProfile is filed as a PendingProfile
// under the DISPLAY NAME it was asked for — the only thing the client knows
// about the profile before the framework reports its basename — and answered
// by OnProfileCreated; a request the framework never answers is failed by
// the sweep's deadline (the framework has no failure callback), never by a
// timer that keeps looking.
class PhiProfileService {
 public:
  // A CreateProfile in flight and what to do with the profile once
  // OnProfileCreated names it. The oldest request is the fallback when the
  // name cannot be read back. Swept with kCreateTimeoutMs.
  struct PendingProfile {
    enum class Then {
      kOpenSpace,  // "+ Space & profile": create a Space on it, switch.
      kFillForm,   // The create-Space form's picker selects it.
      kReplyOnly,  // profiles.create: answer the waiting verb.
      kSyncPairing,  // The sync setup's "Create on this PC": adopt into it.
      // agentSpace.create / shadow.create {agentProfile:true} found no
      // dedicated agent profile: the window `creation` asks for follows
      // in the new one.
      kAgentWindow,
      // "Migrate from Arc…" (PHI-2342): the migration builds the profile's
      // Spaces once it exists (phi_arc_migration.h).
      kArcMigration,
    };
    std::string display_name;
    SlotId slot;
    Then then = Then::kReplyOnly;
    int pending_reply_id = 0;
    uint64_t deadline_tick = 0;
    // An agent-only profile (agentSpace.profiles.create {agentOnly:true},
    // or the dedicated agent profile when `agent_profile`): recorded as
    // such the moment it lands, before anything can list it or reply.
    bool agent_only = false;
    bool agent_profile = false;
    // Then::kAgentWindow: the window to request once the profile exists.
    phi_framework::WindowKind window_kind = phi_framework::WindowKind::kAgent;
    bool incognito = false;
    PendingCreation creation;
  };

  // What the service needs from the app once a creation lands, plus the two
  // cross-domain questions it cannot answer itself.
  class Host {
   public:
    virtual ~Host() = default;
    // A bound core view owns this account even while loading/unavailable.
    // Never fall through to the framework/legacy writer in that state.
    virtual const data_core::BrowserStore* CoreProfileStore() const { return nullptr; }
    virtual data_core::ProfileWork* CoreProfileWork() { return nullptr; }
    // Answers a verb waiting on a deferred reply (the dispatcher's slot).
    virtual void CompleteProfileReply(int reply_id, std::string json) = 0;
    // Then::kFillForm — the create-Space form's profile picker selects it.
    virtual void FillSpaceFormProfile(SlotId slot,
                                      const std::string& profile_id) = 0;
    // Then::kOpenSpace — "+ Space & profile": the Space binds the new
    // profile (bindings are immutable, which is why the Space waited for the
    // basename) and the slot enters it.
    virtual void OpenSpaceOnNewProfile(SlotId slot,
                                       const std::string& profile_id) = 0;
    // Then::kAgentWindow — the dedicated agent profile landed: request the
    // agent or shadow window `request` was waiting to open in it.
    virtual void OpenAgentWindowOnProfile(PendingProfile request,
                                          const std::string& profile_id) = 0;
    // Agent-only profiles (PhiPreferences::IsAgentProfile): hidden from the
    // user-facing reads below; the mark is recorded through the second.
    virtual bool IsAgentProfile(const std::string& profile_id,
                                const std::string& display_name) const = 0;
    virtual void MarkAgentOnlyProfile(const std::string& profile_id,
                                      bool dedicated) = 0;
    // Then::kSyncPairing — the sync setup window's requested profile landed
    // (`profile_id` empty: the creation failed or timed out).
    virtual void SyncPairingProfileCreated(const std::string& display_name,
                                           const std::string& profile_id) = 0;
    // Then::kArcMigration — the migration's profile landed (`profile_id`
    // empty: the creation failed or timed out).
    virtual void ArcMigrationProfileCreated(const std::string& display_name,
                                            const std::string& profile_id) = 0;
    // A profile was renamed or deleted: the Settings panes re-read the list.
    virtual void NoteProfilesChanged() = 0;
    // Whether any Space is still bound to `profile_id` — such a profile is
    // not deletable (the Spaces must be re-profiled or deleted first).
    virtual bool AnySpaceUsesProfile(const std::string& profile_id) const = 0;
    // Something joined or left the "in flight" set: re-arm (or stop) the
    // coordinator's sweep.
    virtual void UpdateSweepTimer() = 0;
    // The client's one analytics capture path (phi_client_analytics.h):
    // the harness ring, then the collector's consent gate and allow-list.
    virtual void CaptureAnalytics(const char* module,
                                  const char* event_name,
                                  base::DictValue properties) = 0;
  };

  PhiProfileService(phi_framework::PhiFramework& framework, Host& host);
  ~PhiProfileService();

  PhiProfileService(const PhiProfileService&) = delete;
  PhiProfileService& operator=(const PhiProfileService&) = delete;

  // --- Asynchronous creation ----------------------------------------------
  // Files a CreateProfile and asks the framework for it. A refusal answers
  // any waiting reply create_failed on the spot.
  void RequestProfile(PendingProfile pending);
  // The framework named (or failed) the profile a request asked for.
  void OnProfileCreated(const char* profile_id);
  // The requests in flight (agentSpace.profiles.create's duplicate check).
  const std::deque<PendingProfile>& pending() const { return pending_; }
  bool HasPending() const { return !pending_.empty(); }
  // Fails every request past its deadline with `timeout_reply`. Called from
  // the coordinator's sweep; the framework has no failure callback, so the
  // deadline is the only way a waiting verb learns its profile is not coming.
  void ExpirePending(uint64_t now_ms, const char* timeout_reply);

  // --- Reads ---------------------------------------------------------------
  // The USER's profiles, id and display name: every profile the framework
  // knows except the agent-only ones (the Mac's userAssignableProfiles) —
  // what every user-facing list, picker, count and sync reads.
  std::vector<PhiProfileSummary> Profiles() const;
  // Every profile, agent-only ones included: the agent verbs' view.
  std::vector<PhiProfileSummary> AllProfiles() const;
  // Only the agent-only profiles: Settings ▸ Profiles' revealed section.
  std::vector<PhiProfileSummary> AgentProfiles() const;
  // Whether `name` is taken (any case) for a profile named by the user
  // (`for_agent` false: the user's profiles, plus the reserved agent-profile
  // name) or by an agent for an agent-only one (`for_agent`: every
  // profile). `excluding` skips the profile being renamed.
  bool NameTaken(const std::string& name,
                 const std::string& excluding,
                 bool for_agent) const;
  // The user-facing list as "<id>\t<name>" rows — the SHELL host's spelling
  // (SpacesHost::ProfileSummaries, which the create-Space form, the menu
  // bar and the Kiosk chooser read). Built from Profiles(); the settings
  // panes take the structs.
  std::vector<std::string> ProfileSummaries() const;
  // The display name the framework reports for `profile_id`, or empty.
  std::string ProfileDisplayName(const std::string& profile_id) const;
  // Whether a Space, an agent Space or a shadow window still uses
  // `profile_id` — such a profile is not deletable.
  bool InUse(const std::string& profile_id) const {
    return host_.AnySpaceUsesProfile(profile_id);
  }
  // Whether the framework knows `profile_id` (the rename callback is
  // fire-and-forget, so the check has to happen on this side).
  bool KnowsProfile(const std::string& profile_id) const;

  // --- Writes --------------------------------------------------------------
  // Settings' "New Profile": a bare creation nothing is waiting on.
  void CreateProfileNamed(const std::string& name);
  bool RenameProfileById(const std::string& profile_id,
                         const std::string& name);
  // Core callers wait for this reply; bool synchronous API only admits work.
  void RenameProfileWithReply(const std::string& profile_id,
                             const std::string& name, int reply_id);
  bool DeleteProfileById(const std::string& profile_id);

  // --- Per-profile settings ------------------------------------------------
  // The profile's engines, the default flagged. EMPTY while the profile is
  // not loaded — which is what greys the Settings row out.
  std::vector<PhiSearchEngineRow> SearchEngines(
      const std::string& profile_id) const;
  bool SetSearchEngine(const std::string& profile_id,
                       const std::string& keyword);
  // Chromium sync's status for a LOADED profile (the Mac's
  // ChromiumSyncStatus.read over the framework's ProfileSyncStatusJson);
  // checking when the payload is unknown, nullopt when the profile is not
  // loaded (its sync is not running; the query never loads it). Its
  // enabled categories, when `categories` is given.
  std::optional<sync::ContextStatus> ProfileSyncStatus(
      const std::string& profile_id,
      std::vector<std::string>* categories = nullptr) const;
  // The inputs of the sync summary (the Mac's DevicesSettingView statusSection):
  // "Phi data" first, then the profiles in the framework's order. A profile
  // that is not loaded has no running sync to report and is left out (the Mac
  // lists every profile; Windows loads them lazily, and the status query must
  // never load one).
  struct SyncStatusRows {
    std::vector<sync::ContextStatus> contexts;
    std::set<std::string> required;
    std::vector<std::string> rows;
  };
  SyncStatusRows SyncStatus(std::optional<sync::ContextStatus> native) const;
  std::string DownloadDirectory(const std::string& profile_id) const;
  bool SetDownloadDirectory(const std::string& profile_id,
                            const std::string& dir);

  // How long a CreateProfile may stay unanswered before the sweep presumes
  // it lost. Shared with the window-creation deadline.
  static constexpr uint64_t kCreateTimeoutMs = 20 * 1000;

 private:
  RAW_PTR_EXCLUSION phi_framework::PhiFramework& framework_;
  RAW_PTR_EXCLUSION Host& host_;
  std::deque<PendingProfile> pending_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
  void CompleteCreation(PendingProfile request, const std::string& id);
  void FailCreation(const PendingProfile& request);
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_PROFILE_SERVICE_H_
