// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_arc_migration.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include "base/logging.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "client/phi_arc_migration_ids.h"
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

// Sets the second page and layout of a split entry (nothing to do for any
// other); false when the store refused either.
bool ApplySplit(PhiTabStore& store,
                const std::string& guid,
                const PhiImportBookmark& node,
                const std::string& partner_guid) {
  if (node.folder || node.secondary_url.empty()) {
    return true;
  }
  if (!store.SetRowSecondary(guid, node.secondary_url, node.secondary_title,
                             std::string(), 0, 0, partner_guid)) {
    return false;
  }
  if (node.layout.empty() || store.SetRowLayout(guid, node.layout)) {
    return true;
  }
  // The store refuses a layout the cell already has (a new pair starts
  // "vertical"): that is the layout asked for, not a failure.
  const std::optional<PhiRow> cell = store.Find(guid);
  return cell && cell->layout == node.layout;
}

// ApplySplit for a row an earlier run wrote but never recorded: only while
// it has no second page yet, so a split the user changed since (its page or
// its layout) is left as it is.
bool FinishSplit(PhiTabStore& store,
                 const std::string& guid,
                 const PhiImportBookmark& node,
                 const std::string& partner_guid) {
  const std::optional<PhiRow> cell = store.Find(guid);
  if (cell && !cell->url_b.empty()) {
    return true;
  }
  return ApplySplit(store, guid, node, partner_guid);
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

std::set<std::string> PhiArcSpaceIds(
    const PhiArcMigrationPlan::Profile& planned) {
  std::set<std::string> out;
  for (const PhiArcSpace& space : planned.spaces) {
    out.insert(space.id);
  }
  return out;
}

bool PhiArcLooksReassigned(const std::set<std::string>& arc_spaces,
                           const PhiArcJournalProfile& recorded,
                           const std::string& name,
                           const std::vector<std::string>& spaces) {
  if (recorded.requested_name.empty() || name == recorded.requested_name) {
    return false;
  }
  const std::string scope = PhiArcSpaceScope(recorded.target);
  std::set<std::string> ours;
  for (const std::string& arc_id : arc_spaces) {
    ours.insert(PhiArcTargetGuid(scope, arc_id));
  }
  for (const auto& [arc_id, space] : recorded.spaces) {
    ours.insert(PhiArcTargetGuid(scope, arc_id));
    if (!space.target.empty()) {
      ours.insert(space.target);
    }
  }
  bool others = false;
  for (const std::string& space_id : spaces) {
    if (ours.count(space_id) > 0) {
      return false;
    }
    others = true;
  }
  return others;
}

PhiArcJournalCounts PhiArcCountAgainstJournal(
    const PhiArcMigrationPlan& plan,
    const PhiArcJournal& journal,
    const std::map<std::string, std::string>& existing_profiles,
    const std::set<std::string>& existing_spaces,
    const std::map<std::string, std::vector<std::string>>& profile_spaces) {
  PhiArcJournalCounts counts;
  for (const PhiArcMigrationPlan::Profile& planned : plan.profiles) {
    auto recorded = journal.profiles.find(planned.source_directory);
    const std::string target = recorded == journal.profiles.end()
                                   ? std::string()
                                   : recorded->second.target;
    if (target.empty()) {
      // New, or asked for by a run that stopped (the run may find it).
      ++counts.profiles_new;
      counts.spaces_new += static_cast<int>(planned.spaces.size());
      continue;
    }
    auto existing = existing_profiles.find(target);
    const auto bound = profile_spaces.find(target);
    if (existing == existing_profiles.end() ||
        PhiArcLooksReassigned(
            PhiArcSpaceIds(planned), recorded->second, existing->second,
            bound == profile_spaces.end() ? std::vector<std::string>()
                                          : bound->second)) {
      // Lost, now kept for agents, or now another profile: the run makes
      // nothing for it.
      counts.spaces_already += static_cast<int>(planned.spaces.size());
      continue;
    }
    for (const PhiArcSpace& space : planned.spaces) {
      const std::string id =
          PhiArcTargetGuid(PhiArcSpaceScope(target), space.id);
      auto s = recorded->second.spaces.find(space.id);
      const bool made_before =
          s != recorded->second.spaces.end() && s->second.target == id;
      ++(existing_spaces.count(id) || made_before ? counts.spaces_already
                                                  : counts.spaces_new);
    }
  }
  return counts;
}

std::set<std::string> PhiArcForgetGoneProfiles(
    PhiArcJournal* journal,
    const std::set<std::string>& all_profiles,
    const std::function<bool(const std::string&)>& has_data) {
  std::set<std::string> lost;
  for (auto& [dir, recorded] : journal->profiles) {
    const std::string target = recorded.target;
    if (target.empty() || all_profiles.count(target)) {
      continue;
    }
    if (all_profiles.empty() || has_data(target)) {
      lost.insert(target);
      continue;
    }
    LOG(INFO) << "[ArcMigration] " << dir << ": its profile " << target
              << " is gone, migrating it again";
    recorded = PhiArcJournalProfile();
  }
  return lost;
}

double PhiArcNowSeconds() {
  return base::Time::Now().InSecondsFSinceUnixEpoch();
}

PhiArcMigration::PhiArcMigration(Host& host) : host_(host) {}
PhiArcMigration::~PhiArcMigration() = default;

bool PhiArcMigration::Start(PhiArcMigrationPlan plan, PhiArcJournal journal) {
  if (running() || plan.profiles.empty()) {
    return false;
  }
  plan_ = std::move(plan);
  journal_ = std::move(journal);
  next_ = 0;
  pin_scope_ = host_.ArcMigrationTabStore().pin_scope();
  // Before any profile is asked for, over the whole journal: a forgotten
  // entry no longer claims an id Chromium may hand out again.
  lost_ids_ = PhiArcForgetGoneProfiles(
      &journal_, host_.ArcMigrationAllProfileIds(),
      [this](const std::string& id) {
        return host_.ArcMigrationProfileHasData(id);
      });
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

bool PhiArcMigration::SaveJournal() {
  if (report_.journal_failed) {
    return false;
  }
  // History imported earlier in this run and long enough ago to be on disk
  // now, Phi having stayed up meanwhile: a later run need not look for it.
  const double now = PhiArcNowSeconds();
  for (auto it = history_done_at_.begin(); it != history_done_at_.end();) {
    if (now - it->second >= kPhiArcHistorySettleSeconds) {
      PhiArcJournalProfile& recorded = journal_.profiles[it->first];
      if (recorded.data == PhiArcJournalProfile::Data::kDone) {
        recorded.history_at = 0;
      }
      it = history_done_at_.erase(it);
    } else {
      ++it;
    }
  }
  const uint64_t seq = journal_posted_ + 1;
  if (host_.ArcMigrationSaveJournal(journal_, seq)) {
    journal_posted_ = seq;
    return true;
  }
  JournalFailed();
  return false;
}

void PhiArcMigration::JournalFailed() {
  if (report_.journal_failed) {
    return;
  }
  LOG(ERROR) << "[ArcMigration] journal not written: stopping";
  report_.journal_failed = true;
  ++report_.problems;
}

void PhiArcMigration::SaveJournalThen(std::function<void()> next) {
  if (!SaveJournal()) {
    FinishProfile();
    return;
  }
  WhenJournalSaved(std::move(next), [this] { FinishProfile(); });
}

void PhiArcMigration::WhenJournalSaved(std::function<void()> next,
                                       std::function<void()> failed) {
  if (report_.journal_failed) {
    failed();
    return;
  }
  if (journal_saved_ >= journal_posted_) {
    next();
    return;
  }
  stage_ = Stage::kAwaitingJournal;
  after_journal_ = std::move(next);
  journal_failed_ = std::move(failed);
}

void PhiArcMigration::OnJournalSaved(uint64_t seq, bool ok) {
  if (!running()) {
    return;
  }
  journal_saved_ = std::max(journal_saved_, seq);
  if (!ok) {
    JournalFailed();
  }
  if (stage_ != Stage::kAwaitingJournal ||
      (!report_.journal_failed && journal_saved_ < journal_posted_)) {
    return;
  }
  std::function<void()> step = report_.journal_failed
                                   ? std::move(journal_failed_)
                                   : std::move(after_journal_);
  after_journal_ = nullptr;
  journal_failed_ = nullptr;
  stage_ = Stage::kWorking;
  step();
}

void PhiArcMigration::RequestNext() {
  if (next_ >= plan_.profiles.size() || report_.journal_failed) {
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

  PhiArcJournalProfile& recorded = Recorded(planned);
  if (!recorded.target.empty()) {
    // An earlier run made this profile: land into it again if it is still
    // there, never make a new one in its place.
    bool present = false;
    std::string name;
    for (const auto& [id, profile_name] : host_.ArcMigrationProfiles()) {
      if (id == recorded.target) {
        present = true;
        name = profile_name;
      }
    }
    const bool lost = lost_ids_.count(recorded.target) > 0;
    const bool reassigned =
        present && !lost &&
        PhiArcLooksReassigned(PhiArcSpaceIds(planned), recorded, name,
                              host_.ArcMigrationSpacesOf(recorded.target));
    if (present && !lost && !reassigned &&
        !ClaimedByAnother(planned, recorded.target)) {
      current_.display_name = recorded.requested_name.empty()
                                  ? planned.display_name
                                  : recorded.requested_name;
      ++report_.profiles_reused;
      LOG(INFO) << "[ArcMigration] " << planned.source_directory
                << ": reusing " << recorded.target;
      ContinueWithProfile(recorded.target);
    } else {
      // A profile Chromium no longer lists but something still names (see
      // PhiArcForgetGoneProfiles), two Arc profiles on one Phi profile, one
      // now kept for agents, or an id now another profile's: nothing is
      // written to it.
      LOG(WARNING) << "[ArcMigration] " << planned.source_directory
                   << ": profile " << recorded.target
                   << (lost         ? " lost"
                       : reassigned ? " now another profile's"
                                    : " not available");
      current_.lost = lost;
      current_.reassigned = reassigned;
      current_.unresolved = !lost && !reassigned;
      ++report_.problems;
      FinishProfile();
    }
    return;
  }
  if (!recorded.requested_name.empty()) {
    // An earlier run asked for it and stopped before hearing back.
    current_.display_name = recorded.requested_name;
    int unsaved = 0;
    const std::vector<std::string> fits =
        RequestedProfileCandidates(planned, recorded, &unsaved);
    LOG(INFO) << "[ArcMigration] " << planned.source_directory
              << ": interrupted request, " << fits.size() << " candidate(s), "
              << unsaved << " not saved yet";
    if (fits.size() > 1 || unsaved > 0) {
      // Several, or one Chromium has not saved yet (a run that just timed
      // out waiting for it): asking again would leave it behind, and
      // nothing is written to a profile not on disk.
      current_.unresolved = true;
      ++report_.problems;
      FinishProfile();
      return;
    }
    if (fits.size() == 1) {
      recorded.target = fits[0];
      ++report_.profiles_reused;  // Made by the run that stopped.
      ContinueWithProfile(fits[0]);
      return;
    }
    // None: it never reached Chromium's list, so it is gone with nothing
    // bound to it. Ask again.
  }
  // Record the request before making it, so a run stopped before the
  // answer can tell its profile apart later.
  recorded.requested_name = planned.display_name;
  recorded.profiles_before.clear();
  for (const auto& [id, name] : host_.ArcMigrationProfiles()) {
    recorded.profiles_before.insert(id);
  }
  LOG(INFO) << "[ArcMigration] " << planned.source_directory
            << ": requesting a profile (" << recorded.profiles_before.size()
            << " known)";
  SaveJournalThen([this, name = planned.display_name] {
    stage_ = Stage::kAwaitingProfile;
    host_.ArcMigrationRequestProfile(name);
  });
}

bool PhiArcMigration::ClaimedByAnother(
    const PhiArcMigrationPlan::Profile& planned,
    const std::string& profile_id) const {
  for (const auto& [dir, other] : journal_.profiles) {
    if (dir != planned.source_directory && other.target == profile_id) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> PhiArcMigration::RequestedProfileCandidates(
    const PhiArcMigrationPlan::Profile& planned,
    const PhiArcJournalProfile& recorded,
    int* unsaved) {
  // Its Spaces can only be ones this migration derives for it.
  std::set<std::string> arc_spaces;
  for (const PhiArcSpace& space : planned.spaces) {
    arc_spaces.insert(space.id);
  }
  for (const auto& [id, space] : recorded.spaces) {
    arc_spaces.insert(id);
  }
  std::vector<std::string> fits;
  for (const auto& [id, name] : host_.ArcMigrationProfiles()) {
    if (name != recorded.requested_name ||
        recorded.profiles_before.count(id) > 0 ||
        lost_ids_.count(id) > 0 || ClaimedByAnother(planned, id)) {
      continue;
    }
    bool ours = true;
    for (const std::string& space_id : host_.ArcMigrationSpacesOf(id)) {
      bool derived = false;
      for (const std::string& arc_id : arc_spaces) {
        derived = derived ||
                  space_id == PhiArcTargetGuid(PhiArcSpaceScope(id), arc_id);
      }
      ours = ours && derived;
    }
    if (!ours) {
      continue;
    }
    if (host_.ArcMigrationProfilePersisted(id)) {
      fits.push_back(id);
    } else {
      ++*unsaved;
    }
  }
  return fits;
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
  LOG(INFO) << "[ArcMigration] " << planned.source_directory
            << ": profile created " << profile_id;
  if (lost_ids_.count(profile_id) > 0 ||
      ClaimedByAnother(planned, profile_id)) {
    // Chromium gave back the id of a profile it lost: that profile's Spaces
    // now show in this one. Nothing more is written to it.
    LOG(WARNING) << "[ArcMigration] " << profile_id << " is a reused id";
    current_.unresolved = true;
    ++report_.problems;
    FinishProfile();
    return;
  }
  // Nothing bound to it until Chromium has it on disk: closed before that,
  // the profile is lost and its id handed to the next one created.
  stage_ = Stage::kAwaitingPersist;
  persist_id_ = profile_id;
  host_.ArcMigrationAwaitPersisted(profile_id);
}

void PhiArcMigration::OnProfilePersisted(const std::string& profile_id,
                                         bool persisted) {
  if (stage_ != Stage::kAwaitingPersist || profile_id != persist_id_) {
    return;
  }
  persist_id_.clear();
  stage_ = Stage::kAwaitingProfile;
  if (!persisted) {
    // The journal keeps the request: a later run takes this profile once
    // Chromium has it, or asks again.
    current_.unresolved = true;
    ++report_.problems;
    FinishProfile();
    return;
  }
  ++report_.profiles_created;
  Recorded(plan_.profiles[next_ - 1]).target = profile_id;
  ContinueWithProfile(profile_id);
}

void PhiArcMigration::ContinueWithProfile(const std::string& profile_id) {
  current_.profile_id = profile_id;
  stage_ = Stage::kWorking;
  // Recorded before anything lands in it. Also the run's check that it is
  // still on its account: the host refuses the save once it is not.
  SaveJournalThen([this] { LandProfile(); });
}

void PhiArcMigration::LandProfile() {
  const std::vector<std::string> spaces =
      LandSpaces(plan_.profiles[next_ - 1], &current_);
  if (report_.journal_failed) {
    FinishProfile();
    return;
  }
  LandPins(spaces, [this] { StartData(); });
}

void PhiArcMigration::StartData() {
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_ - 1];
  const PhiArcJournalProfile& recorded = Recorded(planned);
  // Done, and its history known to be on disk: nothing to do. Done with the
  // history not yet known on disk (PHI-2465): the window opens so the
  // profile's history can be looked at.
  if (report_.journal_failed ||
      (recorded.data == PhiArcJournalProfile::Data::kDone &&
       recorded.history_at <= 0)) {
    FinishProfile();
    return;
  }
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
  progress.profile_name = current_.display_name;
  progress.index = static_cast<int>(next_);
  progress.count = static_cast<int>(plan_.profiles.size());
  host_.ArcMigrationProgress(progress);
  stage_ = Stage::kAwaitingWindow;
  host_.ArcMigrationOpenWindow(current_.profile_id, data_space_);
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
  const PhiArcJournalProfile& recorded = Recorded(plan_.profiles[next_ - 1]);
  if (recorded.data == PhiArcJournalProfile::Data::kNone) {
    RequestData(/*with_history=*/true, /*with_rest=*/true);
    return;
  }
  // An earlier run asked for the import and never saw it end (Phi closed or
  // died meanwhile), or saw it end without the history being known on disk
  // yet. Imported again, history would count every visit twice; not
  // imported, the profile may have none at all (PHI-2465): the profile's
  // own history decides. Visits older than the request can only be Arc's,
  // the profile being one this migration made.
  stage_ = Stage::kAwaitingProbe;
  host_.ArcMigrationProbeHistory(
      current_.profile_id,
      recorded.history_at > 0 ? recorded.history_at : PhiArcNowSeconds());
}

void PhiArcMigration::OnHistoryProbed(HistoryProbe probe) {
  if (stage_ != Stage::kAwaitingProbe) {
    return;
  }
  stage_ = Stage::kWorking;
  PhiArcJournalProfile& recorded = Recorded(plan_.profiles[next_ - 1]);
  LOG(INFO) << "[ArcMigration] history probe: "
            << (probe == HistoryProbe::kFound   ? "found"
                : probe == HistoryProbe::kEmpty ? "empty"
                                                : "unknown");
  if (probe == HistoryProbe::kFound) {
    recorded.history_at = 0;  // On disk: a later run need not look again.
  }
  if (recorded.data == PhiArcJournalProfile::Data::kDone) {
    if (probe == HistoryProbe::kEmpty) {
      LOG(INFO) << "[ArcMigration] the imported history never reached disk: "
                   "importing it again";
      RequestData(/*with_history=*/true, /*with_rest=*/false);
      return;
    }
    if (probe == HistoryProbe::kFound) {
      SaveJournal();
    }
    host_.ArcMigrationSettleWindow(data_window_);
    data_window_ = 0;
    FinishProfile();
    return;
  }
  // kRequested: cookies and extensions land on what is there, so they are
  // asked again; history only when the profile has none from Arc. Unknown
  // keeps the old rule: never risk a second copy.
  const bool with_history = probe == HistoryProbe::kEmpty;
  if (!with_history) {
    LOG(INFO) << "[ArcMigration] resuming a data import: history skipped";
  }
  RequestData(with_history, /*with_rest=*/true);
}

void PhiArcMigration::RequestData(bool with_history, bool with_rest) {
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_ - 1];
  PhiArcJournalProfile& recorded = Recorded(planned);
  data_before_ = recorded.data;
  history_at_before_ = recorded.history_at;
  recorded.data = PhiArcJournalProfile::Data::kRequested;
  if (with_history) {
    recorded.history_at = PhiArcNowSeconds();
  }
  history_done_at_.erase(planned.source_directory);
  stage_ = Stage::kWorking;
  SaveJournalThen([this, with_history, with_rest,
                   source = planned.source_directory] {
    stage_ = Stage::kAwaitingImport;
    host_.ArcMigrationImportData(data_window_, current_.profile_id,
                                 data_space_, source, with_history,
                                 with_rest);
  });
}

void PhiArcMigration::OnDataImported(bool success,
                                     bool started,
                                     bool cookies_skipped) {
  if (stage_ != Stage::kAwaitingImport) {
    return;
  }
  current_.data = success ? DataOutcome::kImported : DataOutcome::kFailed;
  if (cookies_skipped) {
    current_.cookies_skipped = true;
    ++report_.problems;
  }
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_ - 1];
  if (!success) {
    ++report_.problems;
    if (!started) {
      // Nothing was imported: back to what the journal said before.
      Recorded(planned).data = data_before_;
      Recorded(planned).history_at = history_at_before_;
      SaveJournal();
    }
  } else {
    // The importer's own end: cookies and extension installs may still be
    // finishing in the window, which stays open. Its history reaches disk
    // within Chromium's commit interval; `history_at` stays until then.
    Recorded(planned).data = PhiArcJournalProfile::Data::kDone;
    if (Recorded(planned).history_at > 0) {
      history_done_at_[planned.source_directory] = PhiArcNowSeconds();
    }
    SaveJournal();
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

std::vector<std::string> PhiArcMigration::LandSpaces(
    const PhiArcMigrationPlan::Profile& planned,
    ProfileOutcome* outcome) {
  PhiTabStore& store = host_.ArcMigrationTabStore();
  const std::string& profile_id = outcome->profile_id;
  std::vector<std::string> landed_spaces;
  for (const PhiArcSpace& space : planned.spaces) {
    SpaceOutcome s;
    s.title = space.title;
    s.source_id = space.id;
    s.bookmarks_in_source = PhiCountImportBookmarks(space.root);
    PhiArcJournalSpace& recorded = Recorded(planned).spaces[space.id];
    const std::string id =
        PhiArcTargetGuid(PhiArcSpaceScope(profile_id), space.id);
    if (host_.ArcMigrationHasSpace(id, profile_id)) {
      ++report_.spaces_reused;
    } else if (recorded.target == id) {
      // Made by an earlier run, removed since.
      s.removed_since = true;
      ++report_.removed_since;
      outcome->spaces.push_back(std::move(s));
      continue;
    } else if (host_.ArcMigrationCreateSpace(
                   id, space.title, profile_id, PhiArcSpaceIconStorage(space),
                   PhiArcSpaceThemeId(space))) {
      ++report_.spaces_created;
    } else {
      LOG(WARNING) << "[ArcMigration] a Space was not created";
      ++report_.problems;
      outcome->spaces.push_back(std::move(s));
      continue;
    }
    s.space_id = id;
    recorded.target = id;
    if (!SaveJournal()) {
      outcome->spaces.push_back(std::move(s));
      return landed_spaces;
    }
    if (report_.first_space_id.empty()) {
      report_.first_space_id = id;
      report_.first_space_title = s.title;
    }
    std::set<std::string> now_landed;
    const PhiArcLandCounts counts = PhiLandArcSpaceOnce(
        store, profile_id, id, space, recorded.landed, &now_landed);
    s.bookmarks_saved = counts.added;
    s.bookmarks_failed = counts.failed;
    report_.already_present += counts.present;
    report_.removed_since += counts.removed;
    if (counts.failed > 0) {
      ++report_.problems;
    }
    recorded.landed.insert(now_landed.begin(), now_landed.end());
    outcome->spaces.push_back(std::move(s));
    if (!SaveJournal()) {
      return landed_spaces;
    }
    landed_spaces.push_back(id);
  }
  return landed_spaces;
}

void PhiArcMigration::LandPins(const std::vector<std::string>& spaces,
                               std::function<void()> next) {
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_ - 1];
  ProfileOutcome* outcome = &current_;
  if (planned.favorites.empty()) {
    next();
    return;
  }
  if (spaces.empty()) {
    // Its pins have no Space to go through. Not a problem when the user
    // removed every one of its Spaces since an earlier run.
    const bool all_removed = std::all_of(
        outcome->spaces.begin(), outcome->spaces.end(),
        [](const SpaceOutcome& s) { return s.removed_since; });
    if (outcome->spaces.empty() || !all_removed) {
      ++report_.problems;
    }
    next();
    return;
  }
  PhiArcJournalProfile& recorded = Recorded(planned);
  const std::string scope_name = PhiPinScopeName(pin_scope_);
  if (!recorded.pin_scope.empty() && recorded.pin_scope != scope_name) {
    report_.pin_scope_changed = true;
    next();
    return;
  }
  // Recorded before the first pin is written: the pins' ids depend on the
  // scope, and a run stopped mid-way must not resume under another one.
  if (recorded.pin_scope.empty()) {
    recorded.pin_scope = scope_name;
    SaveJournalThen([this, spaces, next = std::move(next)] {
      WritePins(spaces);
      next();
    });
    return;
  }
  WritePins(spaces);
  next();
}

void PhiArcMigration::WritePins(const std::vector<std::string>& spaces) {
  const PhiArcMigrationPlan::Profile& planned = plan_.profiles[next_ - 1];
  ProfileOutcome* outcome = &current_;
  PhiArcJournalProfile& recorded = Recorded(planned);
  // Per-Space scope: each Space gets the profile's Favorites. Profile or
  // app scope: one collection, written through the first Space.
  std::vector<std::string> targets = spaces;
  if (pin_scope_ != PhiPinScope::kSpace) {
    targets.resize(1);
  }
  outcome->pins_in_source =
      static_cast<int>(planned.favorites.size() * targets.size());
  PhiTabStore& store = host_.ArcMigrationTabStore();
  const std::string& profile_id = outcome->profile_id;
  for (const std::string& target : targets) {
    const std::string key = PhiArcPinScope(
        pin_scope_, profile_id, target, planned.source_directory, false);
    const std::string key_b = PhiArcPinScope(
        pin_scope_, profile_id, target, planned.source_directory, true);
    std::set<std::string>& landed = recorded.pins[key];
    int failed = 0;
    for (const PhiImportBookmark& pin : planned.favorites) {
      const bool tracked = !pin.source_id.empty();
      const std::string guid =
          tracked ? PhiArcTargetGuid(key, pin.source_id) : std::string();
      const std::string guid_b =
          tracked ? PhiArcTargetGuid(key_b, pin.source_id) : std::string();
      const bool was_landed = tracked && landed.count(pin.source_id) > 0;
      std::string written = guid;
      bool resumed = false;
      if (tracked && store.Contains(guid)) {
        ++report_.already_present;
        if (was_landed) {
          continue;  // As the user left it.
        }
        // Written by a run that stopped before recording it: finish it.
        resumed = true;
      } else if (was_landed) {
        ++report_.removed_since;
        continue;
      } else {
        written = store.AddPinned(profile_id, target,
                                  pin.title.empty() ? pin.url : pin.title,
                                  pin.url, std::string(), 0, 0, guid);
        if (written.empty()) {
          ++failed;
          continue;
        }
        ++outcome->pins_added;
      }
      if (!(resumed ? FinishSplit(store, written, pin, guid_b)
                    : ApplySplit(store, written, pin, guid_b))) {
        ++failed;  // Unrecorded: the next run finishes the pair.
        continue;
      }
      if (tracked) {
        landed.insert(pin.source_id);
      }
    }
    outcome->pins_failed += failed;
    if (failed > 0) {
      ++report_.problems;
    }
    if (!SaveJournal()) {
      return;
    }
  }
}

void PhiArcMigration::Finish() {
  if (journal_saved_ < journal_posted_) {
    stage_ = Stage::kAwaitingJournal;
    after_journal_ = [this] { Finish(); };
    journal_failed_ = after_journal_;
    return;
  }
  ReportFinished();
}

void PhiArcMigration::ReportFinished() {
  std::ostringstream summary;
  summary << "[ArcMigration] done: " << report_.profiles_created
          << " profile(s), " << report_.spaces_created << " Space(s), "
          << report_.already_present << " already there, "
          << report_.problems << " problem(s)";
  if (report_.problems == 0) {
    LOG(INFO) << summary.str();
  } else {
    // What needs the user's attention, at WARNING so the log a feedback
    // report carries holds it at the default level (PHI-2466). Profiles go
    // by their place in the run, not their names.
    LOG(WARNING) << summary.str()
                 << (report_.favorites_left_behind > 0
                         ? ", Favorites left behind: " +
                               std::to_string(report_.favorites_left_behind)
                         : std::string())
                 << (report_.journal_failed ? ", journal not written" : "")
                 << (report_.pin_scope_changed ? ", pin scope changed" : "");
    for (size_t i = 0; i < report_.profiles.size(); ++i) {
      const ProfileOutcome& p = report_.profiles[i];
      int bookmarks_failed = 0;
      for (const SpaceOutcome& space : p.spaces) {
        bookmarks_failed += space.bookmarks_failed;
      }
      const char* data = p.data == DataOutcome::kImported ? "imported"
                         : p.data == DataOutcome::kFailed ? "FAILED"
                                                          : "not attempted";
      // "Not attempted" alone is no problem: a rerun that made no new
      // Space opens no window for the browser data.
      const bool troubled = p.data == DataOutcome::kFailed ||
                            p.cookies_skipped || p.unresolved || p.lost ||
                            p.reassigned || p.pins_failed > 0 ||
                            bookmarks_failed > 0;
      if (!troubled) {
        continue;
      }
      LOG(WARNING) << "[ArcMigration] profile " << (i + 1) << "/"
                   << report_.profiles.size() << ": browser data " << data
                   << (p.cookies_skipped ? ", cookies skipped (Arc running)"
                                         : "")
                   << (p.unresolved ? ", unresolved" : "")
                   << (p.lost ? ", lost" : "")
                   << (p.reassigned ? ", reassigned" : "")
                   << ", " << p.spaces.size() << " Space(s), "
                   << bookmarks_failed << " bookmark(s) and " << p.pins_failed
                   << " pin(s) not written";
    }
  }
  stage_ = Stage::kIdle;
  plan_ = PhiArcMigrationPlan();
  journal_ = PhiArcJournal();
  for (const auto& [dir, at] : history_done_at_) {
    report_.history_unsettled.push_back(dir);
  }
  history_done_at_.clear();
  Report report = std::move(report_);
  report_ = Report();
  host_.ArcMigrationFinished(std::move(report));
}

namespace {

void LandOnce(PhiTabStore& store,
              const std::string& profile_id,
              const std::string& space_id,
              const std::string& parent,
              const PhiImportBookmark& node,
              const std::set<std::string>& landed,
              std::set<std::string>* now_landed,
              PhiArcLandCounts* counts) {
  if (!node.folder && node.url.empty()) {
    return;
  }
  // Every Arc item has an id; without one (never seen) the row gets a
  // fresh guid and is not tracked.
  const std::string guid =
      node.source_id.empty()
          ? std::string()
          : PhiArcTargetGuid(PhiArcBookmarkScope(space_id), node.source_id);
  const bool was_landed = landed.count(node.source_id) > 0;
  // A folder counts as one item when it holds no bookmark.
  const int weight =
      node.folder ? std::max(1, PhiCountImportBookmarks(node)) : 1;
  if (!guid.empty() && store.Contains(guid)) {
    if (!node.folder) {
      ++counts->present;
    }
    if (!was_landed && !FinishSplit(store, guid, node, std::string())) {
      // Written by a run that stopped before recording it, and its second
      // page still can't be set: left unrecorded, to be finished next time.
      ++counts->failed;
      return;
    }
  } else if (was_landed) {
    counts->removed += weight;
    return;  // With all it held.
  } else {
    const std::string written = store.AddBookmark(
        profile_id, space_id, parent,
        node.title.empty() ? (node.folder ? "Untitled" : node.url)
                           : node.title,
        node.folder ? std::string() : node.url, node.folder, std::string(), 0,
        0, store::Source::kArc, guid);
    if (written.empty()) {
      counts->failed += weight;
      return;
    }
    if (!ApplySplit(store, written, node, std::string())) {
      ++counts->failed;  // Unrecorded: the next run finishes the pair.
      return;
    }
    if (!node.folder || node.children.empty()) {
      ++counts->added;
    }
    if (guid.empty()) {
      for (const PhiImportBookmark& child : node.children) {
        LandOnce(store, profile_id, space_id, written, child, landed,
                 now_landed, counts);
      }
      return;
    }
  }
  now_landed->insert(node.source_id);
  for (const PhiImportBookmark& child : node.children) {
    LandOnce(store, profile_id, space_id, guid, child, landed, now_landed,
             counts);
  }
}

}  // namespace

PhiArcLandCounts PhiLandArcSpaceOnce(PhiTabStore& store,
                                     const std::string& profile_id,
                                     const std::string& space_id,
                                     const PhiArcSpace& space,
                                     const std::set<std::string>& landed,
                                     std::set<std::string>* newly_landed) {
  PhiArcLandCounts counts;
  for (const PhiImportBookmark& child : space.root.children) {
    LandOnce(store, profile_id, space_id, std::string(), child, landed,
             newly_landed, &counts);
  }
  return counts;
}

}  // namespace phi_client
