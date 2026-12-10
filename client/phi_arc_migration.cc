// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_arc_migration.h"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "base/logging.h"
#include "base/strings/string_util.h"
#include "client/phi_emoji.h"
#include "client/phi_tab_store.h"
#include "client/phi_theme.h"

namespace phi_client {

namespace {

// Arc's named icons (Ionicons names, camel case) and what stands for each
// in Phi: a Phi icon by catalog name or an emoji by its text. The Mac's
// BrowserMigrationSpaceIconResolver.arcTable, row for row; `figma` and
// `linear` (app logos) have no counterpart and take the default.
struct ArcIconRow {
  std::string_view arc;
  std::string_view phi;
};
constexpr ArcIconRow kArcIcons[] = {
    {"flash", "lightning-bolt"},
    {"notifications", "bell"},
    {"bulb", "light-bulb"},
    {"grid", "view-grid-add"},
    {"apps", "view-grid-add"},
    {"albums", "photograph"},
    {"copy", "clipboard-list"},
    {"fileTrayFull", "archive"},
    {"mail", "mail"},
    {"chatBubbleEllipses", "chat"},
    {"people", "user"},
    {"sunny", "sun"},
    {"cloud", "cloud"},
    {"cloudOutline", "cloud"},
    {"gift", "gift"},
    {"musicalNote", "music-note"},
    {"colorPallete", "color-swatch"},
    {"video", "film"},
    {"map", "map"},
    {"rss", "rss"},
    {"server", "server"},
    {"moon", "moon"},
    {"search", "search-circle"},
    {"star", "⭐"},
    {"bookmark", "\U0001F516"},
    {"heart", "❤️"},
    {"flag", "\U0001F6A9"},
    {"triangle", "\U0001F53A"},
    {"medical", "✳️"},
    {"shapes", "\U0001F537"},
    {"layers", "\U0001F5C2️"},
    {"checkbox", "✅"},
    {"book", "\U0001F4D6"},
    {"terminal", "\U0001F5A5️"},
    {"construction", "\U0001F6E0️"},
    {"square", "⬜"},
    {"ellipse", "⚪"},
    {"planet", "\U0001FA90"},
    {"leaf", "\U0001F343"},
    {"restaurant", "\U0001F374"},
    {"barbell", "\U0001F3CB️"},
    {"airplane", "✈️"},
    {"bandage", "\U0001FA79"},
    {"code", "\U0001F4BB"},
    {"baseball", "⚾"},
    {"bonfire", "\U0001F525"},
    {"pizza", "\U0001F355"},
    {"skull", "\U0001F480"},
    {"receipt", "\U0001F9FE"},
    {"thumbsUp", "\U0001F44D"},
    {"train", "\U0001F686"},
    {"egg", "\U0001F95A"},
    {"paw", "\U0001F43E"},
    {"bag", "\U0001F6CD️"},
    {"bed", "\U0001F6CF️"},
    {"folder", "\U0001F4C1"},
    {"calendar", "\U0001F4C5"},
    {"document", "\U0001F4C4"},
    {"github", "\U0001F419"},
};

// `base` unless a name in `taken` (any ASCII case) has it; then the first
// free "base 2", "base 3"… (the Mac planner's uniqueProfileName).
std::string UniqueName(const std::string& base, std::set<std::string>* taken) {
  std::string name = base;
  for (int n = 2; taken->count(base::ToLowerASCII(name)); ++n) {
    name = base + " " + std::to_string(n);
  }
  taken->insert(base::ToLowerASCII(name));
  return name;
}

// The directory a Space's data goes with: Default when Arc's record of its
// profile is unreadable (never a guessed directory).
std::string SpaceDirectory(const PhiArcSpace& space) {
  return space.profile_directory.value_or("Default");
}

// Arc's own name for a profile directory: its Local State name, else "Arc"
// for Default and the directory for the others.
std::string ArcProfileName(const std::vector<PhiChromiumProfile>& arc_profiles,
                           const std::string& dir) {
  std::string name;
  for (const PhiChromiumProfile& arc : arc_profiles) {
    if (arc.directory == dir) {
      name = std::string(base::TrimWhitespaceASCII(arc.name, base::TRIM_ALL));
      break;
    }
  }
  if (name.empty()) {
    name = dir == "Default" ? std::string("Arc") : dir;
  }
  return name;
}

// The Mac's restoringDefaultBoundSpaces: a default-bound Space goes iff one
// of Default's readable Spaces goes. With no readable sibling it keeps what
// the profile-level change gave it.
PhiArcMigrationSelection RestoreDefaultBound(PhiArcMigrationSelection selection,
                                             const PhiArcSidebar& sidebar) {
  bool has_sibling = false;
  bool sibling_ticked = false;
  for (const PhiArcSpace& space : sidebar.spaces) {
    if (space.profile_directory && *space.profile_directory == "Default") {
      has_sibling = true;
      sibling_ticked |= selection.ticked_space_ids.count(space.id) > 0;
    }
  }
  if (!has_sibling) {
    return selection;
  }
  for (const PhiArcSpace& space : sidebar.spaces) {
    if (!space.profile_directory) {
      if (sibling_ticked) {
        selection.ticked_space_ids.insert(space.id);
      } else {
        selection.ticked_space_ids.erase(space.id);
      }
    }
  }
  return selection;
}

}  // namespace

PhiArcMigrationSelection PhiArcSelectAll(const PhiArcSidebar& sidebar) {
  PhiArcMigrationSelection selection;
  for (const PhiArcSpace& space : sidebar.spaces) {
    selection.ticked_space_ids.insert(space.id);
  }
  return selection;
}

PhiArcMigrationSelection PhiArcSetProfile(PhiArcMigrationSelection selection,
                                          const PhiArcSidebar& sidebar,
                                          const std::string& profile_directory,
                                          bool ticked) {
  for (const PhiArcSpace& space : sidebar.spaces) {
    if (SpaceDirectory(space) != profile_directory) {
      continue;
    }
    if (ticked) {
      selection.ticked_space_ids.insert(space.id);
    } else {
      selection.ticked_space_ids.erase(space.id);
    }
  }
  return RestoreDefaultBound(std::move(selection), sidebar);
}

PhiArcMigrationSelection PhiArcSetSpace(PhiArcMigrationSelection selection,
                                        const PhiArcSidebar& sidebar,
                                        const std::string& space_id,
                                        bool ticked) {
  for (const PhiArcSpace& space : sidebar.spaces) {
    if (space.id != space_id || !space.profile_directory) {
      continue;
    }
    if (ticked) {
      selection.ticked_space_ids.insert(space.id);
    } else {
      selection.ticked_space_ids.erase(space.id);
    }
  }
  return RestoreDefaultBound(std::move(selection), sidebar);
}

PhiArcMigrationSelection PhiArcKeepPresent(PhiArcMigrationSelection selection,
                                           const PhiArcSidebar& sidebar) {
  std::set<std::string> present;
  for (const PhiArcSpace& space : sidebar.spaces) {
    if (selection.ticked_space_ids.count(space.id)) {
      present.insert(space.id);
    }
  }
  selection.ticked_space_ids = std::move(present);
  return RestoreDefaultBound(std::move(selection), sidebar);
}

std::vector<PhiArcPreviewRow> PhiArcPreviewRows(
    const PhiArcSidebar& sidebar,
    const std::vector<PhiChromiumProfile>& arc_profiles,
    const std::vector<std::string>& taken_names,
    const PhiArcMigrationSelection& selection) {
  const PhiArcMigrationPlan plan =
      PhiPlanArcMigration(sidebar, arc_profiles, taken_names, selection);
  std::vector<PhiArcPreviewRow> rows;
  std::map<std::string, size_t> index;
  for (const PhiArcSpace& space : sidebar.spaces) {
    const std::string dir = SpaceDirectory(space);
    auto [it, inserted] = index.emplace(dir, rows.size());
    if (inserted) {
      PhiArcPreviewRow row;
      row.profile_directory = dir;
      row.display_name = ArcProfileName(arc_profiles, dir);
      for (const PhiArcMigrationPlan::Profile& planned : plan.profiles) {
        if (planned.source_directory == dir) {
          row.display_name = planned.display_name;
        }
      }
      rows.push_back(std::move(row));
    }
    PhiArcPreviewRow::Space entry;
    entry.id = space.id;
    entry.title = space.title;
    entry.icon_emoji = space.icon_emoji;
    entry.icon_name = space.icon_name;
    entry.color_hex = space.color_hex;
    entry.ticked = selection.ticked_space_ids.count(space.id) > 0;
    entry.default_bound = !space.profile_directory;
    rows[it->second].spaces.push_back(std::move(entry));
  }
  for (PhiArcPreviewRow& row : rows) {
    const auto ticked = std::count_if(
        row.spaces.begin(), row.spaces.end(),
        [](const PhiArcPreviewRow::Space& s) { return s.ticked; });
    row.tick = ticked == 0 ? PhiArcTick::kOff
               : ticked == static_cast<std::ptrdiff_t>(row.spaces.size())
                   ? PhiArcTick::kOn
                   : PhiArcTick::kMixed;
  }
  for (const PhiArcFavorites& favorites : sidebar.favorites) {
    const std::string dir = favorites.profile_directory.value_or("Default");
    if (favorites.entries.empty() || index.count(dir)) {
      continue;
    }
    index.emplace(dir, rows.size());
    PhiArcPreviewRow row;
    row.profile_directory = dir;
    row.display_name = ArcProfileName(arc_profiles, dir);
    row.no_spaces = true;
    rows.push_back(std::move(row));
  }
  return rows;
}

PhiArcMigrationPlan PhiPlanArcMigration(
    const PhiArcSidebar& sidebar,
    const std::vector<PhiChromiumProfile>& arc_profiles,
    const std::vector<std::string>& taken_names) {
  return PhiPlanArcMigration(sidebar, arc_profiles, taken_names,
                             PhiArcSelectAll(sidebar));
}

PhiArcMigrationPlan PhiPlanArcMigration(
    const PhiArcSidebar& sidebar,
    const std::vector<PhiChromiumProfile>& arc_profiles,
    const std::vector<std::string>& taken_names,
    const PhiArcMigrationSelection& selection) {
  PhiArcMigrationPlan plan;
  // Arc's Spaces grouped by profile, in the order each profile first
  // appears in the sidebar. An unreadable profile goes with Default: never
  // a guessed directory. Only the ticked Spaces count.
  std::map<std::string, size_t> index;
  // Every profile with a Space, ticked or not: its Favorites are never
  // "left behind" (an unticked profile is the user's choice).
  std::set<std::string> with_spaces;
  for (const PhiArcSpace& space : sidebar.spaces) {
    with_spaces.insert(SpaceDirectory(space));
  }
  for (const PhiArcSpace& space : sidebar.spaces) {
    if (!selection.ticked_space_ids.count(space.id)) {
      continue;
    }
    const std::string dir = SpaceDirectory(space);
    if (!space.profile_directory) {
      ++plan.unknown_profile_spaces;
    }
    auto [it, inserted] = index.emplace(dir, plan.profiles.size());
    if (inserted) {
      PhiArcMigrationPlan::Profile profile;
      profile.source_directory = dir;
      plan.profiles.push_back(std::move(profile));
    }
    plan.profiles[it->second].spaces.push_back(space);
    ++plan.space_count;
    plan.bookmark_count += PhiCountImportBookmarks(space.root);
  }
  for (const PhiArcFavorites& favorites : sidebar.favorites) {
    const std::string dir = favorites.profile_directory.value_or("Default");
    auto it = index.find(dir);
    if (it == index.end()) {
      if (favorites.entries.empty() || with_spaces.count(dir)) {
        continue;
      }
      plan.favorites_left_behind += static_cast<int>(favorites.entries.size());
      std::string name = dir;
      for (const PhiChromiumProfile& arc : arc_profiles) {
        if (arc.directory == dir && !arc.name.empty()) {
          name = arc.name;
        }
      }
      if (std::find(plan.left_behind_profiles.begin(),
                    plan.left_behind_profiles.end(),
                    name) == plan.left_behind_profiles.end()) {
        plan.left_behind_profiles.push_back(name);
      }
      continue;
    }
    std::vector<PhiImportBookmark>& to = plan.profiles[it->second].favorites;
    to.insert(to.end(), favorites.entries.begin(), favorites.entries.end());
    plan.favorite_count += static_cast<int>(favorites.entries.size());
  }
  // Names: Arc's own for the directory (its Local State), the directory
  // when Arc has none; never one a Phi profile (or an earlier row) has.
  std::set<std::string> taken;
  for (const std::string& name : taken_names) {
    taken.insert(base::ToLowerASCII(name));
  }
  for (PhiArcMigrationPlan::Profile& profile : plan.profiles) {
    const std::string name =
        ArcProfileName(arc_profiles, profile.source_directory);
    profile.source_name = name;
    profile.display_name = UniqueName(name, &taken);
    if (profile.source_directory == "Default") {
      plan.unknown_profile_target = profile.display_name;
    }
  }
  return plan;
}

std::string PhiArcSpaceIconStorage(const PhiArcSpace& space) {
  if (!space.icon_emoji.empty()) {
    return PhiNormalizeIconName(space.icon_emoji);
  }
  for (const ArcIconRow& row : kArcIcons) {
    if (row.arc == space.icon_name) {
      return PhiNormalizeIconName(std::string(row.phi));
    }
  }
  return std::string();
}

std::string PhiArcSpaceThemeId(const PhiArcSpace& space) {
  PhiColor color = 0;
  if (space.color_hex.empty() || !PhiParseColorHex(space.color_hex, &color)) {
    return std::string();
  }
  return PhiNearestThemeId(color);
}

PhiArcMigration::PhiArcMigration(Host& host) : host_(host) {}
PhiArcMigration::~PhiArcMigration() = default;

bool PhiArcMigration::Start(PhiArcMigrationPlan plan) {
  if (running() || plan.profiles.empty()) {
    return false;
  }
  plan_ = std::move(plan);
  next_ = 0;
  pin_scope_ = host_.ArcMigrationTabStore().pin_scope();
  report_ = Report();
  report_.favorites_left_behind = plan_.favorites_left_behind;
  if (report_.favorites_left_behind > 0) {
    ++report_.problems;
  }
  LOG(INFO) << "[ArcMigration] start: " << plan_.profiles.size()
            << " profile(s), " << plan_.space_count << " Space(s)";
  RequestNext();
  return true;
}

void PhiArcMigration::RequestNext() {
  if (next_ >= plan_.profiles.size()) {
    Finish();
    return;
  }
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_++];
  current_ = ProfileOutcome();
  current_.display_name = planned.display_name;
  current_.pins_in_source = static_cast<int>(planned.favorites.size());
  data_space_.clear();
  data_window_ = 0;
  stage_ = Stage::kAwaitingProfile;
  Progress progress;
  progress.stage = Progress::Stage::kCreating;
  progress.profile_name = planned.display_name;
  progress.index = static_cast<int>(next_);
  progress.count = static_cast<int>(plan_.profiles.size());
  host_.ArcMigrationProgress(progress);
  host_.ArcMigrationRequestProfile(planned.display_name);
}

