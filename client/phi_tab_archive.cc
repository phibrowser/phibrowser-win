// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_tab_archive.h"
#include "client/phi_tab_archive_close_policy.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
#include "client/phi_app_model.h"
#include "client/phi_coordinator.h"
#include "client/phi_i18n.h"
#include "client/phi_kiosk_window.h"
#include "client/phi_shell_window.h"
#include "client/phi_sidebar_model.h"
#include "client/phi_toast.h"
#include "client/phi_util.h"

namespace phi_client {

namespace {

PhiTabArchive* g_instance = nullptr;

const wchar_t kWindowClass[] = L"PhiTabArchiveScheduler";
constexpr UINT_PTR kCheckTimer = 1;     // The repeating scan.
constexpr UINT_PTR kDebounceTimer = 2;  // Start, wake, preference changes.
constexpr UINT_PTR kPollTimer = 3;      // Closes and restores in flight.
constexpr UINT kCheckIntervalMs = 5 * 60 * 1000;
constexpr UINT kDebounceMs = 30 * 1000;
constexpr UINT kPollMs = 100;
// A close still in flight after this keeps what survived (Chromium's
// beforeunload prompt holds the tab).
constexpr int64_t kCloseTimeoutMs = 15 * 1000;
// Activity older than the longest threshold plus a day decides nothing.
constexpr int64_t kActivityRetentionMs =
    (43200LL * 60 + 24 * 3600) * 1000;
constexpr int kRestoreAttempts = 60;  // x kPollMs: the Space's window.

}  // namespace

// One archive unit of a scan: a lone tab or a split's panes.
struct PhiTabArchive::Unit {
  BrowserId browser;
  std::string profile_id;
  std::string space_id;
  std::string space_name;
  bool kiosk = false;
  std::vector<phi_framework::TabSnapshot> members;
  const phi_framework::SplitSnapshot* split = nullptr;
  bool archivable = true;  // Every member eligible.
};

// A pending record whose tabs are closing.
struct PhiTabArchive::PendingClose {
  explicit PendingClose(uint64_t generation) : settlement(generation) {}
  PhiTabArchiveRecord record;
  BrowserId browser;
  std::vector<int> tab_ids;
  int64_t started_ms = 0;
  bool discard = false;  // Denylisted tabs: no record.
  bool rescan = false;
  PhiTabArchiveClosePolicy settlement;
};

PhiTabArchive::PhiTabArchive(PhiCoordinator& coordinator)
    : coordinator_(coordinator) {
  g_instance = this;
}

PhiTabArchive::~PhiTabArchive() {
  lifetime_.reset();
  Stop();
  if (window_) {
    ::DestroyWindow(window_);
  }
  if (g_instance == this) {
    g_instance = nullptr;
  }
}

// static
PhiTabArchive* PhiTabArchive::Instance() {
  return g_instance;
}

int64_t PhiTabArchive::Now() const {
  return PhiNowUnixMs() + skew_ms_;
}

void PhiTabArchive::OpenAccount(const std::wstring& local_db_dir) {
  account_store_expected_ = !local_db_dir.empty();
  store_.Open(base::WideToUTF8(local_db_dir));
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  witness_directory_=store_.is_open()?local_db_dir:std::wstring();
#endif
  activity_.clear();
  dirty_activity_.clear();
  kiosk_activity_.clear();
  std::weak_ptr<int> alive = lifetime_;
  Notify();
  if (!alive.expired() && started_) {
    ScheduleCheck(kDebounceMs);
  }
}

void PhiTabArchive::EnsureWindow() {
  if (window_) {
    return;
  }
  WNDCLASSEXW wc = {sizeof(wc)};
  wc.lpfnWndProc = &PhiTabArchive::WndProc;
  wc.hInstance = ::GetModuleHandleW(nullptr);
  wc.lpszClassName = kWindowClass;
  ::RegisterClassExW(&wc);
  window_ = ::CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0,
                              HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  if (window_) {
    ::SetWindowLongPtrW(window_, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(this));
  }
}

// static
LRESULT CALLBACK PhiTabArchive::WndProc(HWND hwnd,
                                        UINT msg,
                                        WPARAM wp,
                                        LPARAM lp) {
  if (msg == WM_TIMER) {
    if (auto* self = reinterpret_cast<PhiTabArchive*>(
            ::GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
      self->OnTimer(static_cast<UINT_PTR>(wp));
      return 0;
    }
  }
  if (msg == WM_POWERBROADCAST && wp == PBT_APMRESUMEAUTOMATIC) {
    if (auto* self = reinterpret_cast<PhiTabArchive*>(
            ::GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
      self->ScheduleCheck(kDebounceMs);  // The Mac's didWake.
    }
  }
  return ::DefWindowProcW(hwnd, msg, wp, lp);
}

void PhiTabArchive::Start() {
  if (started_) {
    return;
  }
  EnsureWindow();
  started_ = true;
  ResetCheckInterval();
  ScheduleCheck(kDebounceMs);
}

void PhiTabArchive::Stop() {
  started_ = false;
  if (window_) {
    ::KillTimer(window_, kCheckTimer);
    ::KillTimer(window_, kDebounceTimer);
  }
  check_interval_ms_ = 0;
}

void PhiTabArchive::RetireAccount() {
  admission_.Retire();
  Stop();  // Keep polling previously issued work against its original store.
}

bool PhiTabArchive::FlushActivity() {
  if (dirty_activity_.empty()) return true;
  if (!store_.is_open() || activity_generation_ != store_.generation())
    return false;
  std::map<std::string, std::pair<std::string, int64_t>> updates;
  for (const auto& key : dirty_activity_) {
    auto entry = activity_.find(key);
    if (entry == activity_.end()) return false;
    updates.emplace(*entry);
  }
  if (!store_.SaveActivity(updates)) return false;
  dirty_activity_.clear();
  return true;
}

bool PhiTabArchive::ResumeAccount(const PhiArchiveAdmission::Guard& guard) {
  if (!store_.is_open() || !admission_.Activate(guard)) return false;
  Start();
  return true;
}

PhiArchiveAdmission::Guard PhiTabArchive::BeginAccountHandoff(bool retired) {
  auto guard = admission_.BeginHandoff(retired);
  if (!guard || checking_ || *finishing_restore_ || *polling_closes_ ||
      !pending_closes_.empty() || !pending_restores_.empty() ||
      !pending_tabs_.empty() || !FlushActivity()) return {};
  if (!store_.is_open()) return account_store_expected_ ? nullptr : guard;
  bool held = false;
  if (!store_.HasUnresolvedRestore(&held) || held) return {};
  return guard;
}

void PhiTabArchive::ResetCheckInterval() {
  if (!started_ || !window_) {
    return;
  }
  // The shortest interval in use, capped at the 5-minute check.
  int64_t shortest = kCheckIntervalMs;
  for (const auto& [profile, preference] : store_.Preferences()) {
    if (preference.idle_minutes != 0) {
      shortest = std::min(shortest, preference.IntervalMs());
    }
  }
  if (const int kiosk = KioskMinutes()) {
    shortest = std::min<int64_t>(
        shortest, kiosk < 0 ? -kiosk * 1000LL : kiosk * 60000LL);
  }
  const UINT interval = static_cast<UINT>(std::max<int64_t>(1000, shortest));
  if (interval != check_interval_ms_) {
    check_interval_ms_ = interval;
    ::SetTimer(window_, kCheckTimer, interval, nullptr);
  }
}

void PhiTabArchive::ScheduleCheck(UINT delay_ms) {
  if (!started_ || !window_) {
    return;
  }
  ::SetTimer(window_, kDebounceTimer, std::max<UINT>(1, delay_ms), nullptr);
}

void PhiTabArchive::OnTimer(UINT_PTR id) {
  if (id == kDebounceTimer) {
    ::KillTimer(window_, kDebounceTimer);
    CheckNow();
  } else if (id == kCheckTimer) {
    CheckNow();
  } else if (id == kPollTimer) {
    std::weak_ptr<int> alive = lifetime_;
    PollPending();
    if (alive.expired()) return;
    FinishRestore();
    if (alive.expired()) return;
    if (pending_closes_.empty() && pending_restores_.empty()) {
      ::KillTimer(window_, kPollTimer);
    }
  }
}

int PhiTabArchive::IdleMinutes(const std::string& profile_id) const {
  const auto all = store_.Preferences();
  const auto it = all.find(profile_id);
  return it == all.end() ? 0 : it->second.idle_minutes;
}

void PhiTabArchive::SetIdleMinutes(const std::string& profile_id,
                                   int minutes) {
  if (!admission_.accepting()) return;
  const int before = IdleMinutes(profile_id);
  if (!store_.SetPreference(profile_id, minutes, PhiNowUnixMs())) {
    return;
  }
  ResetCheckInterval();
  // A shorter interval than the check gets a scan at once (the Mac's
  // tabArchivePreferenceChanged).
  const bool shorter = minutes != 0 && (minutes < 0 || minutes * 60000LL <
                                                          kCheckIntervalMs);
  if (before != minutes) {
    ScheduleCheck(shorter ? 1 : kDebounceMs);
  }
}

int PhiTabArchive::KioskMinutes() const {
  return coordinator_.preferences().KioskAutoArchiveInterval();
}

void PhiTabArchive::SetKioskMinutes(int minutes) {
  if (!admission_.accepting()) return;
  coordinator_.preferences().SetKioskAutoArchiveInterval(minutes,
                                                         PhiNowUnixMs());
  ResetCheckInterval();
  ScheduleCheck(minutes != 0 && (minutes < 0 || minutes * 60000LL <
                                                    kCheckIntervalMs)
                    ? 1
                    : kDebounceMs);
}

std::vector<PhiTabArchiveRecord> PhiTabArchive::List(
    const std::string& profile_id) const {
  return store_.List(profile_id, /*include_pending=*/false);
}

bool PhiTabArchive::Delete(const std::vector<std::string>& ids) {
  if (!admission_.accepting()) return false;
  const bool ok = store_.Remove(ids);
  Notify();
  return ok;
}

std::vector<std::string> PhiTabArchive::SaveClosed(
    std::vector<PhiTabArchiveRecord> drafts) {
  if (!admission_.accepting()) return {};
  if (drafts.empty() || !store_.is_open()) {
    return {};
  }
  std::vector<std::string> ids =
      PhiTabArchiveSaveClosed(store_, std::move(drafts), PhiNowUnixMs(), [] {
        return base::Uuid::GenerateRandomV4().AsLowercaseString();
      });
  if (!ids.empty()) {
    Notify();
  }
  return ids;
}

void PhiTabArchive::RemoveProfile(const std::string& profile_id) {
  if (!admission_.accepting()) return;
  store_.RemoveProfile(profile_id);
  Notify();
}

std::vector<std::pair<std::string, std::string>> PhiTabArchive::SpacesOf(
    const std::string& profile_id) const {
  std::vector<std::pair<std::string, std::string>> out;
  for (const model::Space& space : coordinator_.space_manager().spaces()) {
    if (space.profile_id == profile_id &&
        !model::IsIncognitoSpaceId(space.id) && !PhiIsAgentSpaceId(space.id)) {
      out.emplace_back(space.id, space.name);
    }
  }
  return out;
}

bool PhiTabArchive::SpaceExists(const std::string& space_id,
                                const std::string& profile_id) const {
  for (const auto& [id, name] : SpacesOf(profile_id)) {
    if (id == space_id) {
      return true;
    }
  }
  return false;
}

int PhiTabArchive::AddObserver(std::function<void()> observer) {
  const int token = next_observer_++;
  observers_[token] = std::move(observer);
  return token;
}

void PhiTabArchive::RemoveObserver(int token) {
  observers_.erase(token);
}

void PhiTabArchive::Notify() {
  auto callback = admission_.Observe();
  const auto observers = observers_;
  std::weak_ptr<int> alive = lifetime_;
  for (const auto& [token, observer] : observers) {
    if (observers_.count(token)) {
      observer();
      if (alive.expired()) return;
    }
  }
}

void PhiTabArchive::CheckNow(int64_t skew_ms) {
  if (!admission_.accepting()) return;
  phi_framework::PhiFramework* framework = coordinator_.framework();
  if (checking_ || !framework || !store_.is_open()) {
    return;
  }
  checking_ = true;
  skew_ms_ = std::max<int64_t>(0, skew_ms);
  const int64_t now = Now();
  const int64_t real_now = PhiNowUnixMs();
  last_scan_ = ScanReport();
  last_scan_.at_ms = real_now;
  const std::map<std::string, PhiTabArchivePreference> preferences =
      store_.Preferences();
  ResetCheckInterval();
  const int kiosk_minutes = KioskMinutes();
  PhiTabArchivePreference kiosk_preference;
  kiosk_preference.idle_minutes = kiosk_minutes;
  kiosk_preference.enabled_at_ms =
      coordinator_.preferences().KioskAutoArchiveEnabledAt();
  PhiWindowModel& model = coordinator_.window_model();

  // Chromium's idle time and capture state per window, read once.
  struct TabState {
    int64_t elapsed_ms = -1;
    bool protected_state = false;
  };
  std::map<int64_t, std::map<int, TabState>> states;
  const auto state_of = [&](BrowserId browser, int tab_id) -> TabState {
    auto it = states.find(browser.value);
    if (it == states.end()) {
      std::map<int, TabState> rows;
      const char* json = framework->TabArchiveStateJson(browser.value);
      std::optional<base::Value> parsed =
          json ? base::JSONReader::Read(json, base::JSON_PARSE_RFC)
               : std::nullopt;
      if (parsed && parsed->is_list()) {
        for (const base::Value& value : parsed->GetList()) {
          if (!value.is_dict()) {
            continue;
          }
          const base::DictValue& row = value.GetDict();
          TabState state;
          state.elapsed_ms = static_cast<int64_t>(
              row.FindDouble("lastActiveElapsedMs").value_or(-1));
          state.protected_state = row.FindBool("audible").value_or(false) ||
                                  row.FindBool("capturing").value_or(false) ||
                                  row.FindBool("sharing").value_or(false) ||
                                  row.FindBool("fullscreen").value_or(false);
          rows[row.FindInt("id").value_or(0)] = state;
        }
      }
      it = states.emplace(browser.value, std::move(rows)).first;
    }
    const auto found = it->second.find(tab_id);
    return found == it->second.end() ? TabState() : found->second;
  };
  const auto agent_driven = [&](int tab_id) {
    return coordinator_.agent_manager().drives().IsMasked(tab_id);
  };
  // Pinned and bookmark tabs: a stored row's binding tag (TagFor), or a
  // cell of the window's sidebar tree (the agent inventory's "kind").
  const auto bound = [&](BrowserId browser,
                         const phi_framework::TabSnapshot& tab) {
    if (!tab.tag.empty()) {
      return true;
    }
    PhiShellWindow* window =
        coordinator_.registry().ControllerForBrowser(browser);
    return window &&
           std::string(window->PeekOpenerKind(tab.id.value)) != "normal";
  };
  const auto eligible_url = [](const std::string& url) {
    return PhiTabArchiveIsArchivableUrl(url) ||
           PhiTabArchiveClosesWithoutArchive(url);
  };

  // --- Collect units from every live user Space window ---
  std::vector<Unit> units;
  for (const model::Space& space : coordinator_.space_manager().spaces()) {
    const auto pref = preferences.find(space.profile_id);
    if (pref == preferences.end() || pref->second.idle_minutes == 0 ||
        model::IsIncognitoSpaceId(space.id) || PhiIsAgentSpaceId(space.id)) {
      continue;
    }
    const BrowserId browser = coordinator_.BrowserForSpace(space.id);
    const phi_framework::WindowSnapshot* window =
        browser.valid() ? model.Get(browser) : nullptr;
    if (!window || window->incognito) {
      continue;
    }
    std::set<int> visited;
    for (const phi_framework::TabSnapshot& tab : window->tabs) {
      if (visited.count(tab.id.value)) {
        continue;
      }
      Unit unit;
      unit.browser = browser;
      unit.profile_id = space.profile_id;
      unit.space_id = space.id;
      unit.space_name = space.name;
      if (!tab.split_id.empty()) {
        for (const phi_framework::SplitSnapshot& split : window->splits) {
          if (split.id != tab.split_id) {
            continue;
          }
          unit.split = &split;
          for (const phi_framework::TabId& id : split.tabs) {
            visited.insert(id.value);
            for (const phi_framework::TabSnapshot& member : window->tabs) {
              if (member.id == id) {
                unit.members.push_back(member);
              }
            }
          }
        }
      }
      if (unit.members.empty()) {
        visited.insert(tab.id.value);
        unit.members.push_back(tab);
      }
      // Splits wider than two are never archived (the Mac's rule).
      unit.archivable = unit.members.size() <= 2 &&
                        (!unit.split || unit.split->tabs.size() ==
                                            unit.members.size());
      for (const phi_framework::TabSnapshot& member : unit.members) {
        if (bound(browser, member) || !eligible_url(member.url) ||
            member.surface != phi_framework::TabSurface::kContent) {
          unit.archivable = false;
        }
      }
      ++last_scan_.considered;
      units.push_back(std::move(unit));
    }
  }
  // Kiosk windows: one page each, the window is the unit.
  std::vector<Unit> kiosk_units;
  std::set<int64_t> live_kiosks;
  if (kiosk_minutes != 0) {
    for (PhiKioskWindow* kiosk : coordinator_.registry().Kiosks()) {
      const BrowserId browser(kiosk->window_id());
      live_kiosks.insert(browser.value);
      const phi_framework::WindowSnapshot* window = model.Get(browser);
      if (!window || window->incognito || window->tabs.size() != 1 ||
          !PhiTabArchiveIsArchivableUrl(window->tabs.front().url)) {
        continue;
      }
      Unit unit;
      unit.browser = browser;
      unit.profile_id = window->profile_id;
      unit.kiosk = true;
      // The Space the Kiosk's Open in Space would use: the URL rule's or
      // the Kiosk target, else the profile's first ordinary Space.
      const std::string target = coordinator_.KioskTargetSpaceId();
      for (const auto& [id, name] : SpacesOf(window->profile_id)) {
        if (unit.space_id.empty() || id == target) {
          unit.space_id = id;
          unit.space_name = name;
        }
      }
      if (unit.space_id.empty()) {
        continue;
      }
      unit.members.push_back(window->tabs.front());
      // In use while it is the foreground window.
      const bool in_use = ::GetForegroundWindow() == kiosk->hwnd();
      const TabState state = state_of(browser, window->tabs.front().id.value);
      int64_t last = kiosk_activity_.count(browser.value)
                         ? kiosk_activity_[browser.value]
                         : now;
      if (in_use || state.protected_state ||
          agent_driven(window->tabs.front().id.value)) {
        last = now;
      } else if (state.elapsed_ms >= 0) {
        last = std::max(last, now - (state.elapsed_ms + skew_ms_));
      }
      kiosk_activity_[browser.value] = std::min(real_now, std::min(now, last));
      ++last_scan_.considered;
      kiosk_units.push_back(std::move(unit));
    }
  }
  for (auto it = kiosk_activity_.begin(); it != kiosk_activity_.end();) {
    it = live_kiosks.count(it->first) ? std::next(it)
                                      : kiosk_activity_.erase(it);
  }

  // --- Activity: every unit's keys, before any candidate is chosen ---
  if (activity_generation_ != store_.generation()) {
    activity_.clear();
    dirty_activity_.clear();
    activity_generation_ = store_.generation();
  }
  std::set<std::string> missing;
  for (const Unit& unit : units) {
    for (const auto& member : unit.members) {
      const std::string key =
          PhiTabArchiveActivityKey(unit.profile_id, unit.space_id, member.url);
      if (!activity_.count(key)) {
        missing.insert(key);
      }
    }
  }
  for (const auto& [key, at] : store_.Activity(missing)) {
    // The owning profile is not part of the read; it is rewritten below.
    activity_[key] = {std::string(), at};
  }
  const auto protected_tab = [&](const Unit& unit,
                                 const phi_framework::TabSnapshot& tab) {
    return tab.active || tab.audible ||
           state_of(unit.browser, tab.id.value).protected_state ||
           agent_driven(tab.id.value) || pending_tabs_.count(tab.id.value);
  };
  for (const Unit& unit : units) {
    for (const auto& member : unit.members) {
      const std::string key =
          PhiTabArchiveActivityKey(unit.profile_id, unit.space_id, member.url);
      const auto known = activity_.find(key);
      // The first observation starts the grace period.
      const int64_t previous = known != activity_.end() ? known->second.second
                                                        : now;
      int64_t last_use = now;
      const TabState state = state_of(unit.browser, member.id.value);
      // Unknown Chromium timing is not evidence of idleness.
      if (!protected_tab(unit, member) && state.elapsed_ms >= 0) {
        last_use = std::max(previous, now - (state.elapsed_ms + skew_ms_));
      }
      const int64_t stored = std::min(real_now, std::min(now, last_use));
      if (known == activity_.end() || known->second.second != stored ||
          known->second.first.empty()) {
        activity_[key] = {unit.profile_id, stored};
        dirty_activity_.insert(key);
      }
    }
  }
  const auto last_active = [&](const Unit& unit) -> int64_t {
    if (unit.kiosk) {
      const auto it = kiosk_activity_.find(unit.browser.value);
      return it == kiosk_activity_.end() ? 0 : it->second;
    }
    int64_t latest = 0;
    for (const auto& member : unit.members) {
      const auto it = activity_.find(
          PhiTabArchiveActivityKey(unit.profile_id, unit.space_id, member.url));
      if (it == activity_.end()) {
        return 0;
      }
      latest = std::max(latest, it->second.second);
    }
    return latest;
  };

  // --- Choose and close ---
  std::map<std::string, int> archived_by_profile;
  const auto archive_unit = [&](const Unit& unit, int64_t latest) {
    PhiTabArchiveRecord record;
    record.id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    record.archived_at_ms = real_now;
    record.last_active_at_ms = latest;
    record.source_profile_id = unit.profile_id;
    record.source_space_id = unit.space_id;
    record.source_space_name = unit.space_name;
    record.from_kiosk = unit.kiosk;
    for (const auto& member : unit.members) {
      record.members.push_back({member.url, member.title});
    }
    if (unit.split && unit.members.size() > 1) {
      record.split_layout =
          unit.split->layout == phi_framework::SplitLayout::kHorizontal
              ? "horizontal"
              : "vertical";
      record.split_ratio = unit.split->ratio;
      if (unit.members.size() > 2) {
        record.split_fractions = unit.split->fractions;
      }
    }
    // A pending record is durably saved before the first close; a failed
    // write never authorizes one.
    record.pending = true;
    if (!store_.Save(record)) {
      return;
    }
    PendingClose close(store_.generation());
    close.record = std::move(record);
    close.browser = unit.browser;
    close.started_ms = real_now;
    for (const auto& member : unit.members) {
      close.tab_ids.push_back(member.id.value);
      pending_tabs_.insert(member.id.value);
      last_scan_.closed_urls.push_back(member.url);
    }
    if (unit.kiosk) {
      // A Kiosk holds one page: the window is the unit, and it closes whole
      // (silently: nothing hands the focus back to the opener).
      framework->CloseBrowserWindow(unit.browser.value);
    } else {
      for (int tab_id : close.tab_ids) {
        framework->CloseTabById(unit.browser.value, tab_id);
      }
    }
    archived_by_profile[unit.profile_id] +=
        static_cast<int>(close.tab_ids.size());
    last_scan_.archived += static_cast<int>(close.tab_ids.size());
    pending_closes_.push_back(std::move(close));
  };
  for (const Unit& unit : units) {
    if (!unit.archivable) {
      continue;
    }
    bool guarded = false;
    for (const auto& member : unit.members) {
      guarded = guarded || protected_tab(unit, member);
    }
    const auto pref = preferences.find(unit.profile_id);
    const int64_t latest = last_active(unit);
    if (guarded || latest == 0 || pref == preferences.end() ||
        !pref->second.IsDue(latest, now)) {
      continue;
    }
    std::vector<int> discarded;
    for (const auto& member : unit.members) {
      if (PhiTabArchiveClosesWithoutArchive(member.url)) {
        discarded.push_back(member.id.value);
      }
    }
    if (!discarded.empty()) {
      // Closed without an entry; a split partner archives on the next scan.
      PendingClose close(store_.generation());
      close.discard = true;
      close.rescan = discarded.size() < unit.members.size();
      close.browser = unit.browser;
      close.started_ms = real_now;
      close.tab_ids = discarded;
      for (const auto& member : unit.members) {
        if (PhiTabArchiveClosesWithoutArchive(member.url)) {
          last_scan_.closed_urls.push_back(member.url);
        }
      }
      for (int tab_id : discarded) {
        pending_tabs_.insert(tab_id);
        framework->CloseTabById(unit.browser.value, tab_id);
      }
      last_scan_.discarded += static_cast<int>(discarded.size());
      pending_closes_.push_back(std::move(close));
      continue;
    }
    archive_unit(unit, latest);
  }
  for (const Unit& unit : kiosk_units) {
    const auto& tab = unit.members.front();
    if (protected_tab(unit, tab) && !tab.active) {
      continue;  // A Kiosk's only tab is always active; key-ness is use.
    }
    if (state_of(unit.browser, tab.id.value).protected_state ||
        pending_tabs_.count(tab.id.value)) {
      continue;
    }
    const int64_t latest = last_active(unit);
    if (latest == 0 || !kiosk_preference.IsDue(latest, now)) {
      continue;
    }
    archive_unit(unit, latest);
  }

  // --- Flush activity, prune, confirm ---
  FlushActivity();  // Failed writes remain dirty for retry.
  store_.PruneActivity(real_now - kActivityRetentionMs);
  skew_ms_ = 0;
  auto callback = admission_.Observe();
  checking_ = false;
  if (!pending_closes_.empty() && window_) {
    ::SetTimer(window_, kPollTimer, kPollMs, nullptr);
  }
  for (const auto& [profile_id, count] : archived_by_profile) {
    ShowToast(profile_id, count);
  }
  if (!archived_by_profile.empty()) {
    Notify();
  }
}

void PhiTabArchive::PollPending() {
  auto running = polling_closes_;
  if (*running) return;
  *running = true;
  struct ResetRunning {
    std::shared_ptr<bool> running;
    ~ResetRunning() { *running = false; }
  } reset{running};
  PhiWindowModel& model = coordinator_.window_model();
  const int64_t now = PhiNowUnixMs();
  bool changed = false;
  bool rescan = false;
  for (auto it = pending_closes_.begin(); it != pending_closes_.end();) {
    const phi_framework::WindowSnapshot* window = model.Get(it->browser);
    std::vector<int> survivors;
    for (int tab_id : it->tab_ids) {
      if (window) {
        for (const auto& tab : window->tabs) {
          if (tab.id.value == tab_id) {
            survivors.push_back(tab_id);
          }
        }
      }
    }
    const bool settled = survivors.empty();
    if (!settled && now - it->started_ms < kCloseTimeoutMs) {
      ++it;
      continue;
    }
    if (!it->discard) {
      if (!it->settlement.Settle(
              settled, now - it->started_ms >= kCloseTimeoutMs,
              store_.generation(),
              [&] {
                auto committed = it->record;
                committed.pending = false;
                return store_.Save(committed);
              },
              [&] { return store_.Remove({it->record.id}); })) {
        ++it;
        continue;
      }
      changed = true;
    } else if (settled && it->rescan) {
      rescan = true;
    }
    for (int tab_id : it->tab_ids) {
      pending_tabs_.erase(tab_id);
    }
    it = pending_closes_.erase(it);
  }
  if (changed) {
    std::weak_ptr<int> alive = lifetime_;
    Notify();
    if (alive.expired()) return;
  }
  if (rescan) {
    ScheduleCheck(1);
  }
}

void PhiTabArchive::ShowToast(const std::string& profile_id, int count) {
  // One confirmation per profile, in a regular window of that profile: the
  // one in front, else the first.
  PhiShellWindow* target = nullptr;
  PhiShellWindow* focused = coordinator_.FocusedUserController();
  for (PhiShellWindow* controller : coordinator_.registry().UserControllers()) {
    std::string profile, space;
    if (controller->is_incognito() ||
        !coordinator_.OwnerForSlot(controller->slot(), &profile, &space) ||
        profile != profile_id) {
      continue;
    }
    if (!target || controller == focused) {
      target = controller;
    }
  }
  if (!target || !target->shell_hwnd()) {
    return;
  }
  const SlotId slot = target->slot();
  PhiCoordinator* coordinator = &coordinator_;
  PhiShowToastWithAction(
      target->shell_hwnd(), target->CurrentPalette(),
      PhiStrN("tabArchive.toast.confirmation", count), std::wstring(), 6000,
      PhiStr("tabArchive.toast.viewArchive"), [coordinator, slot] {
        PhiShellWindow* window = coordinator->registry().Get(slot);
        if (window && coordinator->framework() &&
            window->active_browser_id().valid()) {
          coordinator->framework()->NewTab(window->active_browser_id().value,
                                           "chrome://history/archived");
        }
      });
}

void PhiTabArchive::Restore(
    const std::vector<std::string>& ids,
    const std::string& space_id,
    std::function<void(const std::set<std::string>&, const std::string&)>
        done) {
  bool held = false;
  if (!admission_.accepting() || !store_.HasUnresolvedRestore(&held) || held) {
    // An interrupted dispatch cannot be distinguished from a completed one
    // by the framework. Do not silently queue another attempt over the hold.
    if (done) done({}, "history.error.unavailable");
    return;
  }
  PendingRestore restore;
  restore.ids = ids;
  restore.space_id = space_id;
  restore.operation = base::Uuid::GenerateRandomV4().AsLowercaseString();
  restore.done = std::move(done);
  restore.store_generation = store_.generation();
  pending_restores_.push_back(std::move(restore));
  std::weak_ptr<int> alive = lifetime_;
  FinishRestore();
  if (alive.expired()) return;
  if (!pending_restores_.empty()) {
    EnsureWindow();
    if (window_) {
      ::SetTimer(window_, kPollTimer, kPollMs, nullptr);
    }
  }
}

void PhiTabArchive::FinishRestore() {
  auto running = finishing_restore_;
  if (*running) return;
  *running = true;
  struct ResetRunning {
    std::shared_ptr<bool> running;
    ~ResetRunning() { *running = false; }
  } reset{running};
  std::weak_ptr<int> alive = lifetime_;
  phi_framework::PhiFramework* framework = coordinator_.framework();
  for (auto it = pending_restores_.begin(); it != pending_restores_.end();) {
    PendingRestore& restore = *it;
    // A restore queued for an account must never read or remove records from
    // an account opened later, even if both happen to use the same row IDs.
    // Keep it held until an account-lifecycle drain can resolve it safely.
    if (restore.store_generation != store_.generation()) {
      ++it;
      continue;
    }
    if (restore.settlement.dispatched) {
      // A malformed response or partial split cannot prove that every
      // transient browser tab was removed. Keep its durable hold unresolved.
      if (restore.uncertain_partial) {
        auto done = std::move(restore.done);
        if (done) done({}, "history.error.unavailable");
        if (alive.expired()) return;
        ++it;
        continue;
      }
      // The browser action has already happened. A failed archive write must
      // only retry removal, never dispatch the same tabs again.
      if (!restore.settlement.Persist(
              [&](const auto& ids) { return store_.CompleteRestore(restore.operation, ids); })) {
        ++it;
        continue;
      }
      auto done = std::move(restore.done);
      auto succeeded = std::move(restore.settlement.succeeded);
      auto error = std::move(restore.settlement.error);
      it = pending_restores_.erase(it);
      Notify();
      if (alive.expired()) return;
      if (done) done(succeeded, error);
      if (alive.expired()) return;
      continue;
    }
    std::vector<PhiTabArchiveRecord> records;
    for (const std::string& id : restore.ids) {
      if (std::optional<PhiTabArchiveRecord> record = store_.Get(id);
          record && !record->pending && record->id == id) {
        records.push_back(std::move(*record));
      }
    }
    const auto fail = [&](const char* error) {
      auto done = std::move(restore.done);
      it = pending_restores_.erase(it);
      if (done) {
        done({}, error);
      }
    };
    if (!admission_.accepting() || records.empty() || !framework) {
      fail("history.error.unavailable");
      if (alive.expired()) return;
      continue;
    }
    const std::string profile_id = records.front().source_profile_id;
    bool one_profile = true;
    for (const PhiTabArchiveRecord& record : records) {
      one_profile = one_profile && record.source_profile_id == profile_id;
    }
    if (!one_profile || !SpaceExists(restore.space_id, profile_id)) {
      fail("history.error.archiveSpaceMissing");
      if (alive.expired()) return;
      continue;
    }
    const BrowserId browser = coordinator_.BrowserForSpace(restore.space_id);
    if (!browser.valid() || !coordinator_.window_model().Get(browser)) {
      // The Space has no window yet: surface it, then wait for its browser.
      if (restore.attempts == 0) {
        PhiShellWindow* window = coordinator_.FocusedUserController();
        coordinator_.RequestSwitchSpace(window ? window->slot().value : 0,
                                        restore.space_id);
        if (alive.expired()) return;
        if (restore.store_generation != store_.generation()) { ++it; continue; }
      }
      if (++restore.attempts > kRestoreAttempts) {
        fail("history.error.unavailable");
        if (alive.expired()) return;
      } else {
        ++it;
      }
      continue;
    }
    // One batch: keys "<entry>:<pane>", a split per multi-page entry.
    base::ListValue order;
    base::ListValue splits;
    std::vector<std::vector<std::string>> keys_by_record;
    for (size_t r = 0; r < records.size(); ++r) {
      std::vector<std::string> keys;
      base::ListValue split_keys;
      for (size_t m = 0; m < records[r].members.size(); ++m) {
        const std::string key =
            std::to_string(r) + ":" + std::to_string(m);
        base::DictValue entry;
        entry.Set("key", key);
        entry.Set("url", records[r].members[m].url);
        entry.Set("title", records[r].members[m].title);
        order.Append(std::move(entry));
        split_keys.Append(key);
        keys.push_back(key);
      }
      if (keys.size() > 1) {
        base::DictValue split;
        split.Set("keys", std::move(split_keys));
        split.Set("layout", records[r].split_layout.empty()
                                ? std::string("vertical")
                                : records[r].split_layout);
        base::ListValue fractions;
        for (double fraction : records[r].PaneFractions()) {
          fractions.Append(fraction);
        }
        split.Set("fractions", std::move(fractions));
        splits.Append(std::move(split));
      }
      keys_by_record.push_back(std::move(keys));
    }
    std::string order_json, splits_json;
    base::JSONWriter::Write(order, &order_json);
    base::JSONWriter::Write(splits, &splits_json);
    // A committed reservation precedes the external browser action. If the
    // process dies or the commit result is uncertain, the persisted hold
    // prevents automatic redispatch after restart.
    if (!store_.ReserveRestore(restore.operation, restore.space_id, records)) {
      ++it;
      continue;
    }
    const char* result = framework->RestoreTabs(
        browser.value, order_json.c_str(), "[]", splits_json.c_str());
    if (alive.expired()) return;
    std::optional<base::DictValue> restored =
        result ? base::JSONReader::ReadDict(result, base::JSON_PARSE_RFC)
               : std::nullopt;
    std::set<std::string> expected_keys;
    for (const auto& keys : keys_by_record)
      expected_keys.insert(keys.begin(), keys.end());
    std::set<int> returned_tabs;
    bool invalid_response = false;
    if (restored) {
      for (const auto [key, value] : *restored) {
        if (!expected_keys.count(std::string(key)) || !value.is_int() ||
            value.GetInt() <= 0 || !returned_tabs.insert(value.GetInt()).second) {
          invalid_response = true;
          break;
        }
      }
    }
    std::set<std::string> succeeded;
    std::vector<std::string> remove;
    std::vector<int> partial_tabs;
    int first_tab = 0;
    for (size_t r = 0; r < records.size(); ++r) {
      bool complete = restored.has_value();
      std::vector<int> landed;
      for (const std::string& key : keys_by_record[r]) {
        const std::optional<int> tab =
            restored ? restored->FindInt(key) : std::nullopt;
        complete = complete && tab.has_value();
        if (tab) {
          landed.push_back(*tab);
        }
      }
      if (complete) {
        succeeded.insert(records[r].id);
        remove.push_back(records[r].id);
        if (!first_tab && !landed.empty()) {
          first_tab = landed.front();
        }
      } else {
        // An entry that did not land whole keeps its record and loses only
        // the tabs this call made.
        partial_tabs.insert(partial_tabs.end(), landed.begin(), landed.end());
      }
    }
    const std::string error = succeeded.size() == records.size()
                                  ? "" : "history.error.unavailable";
    restore.uncertain_partial = !restored || invalid_response || !partial_tabs.empty();
    restore.settlement.Latch(std::move(remove), std::move(succeeded), error);
    if (invalid_response || restore.store_generation != store_.generation()) return;
    for (int tab : partial_tabs) {
      framework->CloseTabById(browser.value, tab);
      if (alive.expired()) return;
      if (restore.store_generation != store_.generation()) return;
    }
    if (first_tab) {
      framework->ActivateTabById(browser.value, first_tab);
      if (alive.expired()) return;
      if (restore.store_generation != store_.generation()) return;
      if (std::optional<SlotId> slot =
              coordinator_.registry().SlotFor(browser)) {
        coordinator_.RequestSwitchSpace(slot->value, restore.space_id);
        if (alive.expired()) return;
      }
    }
    // Revisit the latched completion immediately; later timer ticks retry it
    // if persistence fails or the store generation changed.
  }
}

}  // namespace phi_client
