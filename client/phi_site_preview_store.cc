// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_site_preview_store.h"

#include <utility>

#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/strings/string_number_conversions.h"

namespace phi_client {

namespace {

PhiSitePreviewStore* g_store = nullptr;

// A hover shows a cached result younger than this without asking again.
constexpr int64_t kMaxAgeMs = 30 * 1000;
// A reply that has not come by then failed.
constexpr ULONGLONG kReplyTimeoutMs = 8000;
// Items per section the store asks Mirage for.
constexpr int kItemLimit = 10;
// How often watched items are checked for a due query, and how much the
// system may move the wake-up to coalesce it with others.
constexpr UINT kPollTickMs = 60 * 1000;
constexpr ULONG kPollToleranceMs = 20 * 1000;
// Intervals stretch by this much under Battery saver (the Mac's Low Power
// Mode).
constexpr int64_t kLowPowerFactor = 3;

constexpr UINT_PTR kPollTimer = 1;
constexpr UINT_PTR kTimeoutTimer = 2;
constexpr UINT kTimeoutTickMs = 500;

bool BatterySaverOn() {
  SYSTEM_POWER_STATUS status = {};
  return ::GetSystemPowerStatus(&status) && status.SystemStatusFlag == 1;
}

std::string ToJson(const base::DictValue& dict) {
  std::string json;
  base::JSONWriter::Write(dict, &json);
  return json;
}

}  // namespace

PhiSitePreviewStore::PhiSitePreviewStore(PhiSitePreviewStoreDelegate* delegate)
    : delegate_(delegate) {
  static const wchar_t kClass[] = L"PhiSitePreviewStore";
  WNDCLASSEXW wc = {sizeof(wc)};
  wc.lpfnWndProc = &WndProc;
  wc.hInstance = ::GetModuleHandleW(nullptr);
  wc.lpszClassName = kClass;
  ::RegisterClassExW(&wc);  // Fails harmlessly when already registered.
  hwnd_ = ::CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                            nullptr, wc.hInstance, nullptr);
  if (hwnd_) {
    ::SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  }
  g_store = this;
}

PhiSitePreviewStore::~PhiSitePreviewStore() {
  if (g_store == this) {
    g_store = nullptr;
  }
  if (hwnd_) {
    ::SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    ::DestroyWindow(hwnd_);
  }
}

// static
PhiSitePreviewStore* PhiSitePreviewStore::Get() {
  return g_store;
}

// static
LRESULT CALLBACK PhiSitePreviewStore::WndProc(HWND hwnd,
                                              UINT msg,
                                              WPARAM w,
                                              LPARAM l) {
  if (msg == WM_TIMER) {
    auto* self = reinterpret_cast<PhiSitePreviewStore*>(
        ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
      self->OnTimer(static_cast<UINT_PTR>(w));
    }
    return 0;
  }
  return ::DefWindowProcW(hwnd, msg, w, l);
}

// static
int64_t PhiSitePreviewStore::PollIntervalMs(PhiSitePreviewService service) {
  switch (service) {
    case PhiSitePreviewService::kGmail:
      return 3 * 60 * 1000;
    case PhiSitePreviewService::kGoogleCalendar:
    case PhiSitePreviewService::kLinear:
      return 10 * 60 * 1000;
    case PhiSitePreviewService::kNotion:
      return 15 * 60 * 1000;
  }
  return 15 * 60 * 1000;
}

void PhiSitePreviewStore::Changed() {
  if (delegate_) {
    delegate_->SitePreviewChanged();
  }
}

std::string PhiSitePreviewStore::NewRequestId() {
  // Unique within the process; Mirage only echoes it back.
  LARGE_INTEGER counter = {};
  ::QueryPerformanceCounter(&counter);
  return "phi-sp-" + base::NumberToString(++request_counter_) + "-" +
         base::NumberToString(static_cast<int64_t>(counter.QuadPart));
}