void PhiArcMigration::OnProfileCreated(const std::string& display_name,
                                       const std::string& profile_id) {
  if (stage_ != Stage::kAwaitingProfile || next_ == 0 ||
      plan_.profiles[next_ - 1].display_name != display_name) {
    return;
  }
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_ - 1];
  if (profile_id.empty()) {
    // Its Spaces are not created: they would have nowhere to bind.
    LOG(WARNING) << "[ArcMigration] profile not created: "
                 << planned.source_directory;
    ++report_.problems;
    for (const PhiArcSpace& space : planned.spaces) {
      SpaceOutcome s;
      s.title = space.title;
      s.bookmarks_in_source = PhiCountImportBookmarks(space.root);
      current_.spaces.push_back(std::move(s));
    }
    FinishProfile();
    return;
  }
  current_.profile_id = profile_id;
  ++report_.profiles_created;
  BuildProfile(planned, &current_);
  // The browser data, through a window on the profile's first new Space.
  for (const SpaceOutcome& space : current_.spaces) {
    if (!space.space_id.empty()) {
      data_space_ = space.space_id;
      break;
    }
  }
  if (data_space_.empty()) {
    FinishProfile();  // kNotAttempted: no Space to open.
    return;
  }
  Progress progress;
  progress.stage = Progress::Stage::kImporting;
  progress.profile_name = planned.display_name;
  progress.index = static_cast<int>(next_);
  progress.count = static_cast<int>(plan_.profiles.size());
  host_.ArcMigrationProgress(progress);
  stage_ = Stage::kAwaitingWindow;
  host_.ArcMigrationOpenWindow(profile_id, data_space_);
}

