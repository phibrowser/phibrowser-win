// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_STORE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_STORE_H_

#include <windows.h>
#include <stdint.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "base/values.h"
#include "client/phi_site_preview.h"

namespace phi_client {

// What the store needs from the process (the coordinator implements it).
class PhiSitePreviewStoreDelegate {
 public:
  // App -> extension broadcast to the profile owning `payload`'s windowId;
  // false when nothing received it.
  virtual bool SitePreviewBroadcast(const std::string& type,
                                    const std::string& payload) = 0;
  // Some Phi window is on screen (not minimized or hidden). Nothing is
  // polled while none is.
  virtual bool SitePreviewAnyWindowOnScreen() const = 0;
  // Entries, capabilities or settings changed: dots, subtitles and an open
  // card are redrawn.
  virtual void SitePreviewChanged() = 0;

 protected:
  ~PhiSitePreviewStoreDelegate() = default;
};

// Phi's side of the Site Preview protocol: the Mac's SitePreviewStore.
//
// Mirage only answers queries, so this store decides when to ask and keeps
// the results: a hover shows the cached preview at once and refreshes it
// when it is older than 30 s. Pinned tabs and sidebar bookmarks are also
// watched and re-queried every service interval, so the card is current when
// it opens and the pinned tab's dot and the bookmark subtitle stay right.
//
// Results are keyed by profile and the item's SAVED URL, so copies of a pin
// in several Spaces or windows share one entry and one query. Queries go to
// a window watching or hovering the key (`windowId`), whose profile's
// cookies Mirage then uses. One per process, on the UI thread.
class PhiSitePreviewStore {
 public:
  struct Key {
    std::string profile;
    std::string url;
    bool operator<(const Key& other) const {
      return profile != other.profile ? profile < other.profile
                                      : url < other.url;
    }
    bool operator==(const Key& other) const = default;
  };

  struct Entry {
    std::optional<PhiSitePreview> preview;
    int64_t fetched_at_ms = 0;
    bool loading = false;
    bool failed = false;
    // When the last query started, whether or not it succeeded.
    int64_t requested_at_ms = 0;
    // The site queried, so turning it off drops the entry even while
    // Mirage's services are unknown.
    std::optional<PhiSitePreviewService> service;
    // The query the entry waits for; replies to any other are ignored.
    std::string request_id;
  };

  static constexpr char kDescribeType[] = "sitePreview.describe";
  static constexpr char kDescribeResultType[] = "sitePreview.describeResult";
  static constexpr char kQueryType[] = "sitePreview.query";
  static constexpr char kQueryResultType[] = "sitePreview.queryResult";

  explicit PhiSitePreviewStore(PhiSitePreviewStoreDelegate* delegate);
  ~PhiSitePreviewStore();
  PhiSitePreviewStore(const PhiSitePreviewStore&) = delete;
  PhiSitePreviewStore& operator=(const PhiSitePreviewStore&) = delete;

  // The process's store while the coordinator lives; null before and after.
  static PhiSitePreviewStore* Get();

  const PhiSitePreviewSettings& settings() const { return settings_; }
  // Drops what turned-off sites had fetched (their dots and subtitles
  // clear) and queries sites turned back on right away.
  void SetSettings(const PhiSitePreviewSettings& settings);

  // The service that previews `url`. Null for a site turned off in
  // settings, and until Mirage has described its services; the first call
  // asks it to, through `window_id`.
  const PhiSitePreviewCapability* Capability(const std::string& url,
                                             int64_t window_id);
  // Matching only, asking nothing.
  std::optional<PhiSitePreviewService> ServiceFor(const std::string& url) const;

  const Entry* Find(const Key& key) const;
  // The activity (dot, subtitle) of `key`'s cached preview, now.
  PhiSitePreviewActivity ActivityFor(const Key& key) const;

  // Queries Mirage unless a result younger than 30 s or a query is there.
  void RefreshIfNeeded(const Key& key, int64_t window_id);
  // Re-queries the watched items of the service `url` belongs to, now:
  // leaving its tab may have read mail or updated issues.
  void RefreshWatchedLeaving(const std::string& url,
                             const std::string& profile);
  // Re-queries the items `window_id` watches unless fetched within 30 s: a
  // window came on screen.
  void RefreshWatchedInWindow(int64_t window_id);

  // The pinned tabs and bookmarks `window_id`'s sidebar shows, replacing
  // what it watched before. Newly watched keys are polled at once.
  void SetWatched(int64_t window_id, const std::vector<Key>& keys);
  void ForgetWindow(int64_t window_id);
  // Every watched key whose service interval has passed is queried.
  void PollWatched();

  // Replies from Mirage (already checked to come from Mirage).
  void HandleDescribeResult(const std::string& payload);
  void HandleQueryResult(const std::string& payload);

  // --dev-hooks test seam: `preview_json` (a preview object) lands as
  // `key`'s fresh result, as a reply would; empty is a failed query with no
  // earlier result kept.
  bool InjectForTesting(const Key& key, const std::string& preview_json);
  // The store's state for the test rig.
  base::DictValue StateForTesting() const;

  // Service intervals: Gmail drives the dot, so it is the most frequent.
  static int64_t PollIntervalMs(PhiSitePreviewService service);

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
  void OnTimer(UINT_PTR id);
  void Refresh(const Key& key, int64_t window_id, bool ignores_max_age);
  void Poll(const Key& key, int64_t window_id);
  void RequestDescribe(int64_t window_id);
  void ApplyQuery(const PhiSitePreviewQueryResult* result,
                  const std::string& request_id,
                  const char* failure);
  void UpdatePolling();
  void ArmTimeouts();
  bool IsFetching(const std::string& url) const;
  // A window still watching `key`, else `preferred`.
  int64_t WindowFor(const Key& key, int64_t preferred) const;
  std::string NewRequestId();
  void Changed();

  RAW_PTR_EXCLUSION PhiSitePreviewStoreDelegate* const delegate_;
  HWND hwnd_ = nullptr;
  PhiSitePreviewSettings settings_;
  std::optional<PhiSitePreviewCapabilities> capabilities_;
  std::map<Key, Entry> entries_;
  // Watched keys per window; queries go through a window still watching.
  std::map<int64_t, std::set<Key>> watched_;
  // Pending queries: request id -> key and deadline.
  struct Pending {
    Key key;
    ULONGLONG deadline = 0;
  };
  std::map<std::string, Pending> pending_;
  std::string describe_request_id_;
  ULONGLONG describe_deadline_ = 0;
  bool poll_timer_ = false;
  bool timeout_timer_ = false;
  uint64_t request_counter_ = 0;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_SITE_PREVIEW_STORE_H_