void PhiSitePreviewStore::SetSettings(const PhiSitePreviewSettings& settings) {
  if (settings == settings_) {
    return;
  }
  const PhiSitePreviewSettings before = settings_;
  settings_ = settings;
  bool fetching_changed = false;
  for (PhiSitePreviewService service : kPhiSitePreviewServices) {
    fetching_changed =
        fetching_changed || before.Fetches(service) != settings.Fetches(service);
  }
  if (fetching_changed) {
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (it->second.service && !settings_.Fetches(*it->second.service)) {
        for (auto p = pending_.begin(); p != pending_.end();) {
          p = p->second.key == it->first ? pending_.erase(p) : std::next(p);
        }
        it = entries_.erase(it);
      } else {
        ++it;
      }
    }
    UpdatePolling();
    PollWatched();
  }
  Changed();
}

std::optional<PhiSitePreviewService> PhiSitePreviewStore::ServiceFor(
    const std::string& url) const {
  if (!capabilities_) {
    return std::nullopt;
  }
  const PhiSitePreviewCapability* capability = capabilities_->For(url);
  if (!capability || !capability->service ||
      !settings_.Fetches(*capability->service)) {
    return std::nullopt;
  }
  return capability->service;
}

const PhiSitePreviewCapability* PhiSitePreviewStore::Capability(
    const std::string& url,
    int64_t window_id) {
  if (!settings_.FetchesAny()) {
    return nullptr;
  }
  if (!capabilities_) {
    RequestDescribe(window_id);
    return nullptr;
  }
  const PhiSitePreviewCapability* capability = capabilities_->For(url);
  if (!capability || !capability->service ||
      !settings_.Fetches(*capability->service)) {
    return nullptr;
  }
  return capability;
}

bool PhiSitePreviewStore::IsFetching(const std::string& url) const {
  return ServiceFor(url).has_value();
}

const PhiSitePreviewStore::Entry* PhiSitePreviewStore::Find(
    const Key& key) const {
  const auto it = entries_.find(key);
  return it == entries_.end() ? nullptr : &it->second;
}

PhiSitePreviewActivity PhiSitePreviewStore::ActivityFor(const Key& key) const {
  const Entry* entry = Find(key);
  if (!entry || !entry->preview || !IsFetching(key.url)) {
    return PhiSitePreviewActivity();
  }
  return PhiSitePreviewActivityOf(&*entry->preview, PhiSitePreviewNowMs());
}

int64_t PhiSitePreviewStore::WindowFor(const Key& key,
                                       int64_t preferred) const {
  if (preferred > 0) {
    return preferred;
  }
  for (const auto& [window, keys] : watched_) {
    if (keys.count(key)) {
      return window;
    }
  }
  return 0;
}

void PhiSitePreviewStore::RefreshIfNeeded(const Key& key, int64_t window_id) {
  Refresh(key, window_id, /*ignores_max_age=*/false);
}

void PhiSitePreviewStore::RefreshWatchedLeaving(const std::string& url,
                                                const std::string& profile) {
  const std::optional<PhiSitePreviewService> service = ServiceFor(url);
  if (!service) {
    return;
  }
  std::map<Key, int64_t> due;
  for (const auto& [window, keys] : watched_) {
    for (const Key& key : keys) {
      if (key.profile == profile && ServiceFor(key.url) == service) {
        due.emplace(key, window);
      }
    }
  }
  for (const auto& [key, window] : due) {
    Refresh(key, window, /*ignores_max_age=*/true);
  }
}

void PhiSitePreviewStore::RefreshWatchedInWindow(int64_t window_id) {
  const auto it = watched_.find(window_id);
  if (it == watched_.end()) {
    return;
  }
  const std::set<Key> keys = it->second;
  for (const Key& key : keys) {
    RefreshIfNeeded(key, window_id);
  }
}