void PhiArcMigration::OnWindowReady(const std::string& space_id,
                                    int64_t window_id) {
  if (stage_ != Stage::kAwaitingWindow || space_id != data_space_) {
    return;
  }
  if (window_id == 0) {
    LOG(WARNING) << "[ArcMigration] no window for the browser data";
    current_.data = DataOutcome::kFailed;
    ++report_.problems;
    FinishProfile();
    return;
  }
  data_window_ = window_id;
  stage_ = Stage::kAwaitingImport;
  host_.ArcMigrationImportData(window_id, current_.profile_id, data_space_,
                               plan_.profiles[next_ - 1].source_directory);
}

void PhiArcMigration::OnDataImported(bool success) {
  if (stage_ != Stage::kAwaitingImport) {
    return;
  }
  current_.data = success ? DataOutcome::kImported : DataOutcome::kFailed;
  if (!success) {
    ++report_.problems;
  }
  host_.ArcMigrationSettleWindow(data_window_);
  data_window_ = 0;
  FinishProfile();
}

void PhiArcMigration::FinishProfile() {
  report_.profiles.push_back(std::move(current_));
  current_ = ProfileOutcome();
  RequestNext();
}

void PhiArcMigration::BuildProfile(const PhiArcMigrationPlan::Profile& planned,
                                   ProfileOutcome* outcome) {
  PhiTabStore& store = host_.ArcMigrationTabStore();
  std::vector<std::string> created;
  for (const PhiArcSpace& space : planned.spaces) {
    SpaceOutcome s;
    s.title = space.title;
    s.source_id = space.id;
    s.bookmarks_in_source = PhiCountImportBookmarks(space.root);
    s.space_id = host_.ArcMigrationCreateSpace(
        space.title, outcome->profile_id, PhiArcSpaceIconStorage(space),
        PhiArcSpaceThemeId(space));
    if (s.space_id.empty()) {
      LOG(WARNING) << "[ArcMigration] a Space was not created";
      ++report_.problems;
    } else {
      created.push_back(s.space_id);
      ++report_.spaces_created;
      if (report_.first_space_id.empty()) {
        report_.first_space_id = s.space_id;
        report_.first_space_title = s.title;
      }
      s.bookmarks_saved = PhiLandArcSpaceAtRoot(store, outcome->profile_id,
                                                s.space_id, space);
      if (s.bookmarks_saved < s.bookmarks_in_source) {
        ++report_.problems;
      }
    }
    outcome->spaces.push_back(std::move(s));
  }
  if (planned.favorites.empty()) {
    return;
  }
  if (created.empty()) {
    ++report_.problems;  // Its pins had no Space to go through.
    return;
  }
  // Per-Space scope: each new Space gets the profile's Favorites. Profile
  // or app scope: one collection, written through the first Space.
  if (pin_scope_ != PhiPinScope::kSpace) {
    created.resize(1);
  }
  for (size_t i = 0; i < created.size(); ++i) {
    int added = 0;
    for (const PhiImportBookmark& pin : planned.favorites) {
      const std::string guid = store.AddPinned(
          outcome->profile_id, created[i],
          pin.title.empty() ? pin.url : pin.title, pin.url, std::string(), 0,
          0);
      if (guid.empty()) {
        continue;
      }
      ++added;
      if (!pin.secondary_url.empty()) {
        store.SetRowSecondary(guid, pin.secondary_url, pin.secondary_title);
        if (!pin.layout.empty()) {
          store.SetRowLayout(guid, pin.layout);
        }
      }
    }
    if (i == 0) {
      outcome->pins_added = added;
    }
  }
  if (outcome->pins_added < outcome->pins_in_source) {
    ++report_.problems;
  }
}

void PhiArcMigration::Finish() {
  LOG(INFO) << "[ArcMigration] done: " << report_.profiles_created
            << " profile(s), " << report_.spaces_created << " Space(s), "
            << report_.problems << " problem(s)";
  stage_ = Stage::kIdle;
  plan_ = PhiArcMigrationPlan();
  Report report = std::move(report_);
  report_ = Report();
  host_.ArcMigrationFinished(std::move(report));
}

}  // namespace phi_client
