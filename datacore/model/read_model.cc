// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/read_model.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>

#include "datacore/codec/host_v1.h"
#include "datacore/model/bookmarks_view.h"
#include "datacore/model/pins_view.h"
#include "datacore/model/profiles_view.h"
#include "datacore/model/rules_view.h"
#include "datacore/model/settings_view.h"
#include "datacore/model/spaces_view.h"

namespace phi_datacore::model {

namespace {

constexpr host_v1::Family kFamilies[] = {
    host_v1::Family::kProfiles, host_v1::Family::kSpaces,
    host_v1::Family::kPins,     host_v1::Family::kBookmarks,
    host_v1::Family::kRules,    host_v1::Family::kSettings};

bool Known(host_v1::Family family) {
  for (const host_v1::Family known : kFamilies) {
    if (family == known) {
      return true;
    }
  }
  return false;
}

}  // namespace

Families Families::All() {
  Families all;
  for (const host_v1::Family family : kFamilies) {
    all.Add(family);
  }
  return all;
}

void Families::Add(host_v1::Family family) {
  if (Known(family)) {
    bits_ |= 1u << static_cast<uint32_t>(family);
  }
}

void Families::Add(const Families& other) {
  bits_ |= other.bits_;
}

bool Families::Has(host_v1::Family family) const {
  return Known(family) && (bits_ & (1u << static_cast<uint32_t>(family)));
}

const char* FamilyName(host_v1::Family family) {
  switch (family) {
    case host_v1::Family::kProfiles:
      return "PROFILES";
    case host_v1::Family::kSpaces:
      return "SPACES";
    case host_v1::Family::kPins:
      return "PINS";
    case host_v1::Family::kBookmarks:
      return "BOOKMARKS";
    case host_v1::Family::kRules:
      return "RULES";
    case host_v1::Family::kSettings:
      return "SETTINGS";
    default:
      return "UNSPECIFIED";
  }
}

struct ReadModel::Views {
  std::shared_ptr<const ProfilesView> profiles;
  std::shared_ptr<const SpacesView> spaces;
  std::shared_ptr<const PinsView> pins;
  std::shared_ptr<const BookmarksView> bookmarks;
  std::shared_ptr<const RulesView> rules;
  std::shared_ptr<const SettingsView> settings;
};

namespace {

// The snapshot content of |family| (its index in Snapshot.content).
size_t ContentIndex(host_v1::Family family) {
  switch (family) {
    case host_v1::Family::kProfiles:
      return host_v1::Snapshot::kProfiles;
    case host_v1::Family::kSpaces:
      return host_v1::Snapshot::kSpaces;
    case host_v1::Family::kPins:
      return host_v1::Snapshot::kPins;
    case host_v1::Family::kBookmarks:
      return host_v1::Snapshot::kBookmarks;
    case host_v1::Family::kRules:
      return host_v1::Snapshot::kRules;
    case host_v1::Family::kSettings:
      return host_v1::Snapshot::kSettings;
    default:
      return 0;
  }
}

template <size_t I, class View>
void Build(const host_v1::Snapshot& snapshot,
           std::shared_ptr<const View>* view) {
  *view =
      std::make_shared<const View>(FromSnapshot(std::get<I>(snapshot.content)));
}

// Moves |*incoming| into |*installed|; true when the views differ (one of
// them absent counts as different).
template <class View>
bool Install(std::shared_ptr<const View>* installed,
             std::shared_ptr<const View>* incoming) {
  const bool differs =
      !*installed || !*incoming || !(**installed == **incoming);
  *installed = std::move(*incoming);
  return differs;
}

// What a Completed that is no snapshot says, for the log.
const char* FailureName(const host_v1::Completed& completed) {
  switch (completed.result.index()) {
    case host_v1::Completed::kFailed:
      return "failed";
    case host_v1::Completed::kCancelled:
      return "cancelled";
    case host_v1::Completed::kInterrupted:
      return "interrupted";
    case host_v1::Completed::kRetired:
      return "retired";
    default:
      return "not a snapshot";
  }
}

}  // namespace

ReadModel::ReadModel(std::string store, Submit submit, Log log)
    : store_(std::move(store)),
      submit_(std::move(submit)),
      log_(std::move(log)),
      installed_(std::make_unique<Views>()),
      received_(std::make_unique<Views>()) {
  for (const host_v1::Family family : kFamilies) {
    families_[family] = FamilyState();
  }
}

ReadModel::~ReadModel() {
  if (destroyed_) {
    *destroyed_ = true;
  }
}

void ReadModel::SetListener(Listener listener) {
  listener_ = std::move(listener);
}

ReadModel::FamilyState& ReadModel::state(host_v1::Family family) {
  return families_.at(family);
}

const ReadModel::FamilyState& ReadModel::state(host_v1::Family family) const {
  return families_.at(family);
}

void ReadModel::Begin() {
  begun_ = true;
  for (const host_v1::Family family : kFamilies) {
    state(family).dirty = true;
  }
  Kick();
}

void ReadModel::OnChanged(const host_v1::Changed& changed) {
  revision_ = std::max(revision_, changed.revision);
  for (const host_v1::ChangedFamily& named : changed.families) {
    if (Known(named.family)) {
      state(named.family).dirty = true;
    }
  }
  Kick();
}

void ReadModel::Kick() {
  if (!begun_ || stopped_ || failed_) {
    return;
  }
  // A round in flight takes no more reads, but for those the mailbox
  // refused (busy_): the round is not over until they are read too.
  if (!in_flight_.empty() && !busy_) {
    return;
  }
  busy_ = false;
  for (const host_v1::Family family : kFamilies) {
    FamilyState& family_state = state(family);
    if (!family_state.dirty) {
      continue;
    }
    // Clean before the read: a change that arrives after this point is
    // newer than the read (DC AccountSession.swift refresh).
    family_state.dirty = false;
    host_v1::Submission read;
    read.work.emplace<host_v1::Submission::kRead>().family = family;
    const Submitted submitted = submit_(read);
    if (submitted.status == SubmitStatus::kBusy) {
      // The mailbox is full: the family waits for the next Completed, and
      // the round's views wait for it.
      family_state.dirty = true;
      busy_ = true;
      log_(std::string("the read of ") + FamilyName(family) +
           " waits: the core is busy");
      return;
    }
    if (submitted.status != SubmitStatus::kAccepted) {
      failed_ = true;
      log_(std::string("the read of ") + FamilyName(family) +
           " was refused; the account is not read any more");
      return;
    }
    in_flight_[submitted.ticket] = family;
  }
}

bool ReadModel::Receive(host_v1::Family family,
                        const host_v1::Snapshot& snapshot) {
  if (snapshot.content.index() != ContentIndex(family)) {
    log_(std::string("the read of ") + FamilyName(family) +
         " answered another family");
    return false;
  }
  if (snapshot.store != store_) {
    log_(std::string("a snapshot of ") + FamilyName(family) +
         " of another store was dropped");
    return false;
  }
  if (snapshot.revision < state(family).revision) {
    log_(std::string("an older snapshot of ") + FamilyName(family) +
         " was dropped");
    return false;
  }
  switch (family) {
    case host_v1::Family::kProfiles:
      Build<host_v1::Snapshot::kProfiles>(snapshot, &received_->profiles);
      break;
    case host_v1::Family::kSpaces:
      Build<host_v1::Snapshot::kSpaces>(snapshot, &received_->spaces);
      break;
    case host_v1::Family::kPins:
      Build<host_v1::Snapshot::kPins>(snapshot, &received_->pins);
      break;
    case host_v1::Family::kBookmarks:
      Build<host_v1::Snapshot::kBookmarks>(snapshot, &received_->bookmarks);
      break;
    case host_v1::Family::kRules:
      Build<host_v1::Snapshot::kRules>(snapshot, &received_->rules);
      break;
    case host_v1::Family::kSettings:
      Build<host_v1::Snapshot::kSettings>(snapshot, &received_->settings);
      break;
    default:
      return false;
  }
  received_families_.Add(family);
  state(family).revision = snapshot.revision;
  return true;
}

bool ReadModel::OnCompleted(const host_v1::Completed& completed) {
  const auto found = in_flight_.find(completed.ticket);
  if (found == in_flight_.end()) {
    // Another reader's answer may have freed the mailbox.
    Kick();
    return false;
  }
  const host_v1::Family family = found->second;
  in_flight_.erase(found);
  if (stopped_) {
    return true;  // The mount ended: nothing is installed any more.
  }
  const host_v1::Snapshot* snapshot =
      std::get_if<host_v1::Completed::kSnapshot>(&completed.result);
  if (!snapshot) {
    log_(std::string("the read of ") + FamilyName(family) + " " +
         FailureName(completed));
  }
  if (!snapshot || !Receive(family, *snapshot)) {
    state(family).stale = true;
    if (!Has(family)) {
      // Nothing to show for it: the first load cannot complete.
      failed_ = true;
    }
  }
  if (busy_) {
    Kick();  // This answer freed a place in the mailbox.
  }
  if (in_flight_.empty() && !busy_ && !failed_) {
    EndRound();
  }
  return true;
}

bool ReadModel::Has(host_v1::Family family) const {
  switch (family) {
    case host_v1::Family::kProfiles:
      return installed_->profiles != nullptr;
    case host_v1::Family::kSpaces:
      return installed_->spaces != nullptr;
    case host_v1::Family::kPins:
      return installed_->pins != nullptr;
    case host_v1::Family::kBookmarks:
      return installed_->bookmarks != nullptr;
    case host_v1::Family::kRules:
      return installed_->rules != nullptr;
    case host_v1::Family::kSettings:
      return installed_->settings != nullptr;
    default:
      return false;
  }
}

void ReadModel::EndRound() {
  const bool was_loaded = loaded();
  Families changed;
  const auto install = [&](host_v1::Family family, auto* installed,
                           auto* incoming) {
    if (!received_families_.Has(family)) {
      return;
    }
    state(family).stale = false;
    if (Install(installed, incoming)) {
      changed.Add(family);
    }
  };
  install(host_v1::Family::kProfiles, &installed_->profiles,
          &received_->profiles);
  install(host_v1::Family::kSpaces, &installed_->spaces, &received_->spaces);
  install(host_v1::Family::kPins, &installed_->pins, &received_->pins);
  install(host_v1::Family::kBookmarks, &installed_->bookmarks,
          &received_->bookmarks);
  install(host_v1::Family::kRules, &installed_->rules, &received_->rules);
  install(host_v1::Family::kSettings, &installed_->settings,
          &received_->settings);
  received_families_ = Families();
  // The first load is installed without a word: the host reads it when it
  // is told the load is done.
  if (was_loaded && !changed.empty() && !Notify(changed)) {
    return;  // The listener destroyed the model.
  }
  Kick();
}

bool ReadModel::Notify(const Families& changed) {
  undelivered_.Add(changed);
  if (delivering_) {
    return true;  // Told after the call in progress returns.
  }
  delivering_ = true;
  bool destroyed = false;
  destroyed_ = &destroyed;
  while (!undelivered_.empty()) {
    const Families next = undelivered_;
    undelivered_ = Families();
    if (listener_) {
      // A copy: the call may destroy the model, and |listener_| with it.
      const Listener listener = listener_;
      listener(next);
      if (destroyed) {
        return false;
      }
    }
  }
  destroyed_ = nullptr;
  delivering_ = false;
  return true;
}

void ReadModel::Stop() {
  stopped_ = true;
}

bool ReadModel::loaded() const {
  for (const host_v1::Family family : kFamilies) {
    if (!Has(family)) {
      return false;
    }
  }
  return true;
}

bool ReadModel::Pending(const Families& families) const {
  if (!begun_ || stopped_ || failed_) {
    return false;
  }
  for (const host_v1::Family family : kFamilies) {
    if (!families.Has(family)) {
      continue;
    }
    // Answered but not installed: its round waits for other answers.
    if (state(family).dirty || received_families_.Has(family)) {
      return true;
    }
    for (const auto& [ticket, read] : in_flight_) {
      if (read == family) {
        return true;
      }
    }
  }
  return false;
}

bool ReadModel::stale(host_v1::Family family) const {
  return Known(family) && state(family).stale;
}

std::shared_ptr<const ProfilesView> ReadModel::profiles() const {
  return installed_->profiles;
}
std::shared_ptr<const SpacesView> ReadModel::spaces() const {
  return installed_->spaces;
}
std::shared_ptr<const PinsView> ReadModel::pins() const {
  return installed_->pins;
}
std::shared_ptr<const BookmarksView> ReadModel::bookmarks() const {
  return installed_->bookmarks;
}
std::shared_ptr<const RulesView> ReadModel::rules() const {
  return installed_->rules;
}
std::shared_ptr<const SettingsView> ReadModel::settings() const {
  return installed_->settings;
}

}  // namespace phi_datacore::model