void PhiSitePreviewStore::Refresh(const Key& key,
                                  int64_t window_id,
                                  bool ignores_max_age) {
  window_id = WindowFor(key, window_id);
  if (window_id <= 0) {
    return;
  }
  const PhiSitePreviewCapability* capability = Capability(key.url, window_id);
  if (!capability || !capability->service) {
    return;
  }
  Entry& entry = entries_[key];
  if (entry.loading) {
    return;
  }
  const int64_t now = PhiSitePreviewNowMs();
  if (!ignores_max_age && entry.fetched_at_ms > 0 &&
      now - entry.fetched_at_ms < kMaxAgeMs) {
    return;
  }
  const std::string request_id = NewRequestId();
  entry.loading = true;
  entry.requested_at_ms = now;
  entry.service = capability->service;
  entry.request_id = request_id;

  base::DictValue payload;
  payload.Set("requestId", request_id);
  payload.Set("windowId", static_cast<double>(window_id));
  payload.Set("service", PhiSitePreviewServiceName(*capability->service));
  payload.Set("url", key.url);
  base::ListValue sections;
  for (const std::string& section : capability->sections) {
    sections.Append(section);
  }
  payload.Set("sections", std::move(sections));
  payload.Set("limit", kItemLimit);
  pending_[request_id] = {key, ::GetTickCount64() + kReplyTimeoutMs};
  if (!delegate_ ||
      !delegate_->SitePreviewBroadcast(kQueryType, ToJson(payload))) {
    // Chromium found no profile for the window: Mirage never got it.
    pending_.erase(request_id);
    ApplyQuery(nullptr, request_id, "undelivered");
    return;
  }
  ArmTimeouts();
  Changed();
}

void PhiSitePreviewStore::ApplyQuery(const PhiSitePreviewQueryResult* result,
                                     const std::string& request_id,
                                     const char* failure) {
  if (result && capabilities_ &&
      result->capabilities_version != capabilities_->version) {
    // Mirage updated its services: the next hover describes again.
    capabilities_.reset();
    UpdatePolling();
  }
  Entry* entry = nullptr;
  Key key;
  for (auto& [candidate_key, candidate] : entries_) {
    if (candidate.request_id == request_id) {
      entry = &candidate;
      key = candidate_key;
      break;
    }
  }
  if (!entry) {
    return;  // Its site was turned off, or a newer query replaced it.
  }
  entry->loading = false;
  entry->request_id.clear();
  if (result && result->preview) {
    entry->preview = *result->preview;
    entry->fetched_at_ms = PhiSitePreviewNowMs();
    entry->failed = false;
  } else {
    entry->failed = true;
    const std::string error =
        result ? (result->error.empty() ? "noPreview" : result->error)
               : (failure ? failure : "unknown");
    LOG(WARNING) << "[SitePreview] query failed url=" << key.url
                 << " error=" << error;
  }
  Changed();
}

void PhiSitePreviewStore::RequestDescribe(int64_t window_id) {
  if (!describe_request_id_.empty() || window_id <= 0 || !delegate_) {
    return;
  }
  const std::string request_id = NewRequestId();
  describe_request_id_ = request_id;
  base::DictValue payload;
  payload.Set("requestId", request_id);
  payload.Set("windowId", static_cast<double>(window_id));
  if (!delegate_->SitePreviewBroadcast(kDescribeType, ToJson(payload))) {
    describe_request_id_.clear();
    LOG(WARNING) << "[SitePreview] describe undelivered windowId=" << window_id;
    return;
  }
  describe_deadline_ = ::GetTickCount64() + kReplyTimeoutMs;
  ArmTimeouts();
}

void PhiSitePreviewStore::ArmTimeouts() {
  if (timeout_timer_ || !hwnd_) {
    return;
  }
  timeout_timer_ = ::SetTimer(hwnd_, kTimeoutTimer, kTimeoutTickMs, nullptr) != 0;
}

