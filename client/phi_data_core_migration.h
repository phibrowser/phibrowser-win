// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#ifndef PHIBROWSER_WIN_CLIENT_PHI_DATA_CORE_MIGRATION_H_
#define PHIBROWSER_WIN_CLIENT_PHI_DATA_CORE_MIGRATION_H_

#include <string>
#include <array>
#include <memory>

namespace phi_client::data_core {

// Host-side phases, NOT the kernel's MigrationStage values. The kernel owns
// migration authority. Persisting a host phase never grants core authority.
enum class UpgradePhase { kLegacy, kBackupVerified, kImporting, kCoreActive };
enum class UpgradeResult { kReady, kBlocked };
enum class StartupStore { kLegacy, kCore, kBlocked };

// These are build validation results, never preferences, environment switches
// or a journal's claims. All must be established before automatic migration.
struct UpgradeValidation {
  bool package = false;
  bool windows_import = false;
  bool browser_runtime = false;
  bool active_rollback = false;
  constexpr bool complete() const {
    return package && windows_import && browser_runtime && active_rollback;
  }
};
// This candidate's package is tested; end-to-end release gates remain closed.
inline constexpr UpgradeValidation kWindowsUpgradeValidation{true, false, false, false};

// Implementations must fail closed on unreadable/unknown journals. Hold the
// account lease until the mounted core has finished closing, not just Run().
// No callback may start either sync writer. All operations are account-scoped.
class UpgradeHost {
 public:
  virtual ~UpgradeHost() = default;
  virtual bool AcquireLease() = 0;
  // Cancel transports, join workers and flush/close ALL legacy stores before
  // returning. Includes defaults, archive, restore, sidecars and sync cursors.
  virtual bool QuiesceLegacy() = 0;
  virtual bool ReadPhase(UpgradePhase* phase) = 0;
  // Durable atomic journal replacement. Failure means outcome unknown.
  virtual bool SavePhase(UpgradePhase phase) = 0;
  virtual bool BackupAndVerify() = 0;
  virtual bool VerifyBackup() = 0;
  // Resume using the same core migration attempt; never create fresh IDs on
  // retry. Must reconcile activation with the kernel after an interrupted call.
  virtual bool ImportOrResumeAndVerify() = 0;
  virtual bool CoreHasAuthority() = 0;
  // Called only after durable cutover. No fallback to legacy on any failure.
  virtual bool MountCore() = 0;
};

// Called on first account open after upgrade (and every recovery launch),
// before any legacy store opens or native sync is constructed. Guest uses the
// same protocol but its core mount must never enable sync.
inline UpgradeResult RunUpgrade(UpgradeHost& host) {
  if (!host.AcquireLease() || !host.QuiesceLegacy())
    return UpgradeResult::kBlocked;
  UpgradePhase phase;
  if (!host.ReadPhase(&phase))
    return UpgradeResult::kBlocked;
  switch (phase) {
    case UpgradePhase::kLegacy:
      if (!host.BackupAndVerify() ||
          !host.SavePhase(UpgradePhase::kBackupVerified))
        return UpgradeResult::kBlocked;
      [[fallthrough]];
    case UpgradePhase::kBackupVerified:
      if (!host.VerifyBackup() || !host.SavePhase(UpgradePhase::kImporting))
        return UpgradeResult::kBlocked;
      [[fallthrough]];
    case UpgradePhase::kImporting:
      if (!host.VerifyBackup() || !host.ImportOrResumeAndVerify() ||
          !host.CoreHasAuthority() ||
          !host.SavePhase(UpgradePhase::kCoreActive))
        return UpgradeResult::kBlocked;
      break;
    case UpgradePhase::kCoreActive:
      if (!host.VerifyBackup() || !host.CoreHasAuthority())
        return UpgradeResult::kBlocked;
      break;
    default:
      return UpgradeResult::kBlocked;
  }
  return host.MountCore() ? UpgradeResult::kReady : UpgradeResult::kBlocked;
}

// First account open after an upgrade and recovery launches share one path.
// A validated build dispatches automatically even without a host journal.
// Once dispatch starts, failure can NEVER reopen the legacy writer. Without a
// validated host, only an artifact-free legacy tree can continue normally.
inline StartupStore DispatchUpgrade(bool legacy_startup_allowed,
                                    UpgradeValidation validation,
                                    UpgradeHost* host) {
  if (!validation.complete())
    return legacy_startup_allowed ? StartupStore::kLegacy : StartupStore::kBlocked;
  if (!host) return StartupStore::kBlocked;
  return RunUpgrade(*host) == UpgradeResult::kReady ? StartupStore::kCore
                                                  : StartupStore::kBlocked;
}

#if defined(_WIN32)
// One cooperating sync writer per backend/account on this Windows machine,
// including copies in different user-data trees. A named kernel object acts
// as a presence lease: last-handle close/process death releases it, on any
// thread. Older binaries do not participate. No account text is in its name.
class SyncIdentityLease {
 public:
  SyncIdentityLease() = default;
  ~SyncIdentityLease();
  SyncIdentityLease(const SyncIdentityLease&) = delete;
  SyncIdentityLease& operator=(const SyncIdentityLease&) = delete;
  bool Acquire(const std::string& backend, const std::string& account);
 private:
  void* handle_ = nullptr;
};
// Cooperating new-version processes share this lease beside the account tree. Old
// versions do not know it: the host must also stop/fence legacy processes.
// The OS releases the handle after process death; never unlink the lock file.
class AccountWriterLease {
 public:
  AccountWriterLease() = default;
  ~AccountWriterLease();
  AccountWriterLease(const AccountWriterLease&) = delete;
  AccountWriterLease& operator=(const AccountWriterLease&) = delete;
  bool Acquire(const std::wstring& account_directory);
 private:
  void* handle_ = nullptr;
};

// Kernel integration port. Implementations own a migration session and must
// reconcile its durable authority on every retry. A host journal is not proof.
class UpgradeKernel {
 public:
  virtual ~UpgradeKernel() = default;
  virtual bool QuiesceAllLegacyWriters() = 0;
  virtual bool ImportVerifiedBackup(const std::wstring& payload,
                                   const std::array<unsigned char, 16>& attempt) = 0;
  virtual bool HasCoreAuthority(const std::wstring& payload,
      const std::array<unsigned char,16>& attempt) = 0;
  // The mounted worker must retain this fence until it has joined close.
  virtual bool Mount(std::shared_ptr<AccountWriterLease> fence) = 0;
};

// Concrete Windows filesystem host. Construct only before legacy stores open.
// Backup must be outside the complete user-data tree. No data is deleted or
// overwritten on refusal. The kernel port remains gated in the shipping client.
class WindowsUpgradeHost final : public UpgradeHost {
 public:
  WindowsUpgradeHost(std::wstring user_data, std::wstring backup, UpgradeKernel& kernel);
  bool AcquireLease() override;
  bool QuiesceLegacy() override;
  bool ReadPhase(UpgradePhase* phase) override;
  bool SavePhase(UpgradePhase phase) override;
  bool BackupAndVerify() override;
  bool VerifyBackup() override;
  bool ImportOrResumeAndVerify() override;
  bool CoreHasAuthority() override;
  bool MountCore() override;
  // Empty by default. An explicit sibling account may be activated only
  // from its untouched, sealed legacy tree under the existing device lease.
  // Only supplied by signed-in discovery before ChromeMain.
  void SetColdPrimary(const std::wstring& folder) { primary_ = folder; }
  bool RemountActive(const std::wstring& sibling = {}, bool cold_import = false);
 private:
  std::wstring user_data_, backup_, journal_, primary_;
  UpgradeKernel& kernel_;
  std::shared_ptr<AccountWriterLease> lease_;
  std::array<unsigned char, 16> attempt_{};
  UpgradePhase phase_ = UpgradePhase::kLegacy;
  bool quiesced_ = false;
  bool loaded_ = false;
};

// Hold for the entire native sync worker lifetime, including retirement while
// network requests drain. The device lease protects shared settings sidecars;
// the account lease serializes migration and sync for the same account.
class SyncWriterFence {
 public:
  bool AcquireIdentity(const std::string& backend, const std::string& account) {
    return identity_.Acquire(backend, account);
  }
  bool Acquire(const std::wstring& user_data_directory,
               const std::wstring& account_directory);
 private:
  SyncIdentityLease identity_;
  AccountWriterLease device_;
  AccountWriterLease account_;
};

// Create one control directory after backup, flushing it and its parent.
// Reject nonlocal paths/reparse ancestors; existing directories are validated.
bool EnsureControlDirectory(const std::wstring& directory);

// Offline safety primitive. Source must be quiesced and fenced for the entire
// call. Copies the complete supplied tree including SQLite WAL/journal files.
// Destination must not exist and must be outside source. An interrupted or
// failed destination is retained, never reused or removed automatically.
// Reparse points are rejected. No source bytes are modified.
bool CreateVerifiedBackup(const std::wstring& source,
                          const std::wstring& destination);
// Re-hashes every file and checks the exact inventory against the sealed
// manifest. Missing/extra/changed files and an absent seal all fail closed.
bool VerifyBackup(const std::wstring& destination);
// Prepare a verified old-version data copy at destination/payload. Destination
// must not exist. Neither the backup nor live/new-version data is changed.
// This does not launch an older app or enable sync; the caller must resolve
// account fencing, retained newer work and HLC/sync rejoin before activation.
// Append-only phase journal. The host must hold its account lease. Every
// record binds the same attempt and backup path; a torn/unknown record blocks
// recovery instead of falling back to Legacy. This journal is never authority.
struct UpgradeRecord {
  UpgradePhase phase = UpgradePhase::kLegacy;
  std::array<unsigned char, 16> attempt{};
  std::wstring backup_directory;
};
bool CreateUpgradeJournal(const std::wstring& path, const UpgradeRecord& record);
bool ReadUpgradeJournal(const std::wstring& path, UpgradeRecord* record);
bool AdvanceUpgradeJournal(const std::wstring& path, const UpgradeRecord& expected,
                           UpgradePhase next);
// Guard the legacy-only client before ChromeMain opens profiles or starts any
// sync. Any migration reservation/core artifact blocks, including unreadable
// paths. A missing user-data tree is a normal first launch.
// Applies to both legacy and core startup. This checks only the durable
// rollback reservation; it does not establish migration or mount authority.
bool RollbackHoldAbsent(const std::wstring& user_data_directory);
bool LegacyStartupAllowed(const std::wstring& user_data_directory);

// Offline preparation after core edits: first retain and verify the complete
// current tree, then restore the old snapshot into a separate new tree. Caller
// must stop both writers and hold its lease throughout. No profile switch or
// sync rejoin is performed. Before restoration, creates a durable external
// .data-core-rejoin hold that cooperating clients refuse, even after a crash.
// This does NOT enforce offline operation in older binaries that ignore it.
// Failed/interrupted outputs are retained; there is no automatic hold release.
bool PrepareActiveRollback(const std::wstring& old_backup,
                           const std::wstring& current_tree,
                           const std::wstring& retained_current,
                           const std::wstring& restored_old);
bool PrepareRollbackCopy(const std::wstring& backup,
                         const std::wstring& destination);
#endif

}  // namespace phi_client::data_core
#endif
