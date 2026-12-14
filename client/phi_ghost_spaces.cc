// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_ghost_spaces.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "base/json/json_reader.h"
#include "base/values.h"

namespace phi_client {

PhiGhostSpaces::PhiGhostSpaces(model::PhiRestoreModel* model)
    : model_(model) {}

PhiGhostSpaces::~PhiGhostSpaces() = default;

void PhiGhostSpaces::MarkDirty() const {
  if (dirty_callback_) {
    dirty_callback_();
  }
}

void PhiGhostSpaces::Freeze() {
  saved_ = model_->groups;
  parked_.clear();
  awaiting_rebuild_.clear();
  orphans_.clear();
}

std::set<std::string> PhiGhostSpaces::Profiles() const {
  std::set<std::string> profiles;
  for (const model::RestoreGroup& group : saved_) {
    for (const model::RememberedWindow& row : group.windows) {
      profiles.insert(row.profile);
    }
  }
  return profiles;
}

std::vector<int> PhiGhostSpaces::EagerWindowIds(
    const std::function<bool(const std::string&)>& has_space) const {
  std::vector<int> eager;
  const auto add = [&eager](int64_t id) {
    if (BrowserId{id}.valid() &&
        std::find(eager.begin(), eager.end(), static_cast<int>(id)) ==
            eager.end()) {
      eager.push_back(static_cast<int>(id));
    }
  };
  // Each group's landing window, the key group's first: they are the
  // windows that were on screen.
  for (const model::RestoreGroup& group : saved_) {
    for (const model::RememberedWindow& row : group.windows) {
      if (row.space_id == group.active_space_id) {
        add(row.window_id);
        break;
      }
    }
  }
  // Fail-eager: a window whose Space this run does not know.
  if (has_space) {
    for (const model::RestoreGroup& group : saved_) {
      for (const model::RememberedWindow& row : group.windows) {
        if (!has_space(row.space_id)) {
          add(row.window_id);
        }
      }
    }
  }
  return eager;
}

std::optional<PhiGhostSpaces::Remembered> PhiGhostSpaces::LandingWindow(
    const std::string& space_id) const {
  for (const model::RestoreGroup& group : saved_) {
    if (group.active_space_id != space_id) {
      continue;
    }
    for (const model::RememberedWindow& row : group.windows) {
      if (row.space_id == space_id) {
        return Remembered{row.profile, BrowserId{row.window_id}};
      }
    }
  }
  return std::nullopt;
}

std::optional<PhiGhostSpaces::Ghost> PhiGhostSpaces::SavedWindow(
    BrowserId window_id) const {
  if (!window_id.valid()) {
    return std::nullopt;
  }
  for (size_t g = 0; g < saved_.size(); ++g) {
    for (const model::RememberedWindow& row : saved_[g].windows) {
      if (row.window_id == window_id.value) {
        return Ghost{row.space_id, static_cast<int>(g),
                     Remembered{row.profile, window_id}};
      }
    }
  }
  return std::nullopt;
}

void PhiGhostSpaces::ReplaceFromReceipt(const std::string& receipt_json) {
  // REPLACE, never merge: the receipt describes the whole ghost store, so a
  // window missing from it is not parked any more (and one this reopen never
  // touched is still parked and must survive). The model's advisory copy is
  // replaced the same way — it records what the LAST receipt said.
  parked_.clear();
  orphans_.clear();
  model_->parked.clear();
  MarkDirty();
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(receipt_json, base::JSON_PARSE_RFC);
  if (!root) {
    return;
  }
  const base::ListValue* parked = root->FindList("parked");
  if (!parked) {
    return;  // An empty receipt means nothing is parked — a real answer.
  }
  for (const base::Value& v : *parked) {
    const base::DictValue* d = v.GetIfDict();
    const std::string* profile = d ? d->FindString("profile") : nullptr;
    const base::ListValue* ids = d ? d->FindList("windowIds") : nullptr;
    if (!profile || !ids) {
      continue;
    }
    for (const base::Value& id_value : *ids) {
      if (!id_value.is_int()) {
        continue;
      }
      const BrowserId window_id{id_value.GetInt()};
      model_->parked[*profile].push_back(window_id.value);
      // Map back to the saved group that holds this window: it parks
      // behind that group and Space.
      std::optional<Ghost> saved = SavedWindow(window_id);
      if (saved && saved->window.profile == *profile) {
        parked_.push_back(std::move(*saved));
      } else {
        orphans_.push_back(Remembered{*profile, window_id});
      }
    }
  }
  // Saved order (group, then the group's own order), so every pick below is
  // deterministic.
  std::stable_sort(parked_.begin(), parked_.end(),
                   [](const Ghost& a, const Ghost& b) {
                     return a.group < b.group;
                   });
}

const PhiGhostSpaces::Ghost* PhiGhostSpaces::ParkedWindow(
    BrowserId window_id) const {
  for (const Ghost& ghost : parked_) {
    if (ghost.window.window_id == window_id) {
      return &ghost;
    }
  }
  return nullptr;
}

bool PhiGhostSpaces::AnyParked(const std::string& space_id) const {
  return std::any_of(parked_.begin(), parked_.end(), [&](const Ghost& ghost) {
    return ghost.space_id == space_id;
  });
}

void PhiGhostSpaces::ClearParked(BrowserId window_id) {
  std::erase_if(parked_, [&](const Ghost& ghost) {
    return ghost.window.window_id == window_id;
  });
}

void PhiGhostSpaces::ClearParkedSpace(const std::string& space_id) {
  std::erase_if(parked_,
                [&](const Ghost& ghost) { return ghost.space_id == space_id; });
}

void PhiGhostSpaces::AwaitRebuild(BrowserId window_id) {
  auto it = std::find_if(parked_.begin(), parked_.end(), [&](const Ghost& g) {
    return g.window.window_id == window_id;
  });
  if (it == parked_.end()) {
    return;  // Arrived inside the call (AttachRestoredGhost cleared it).
  }
  awaiting_rebuild_.insert_or_assign(window_id, *it);
  parked_.erase(it);
}

void PhiGhostSpaces::NoteRebuilt(BrowserId window_id) {
  awaiting_rebuild_.erase(window_id);
}

std::optional<PhiGhostSpaces::Ghost> PhiGhostSpaces::RebuildFailed(
    const std::string& profile,
    BrowserId window_id,
    bool keep) {
  auto it = awaiting_rebuild_.find(window_id);
  if (it == awaiting_rebuild_.end() || it->second.window.profile != profile) {
    return std::nullopt;
  }
  const Ghost record = it->second;
  awaiting_rebuild_.erase(it);
  if (keep && !ParkedWindow(window_id)) {
    // Put back as parked: the next switch materializes it again.
    parked_.push_back(record);
    std::stable_sort(parked_.begin(), parked_.end(),
                     [](const Ghost& a, const Ghost& b) {
                       return a.group < b.group;
                     });
  }
  return record;
}

std::vector<PhiGhostSpaces::Ghost> PhiGhostSpaces::AwaitingRebuilds() const {
  std::vector<Ghost> out;
  for (const auto& [window_id, held] : awaiting_rebuild_) {
    out.push_back(held);
  }
  return out;
}

std::vector<PhiGhostSpaces::Remembered> PhiGhostSpaces::Forget(
    const std::string& space_id) {
  std::vector<Remembered> parked;
  for (const Ghost& ghost : parked_) {
    if (ghost.space_id == space_id) {
      parked.push_back(ghost.window);
    }
  }
  ClearParkedSpace(space_id);
  std::erase_if(awaiting_rebuild_, [&](const auto& entry) {
    return entry.second.space_id == space_id;
  });
  const auto in_space = [&](const model::RememberedWindow& row) {
    return row.space_id == space_id;
  };
  // Out of the frozen record too (a saved group keeps its index: the
  // parked records and slot links point at it).
  for (model::RestoreGroup& group : saved_) {
    std::erase_if(group.windows, in_space);
  }
  bool changed = false;
  for (model::RestoreGroup& group : model_->groups) {
    changed |= std::erase_if(group.windows, in_space) > 0;
  }
  if (changed) {
    std::erase_if(model_->groups, [](const model::RestoreGroup& group) {
      return group.windows.empty();
    });
    MarkDirty();
  }
  return parked;
}

}  // namespace phi_client