void PhiSitePreviewStore::OnTimer(UINT_PTR id) {
  if (id == kPollTimer) {
    PollWatched();
    return;
  }
  if (id != kTimeoutTimer) {
    return;
  }
  const ULONGLONG now = ::GetTickCount64();
  if (!describe_request_id_.empty() && now >= describe_deadline_) {
    describe_request_id_.clear();
    LOG(WARNING) << "[SitePreview] describe timed out";
  }
  std::vector<std::string> expired;
  for (const auto& [request_id, pending] : pending_) {
    if (now >= pending.deadline) {
      expired.push_back(request_id);
    }
  }
  for (const std::string& request_id : expired) {
    pending_.erase(request_id);
    ApplyQuery(nullptr, request_id, "timeout");
  }
  if (pending_.empty() && describe_request_id_.empty()) {
    ::KillTimer(hwnd_, kTimeoutTimer);
    timeout_timer_ = false;
  }
}

void PhiSitePreviewStore::SetWatched(int64_t window_id,
                                     const std::vector<Key>& keys) {
  std::set<Key> next(keys.begin(), keys.end());
  std::set<Key>& current = watched_[window_id];
  if (next == current) {
    if (next.empty()) {
      watched_.erase(window_id);
    }
    return;
  }
  std::vector<Key> added;
  for (const Key& key : next) {
    if (!current.count(key)) {
      added.push_back(key);
    }
  }
  current = std::move(next);
  if (current.empty()) {
    watched_.erase(window_id);
  }
  // A newly watched item is queried now (if due), while a window shows.
  if (delegate_ && delegate_->SitePreviewAnyWindowOnScreen()) {
    for (const Key& key : added) {
      Poll(key, window_id);
    }
  }
  UpdatePolling();
}

void PhiSitePreviewStore::ForgetWindow(int64_t window_id) {
  if (watched_.erase(window_id)) {
    UpdatePolling();
  }
}

void PhiSitePreviewStore::UpdatePolling() {
  bool needed = false;
  if (settings_.FetchesAny()) {
    for (const auto& [window, keys] : watched_) {
      for (const Key& key : keys) {
        if (!capabilities_ || IsFetching(key.url)) {
          needed = true;
          break;
        }
      }
      if (needed) {
        break;
      }
    }
  }
  if (!hwnd_) {
    return;
  }
  if (!needed) {
    if (poll_timer_) {
      ::KillTimer(hwnd_, kPollTimer);
      poll_timer_ = false;
    }
    return;
  }
  if (!poll_timer_) {
    // One timer for every watched key: due queries go out together and
    // wake Mirage's service worker once. The tolerance lets Windows
    // coalesce the wake-up with others.
    poll_timer_ = ::SetCoalescableTimer(hwnd_, kPollTimer, kPollTickMs,
                                        nullptr, kPollToleranceMs) != 0;
  }
}

void PhiSitePreviewStore::PollWatched() {
  if (!delegate_ || !delegate_->SitePreviewAnyWindowOnScreen()) {
    return;
  }
  std::map<Key, int64_t> keys;
  for (const auto& [window, watched] : watched_) {
    for (const Key& key : watched) {
      keys.emplace(key, window);
    }
  }
  for (const auto& [key, window] : keys) {
    Poll(key, window);
  }
}

void PhiSitePreviewStore::Poll(const Key& key, int64_t window_id) {
  const PhiSitePreviewCapability* capability = Capability(key.url, window_id);
  if (!capability || !capability->service) {
    return;
  }
  int64_t interval = PollIntervalMs(*capability->service);
  if (BatterySaverOn()) {
    interval *= kLowPowerFactor;
  }
  const Entry* entry = Find(key);
  if (entry && entry->requested_at_ms > 0 &&
      PhiSitePreviewNowMs() - entry->requested_at_ms < interval) {
    return;
  }
  RefreshIfNeeded(key, window_id);
}

void PhiSitePreviewStore::HandleDescribeResult(const std::string& payload) {
  PhiSitePreviewDescribeResult result;
  if (!PhiParseSitePreviewDescribe(payload, &result) ||
      result.request_id != describe_request_id_) {
    return;
  }
  describe_request_id_.clear();
  capabilities_ = std::move(result.capabilities);
  UpdatePolling();
  PollWatched();
  Changed();
}

