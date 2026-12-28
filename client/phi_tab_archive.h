// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_H_
#define PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_H_

#include <windows.h>

#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr_exclusion.h"
#include "client/phi_archive_admission.h"
#include "client/phi_tab_archive_store.h"
#include "client/phi_tab_archive_restore_settlement.h"

namespace phi_client {

class PhiCoordinator;

// The Mac's TabArchiveCoordinator (Sources/States/TabArchive, 52a6f6e2;
// docs/architecture/tab-archive.md there): Auto Archive closes idle ordinary
// tabs and splits of up to two panes into the profile's Archived Tabs, and
// idle Kiosk windows when Navigations ▸ Kiosk says so. Application-lifetime
// scheduling only: the coordinator still owns the windows and tabs, the
// PhiTabArchiveStore the rows.
//
// A scan runs every 5 minutes (sooner when an interval is shorter), and 30
// seconds after start and after a preference change. Activity is kept per
// (profile, Space, URL) — the later of Chromium's last-active time and the
// last observation — so a duplicate in use protects its twins. The first
// observation of a tab starts its grace period. Excluded: pinned and
// bookmark-bound tabs, incognito and agent Spaces, the active tab, audible,
// capturing, sharing, fullscreen and agent-driven tabs, splits wider than two
// (either pane protects the split). The denylist (New Tab, about:, data:,
// Chromium debug URLs, Settings' reset pages…) closes an idle tab without an
// entry. Archives are never synced and go with their profile.
class PhiTabArchive {
 public:
  // Settings ▸ Profiles ▸ "Archive tabs after" (minutes; 0 = Off).
  static constexpr int kIntervals[] = {0, 720, 1440, 4320, 10080, 43200};
  // Navigations ▸ Kiosk (minutes; 0 = Off).
  static constexpr int kKioskIntervals[] = {0, 60, 360, 720};

  explicit PhiTabArchive(PhiCoordinator& coordinator);
  ~PhiTabArchive();
  PhiTabArchive(const PhiTabArchive&) = delete;
  PhiTabArchive& operator=(const PhiTabArchive&) = delete;

  // The live instance (the coordinator's), for the History page and the
  // Settings rows; null before the coordinator made it.
  static PhiTabArchive* Instance();

  // The data account's localDB folder: the archive follows the account.
  void OpenAccount(const std::wstring& local_db_dir);
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  bool WitnessDirectory(const std::wstring& dir) const {
    return store_.is_open() && witness_directory_==dir;
  }
 private:
  std::wstring witness_directory_;
 public:
#endif
  // Starts the scheduler (after the session settled).
  void Start();
  void Stop();
  // Keep the guard through rebinding all account sidecars and notifying UI.
  [[nodiscard]] PhiArchiveAdmission::Guard BeginAccountHandoff(bool retired = false);
  bool ResumeAccount(const PhiArchiveAdmission::Guard& guard);
  void RetireAccount();

  // --- Preferences ---
  int IdleMinutes(const std::string& profile_id) const;
  void SetIdleMinutes(const std::string& profile_id, int minutes);
  int KioskMinutes() const;
  void SetKioskMinutes(int minutes);

  // --- Archived Tabs (the History page) ---
  std::vector<PhiTabArchiveRecord> List(const std::string& profile_id) const;
  bool Delete(const std::vector<std::string>& ids);
  // Tabs the user closed (PhiTabArchiveSaveClosed): the ids saved, which an
  // Undo of the close hands to Delete.
  std::vector<std::string> SaveClosed(std::vector<PhiTabArchiveRecord> drafts);
  // Restores entries of one profile into `space_id` (a Space of that
  // profile) in one batch; each entry whose pages all landed leaves the
  // archive. `done(restored ids, error key or "")` runs once — later when
  // the Space's window has to be opened first.
  void Restore(const std::vector<std::string>& ids,
               const std::string& space_id,
               std::function<void(const std::set<std::string>&,
                                  const std::string&)> done);
  // The ordinary Spaces of `profile_id` (id, name), for "Restore to".
  std::vector<std::pair<std::string, std::string>> SpacesOf(
      const std::string& profile_id) const;
  bool SpaceExists(const std::string& space_id,
                   const std::string& profile_id) const;
  // The profile is gone: its archives, preference and activity too.
  void RemoveProfile(const std::string& profile_id);

  // The archive changed (a scan, a restore, a delete).
  int AddObserver(std::function<void()> observer);
  void RemoveObserver(int token);

  // --- Scans ---
  // Runs a scan now. `skew_ms` > 0 is the test rig's clock: the scan reads
  // the time as now + skew_ms and every tab's Chromium idle time as that
  // much longer (dev-hooks verb archive.run).
  void CheckNow(int64_t skew_ms = 0);
  // What the last scan did, for the rig.
  struct ScanReport {
    int archived = 0;  // Panes closed into an entry.
    int discarded = 0; // Denylisted tabs closed without one.
    int considered = 0;
    int64_t at_ms = 0;
    std::vector<std::string> closed_urls;  // Archived and discarded panes.
  };
  const ScanReport& last_scan() const { return last_scan_; }

 private:
  struct Unit;
  struct PendingClose;

  void EnsureWindow();
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  void OnTimer(UINT_PTR id);
  void ScheduleCheck(UINT delay_ms);
  void ResetCheckInterval();
  void Notify();
  void PollPending();
  void FinishRestore();
  void ShowToast(const std::string& profile_id, int count);
  int64_t Now() const;

  RAW_PTR_EXCLUSION PhiCoordinator& coordinator_;
  bool FlushActivity();
  PhiArchiveAdmission admission_;
  PhiTabArchiveStore store_;
  bool account_store_expected_ = false;
  HWND window_ = nullptr;
  bool started_ = false;
  bool checking_ = false;
  UINT check_interval_ms_ = 0;
  int64_t skew_ms_ = 0;
  // Activity by key, and the keys changed since the last flush.
  std::map<std::string, std::pair<std::string, int64_t>> activity_;
  std::set<std::string> dirty_activity_;
  uint64_t activity_generation_ = 0;
  // Kiosk activity per window, in memory (a Kiosk is ephemeral).
  std::map<int64_t, int64_t> kiosk_activity_;
  // Tabs with a close in flight (never archived twice).
  std::set<int> pending_tabs_;
  std::vector<PendingClose> pending_closes_;
  // Restores waiting for their Space's window.
  struct PendingRestore {
    std::vector<std::string> ids;
    std::string space_id;
    std::string operation;
    std::function<void(const std::set<std::string>&, const std::string&)>
        done;
    uint64_t store_generation = 0;
    int attempts = 0;
    bool uncertain_partial = false;
    PhiTabArchiveRestoreSettlement settlement;
  };
  std::list<PendingRestore> pending_restores_;
  std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
  std::shared_ptr<bool> finishing_restore_ = std::make_shared<bool>(false);
  std::shared_ptr<bool> polling_closes_ = std::make_shared<bool>(false);
  std::map<int, std::function<void()>> observers_;
  int next_observer_ = 1;
  ScanReport last_scan_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_TAB_ARCHIVE_H_