void PhiSitePreviewStore::HandleQueryResult(const std::string& payload) {
  PhiSitePreviewQueryResult result;
  if (!PhiParseSitePreviewQuery(payload, &result)) {
    LOG(WARNING) << "[SitePreview] undecodable query result";
    return;
  }
  if (!pending_.erase(result.request_id)) {
    return;  // Timed out already, or not ours.
  }
  ApplyQuery(&result, result.request_id, nullptr);
}

bool PhiSitePreviewStore::InjectForTesting(const Key& key,
                                           const std::string& preview_json) {
  Entry& entry = entries_[key];
  for (auto p = pending_.begin(); p != pending_.end();) {
    p = p->second.key == key ? pending_.erase(p) : std::next(p);
  }
  entry.loading = false;
  entry.request_id.clear();
  entry.requested_at_ms = PhiSitePreviewNowMs();
  if (preview_json.empty()) {
    // A query that failed with no earlier result to fall back on (a cached
    // preview would win over a failure, as on the Mac).
    entry.preview.reset();
    entry.fetched_at_ms = 0;
    entry.failed = true;
    Changed();
    return true;
  }
  std::optional<PhiSitePreview> preview = PhiParseSitePreviewJson(preview_json);
  if (!preview) {
    return false;
  }
  entry.service = preview->service;
  entry.preview = std::move(preview);
  entry.fetched_at_ms = PhiSitePreviewNowMs();
  entry.failed = false;
  Changed();
  return true;
}

base::DictValue PhiSitePreviewStore::StateForTesting() const {
  base::DictValue out;
  out.Set("described", capabilities_.has_value());
  if (capabilities_) {
    out.Set("capabilitiesVersion", capabilities_->version);
    base::ListValue services;
    for (const PhiSitePreviewCapability& capability : capabilities_->services) {
      if (capability.service) {
        services.Append(PhiSitePreviewServiceName(*capability.service));
      }
    }
    out.Set("services", std::move(services));
  }
  out.Set("describing", !describe_request_id_.empty());
  out.Set("pollTimer", poll_timer_);
  base::DictValue settings;
  settings.Set("enabled", settings_.enabled);
  settings.Set("gmail", settings_.gmail);
  settings.Set("googleCalendar", settings_.google_calendar);
  settings.Set("linear", settings_.linear);
  settings.Set("notion", settings_.notion);
  settings.Set("showsDot", settings_.shows_dot);
  out.Set("settings", std::move(settings));
  base::ListValue entries;
  const int64_t now = PhiSitePreviewNowMs();
  for (const auto& [key, entry] : entries_) {
    base::DictValue item;
    item.Set("profile", key.profile);
    item.Set("url", key.url);
    item.Set("loading", entry.loading);
    item.Set("failed", entry.failed);
    item.Set("hasPreview", entry.preview.has_value());
    if (entry.service) {
      item.Set("service", PhiSitePreviewServiceName(*entry.service));
    }
    if (entry.preview) {
      const char* status = entry.preview->status.ok() ? "ok"
                           : entry.preview->status.state ==
                                   PhiSitePreviewStatus::State::kSignedOut
                               ? "signedOut"
                               : "error";
      item.Set("status", status);
      const PhiSitePreviewActivity activity =
          PhiSitePreviewActivityOf(&*entry.preview, now);
      item.Set("activityCount", activity.count);
      item.Set("dot", activity.ShowsDot());
    }
    item.Set("requestedAt", static_cast<double>(entry.requested_at_ms));
    item.Set("fetchedAt", static_cast<double>(entry.fetched_at_ms));
    entries.Append(base::Value(std::move(item)));
  }
  out.Set("entries", std::move(entries));
  base::ListValue watched;
  for (const auto& [window, keys] : watched_) {
    for (const Key& key : keys) {
      base::DictValue item;
      item.Set("windowId", static_cast<double>(window));
      item.Set("url", key.url);
      item.Set("profile", key.profile);
      watched.Append(base::Value(std::move(item)));
    }
  }
  out.Set("watched", std::move(watched));
  return out;
}

}  // namespace phi_client
