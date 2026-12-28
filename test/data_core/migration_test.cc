// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#include "client/phi_data_core_migration.h"
#include <cstdio>
#include <memory>
#include <cstdlib>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif
using namespace phi_client::data_core;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
struct Host : UpgradeHost {
  UpgradePhase phase = UpgradePhase::kLegacy;
  int calls = 0, fail = 0, imports = 0, mounts = 0, backups = 0;
  bool authority = false, backup = false, lease = false;
  bool Step() { return ++calls != fail; }
  bool AcquireLease() override { lease = Step(); return lease; }
  bool QuiesceLegacy() override { CHECK(lease); return Step(); }
  bool ReadPhase(UpgradePhase* p) override { *p = phase; return Step(); }
  bool SavePhase(UpgradePhase p) override { if (!Step()) return false; phase = p; return true; }
  bool BackupAndVerify() override { ++backups; if (!Step()) return false; backup = true; return true; }
  bool VerifyBackup() override { return Step() && backup; }
  bool ImportOrResumeAndVerify() override { ++imports; CHECK(backup); authority = true; return Step(); }
  bool CoreHasAuthority() override { return Step() && authority; }
  bool MountCore() override { ++mounts; CHECK(phase == UpgradePhase::kCoreActive && authority && backup); return Step(); }
};
void PolicyTests() {
  Host gated;
  CHECK(DispatchUpgrade(true, kWindowsUpgradeValidation, &gated) == StartupStore::kLegacy);
  CHECK(DispatchUpgrade(false, kWindowsUpgradeValidation, &gated) == StartupStore::kBlocked);
  CHECK(gated.calls == 0);
  const UpgradeValidation validated{true, true, true, true};
  CHECK(DispatchUpgrade(true, validated, nullptr) == StartupStore::kBlocked);
  Host automatic;
  CHECK(DispatchUpgrade(true, validated, &automatic) == StartupStore::kCore);
  CHECK(automatic.backups == 1 && automatic.imports == 1 && automatic.mounts == 1);
  Host interrupted; interrupted.fail = 7;
  CHECK(DispatchUpgrade(true, validated, &interrupted) == StartupStore::kBlocked);
  interrupted.fail = 0;
  CHECK(DispatchUpgrade(false, validated, &interrupted) == StartupStore::kCore);
  Host success;
  CHECK(RunUpgrade(success) == UpgradeResult::kReady);
  int steps = success.calls;
  CHECK(success.backups == 1 && success.imports == 1 && success.mounts == 1);
  for (int fail = 1; fail <= steps; ++fail) {
    Host h; h.fail = fail;
    CHECK(RunUpgrade(h) == UpgradeResult::kBlocked);
    CHECK(h.mounts == (fail == steps ? 1 : 0));
    h.fail = 0;
    CHECK(RunUpgrade(h) == UpgradeResult::kReady);
  }
  Host resumed;
  resumed.phase = UpgradePhase::kCoreActive; resumed.backup = true;
  CHECK(RunUpgrade(resumed) == UpgradeResult::kBlocked); // journal is not authority
  CHECK(resumed.mounts == 0);
  resumed.authority = true; resumed.backup = false;
  CHECK(RunUpgrade(resumed) == UpgradeResult::kBlocked); // corrupt backup
  resumed.backup = true;
  CHECK(RunUpgrade(resumed) == UpgradeResult::kReady);
  CHECK(resumed.backups == 0 && resumed.imports == 0);
  Host unknown; unknown.phase = static_cast<UpgradePhase>(42);
  CHECK(RunUpgrade(unknown) == UpgradeResult::kBlocked);
  std::printf("Policy: success, %d failure/restart boundaries, authority, backup and unknown-phase checks PASS\n", steps);
}
#ifdef _WIN32
void Put(const std::wstring& path, const std::string& text) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  CHECK(h != INVALID_HANDLE_VALUE);
  DWORD written = 0;
  CHECK(WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size());
  CHECK(FlushFileBuffers(h)); CloseHandle(h);
}
void BackupTests(const std::wstring& root) {
  CHECK(CreateDirectoryW(root.c_str(), nullptr));
  CHECK(CreateDirectoryW((root + L"\\lease").c_str(), nullptr));
  {
    AccountWriterLease first, second;
    CHECK(first.Acquire(root + L"\\lease"));
    CHECK(!second.Acquire(root + L"\\lease"));
    CHECK(!first.Acquire(root + L"\\lease"));
  }
  { AccountWriterLease again; CHECK(again.Acquire(root + L"\\lease")); }
  {
    auto live = std::make_shared<SyncWriterFence>();
    CHECK(live->Acquire(root, root + L"\\lease"));
    auto draining = live; live.reset();
    { SyncWriterFence contender; CHECK(!contender.Acquire(root, root + L"\\lease")); }
    draining.reset();
    { SyncWriterFence successor; CHECK(successor.Acquire(root, root + L"\\lease")); }
    CHECK(CreateDirectoryW((root + L"\\PhiDataCoreMigration").c_str(), nullptr));
    { SyncWriterFence blocked; CHECK(!blocked.Acquire(root, root + L"\\lease")); }
    CHECK(RemoveDirectoryW((root + L"\\PhiDataCoreMigration").c_str()));
  }
  std::wstring src = root + L"\\source", dst = root + L"\\backup";
  CHECK(CreateDirectoryW(src.c_str(), nullptr));
  CHECK(CreateDirectoryW((src + L"\\localDB").c_str(), nullptr));
  CHECK(CreateDirectoryW((src + L"\\empty").c_str(), nullptr));
  Put(src + L"\\localDB\\store.sqlite", std::string(200000, 'a'));
  Put(src + L"\\localDB\\store.sqlite-wal", "uncheckpointed work");
  Put(src + L"\\恢复.json", "session work");
  CHECK(!CreateVerifiedBackup(src, src + L"\\nested"));
  // Win32 truncates at NUL; reject before creating even a partial envelope.
  std::wstring nul_dst = root + L"\\nul-destination";
  nul_dst.push_back(L'\0'); nul_dst += L"\\hidden";
  CHECK(!CreateVerifiedBackup(src, nul_dst));
  CHECK(GetFileAttributesW((root + L"\\nul-destination").c_str()) == INVALID_FILE_ATTRIBUTES);
  std::wstring nul_src = src; nul_src.push_back(L'\0'); nul_src += L"\\hidden";
  CHECK(!CreateVerifiedBackup(nul_src, root + L"\\nul-source-backup"));
  CHECK(GetFileAttributesW((root + L"\\nul-source-backup").c_str()) == INVALID_FILE_ATTRIBUTES);
  // Drive root contains the requested destination even though its normalized
  // spelling already ends in a separator. Refuse before enumerating it.
  CHECK(!CreateVerifiedBackup(root.substr(0, 3), root + L"\\root-backup"));
  CHECK(GetFileAttributesW((root + L"\\root-backup").c_str()) == INVALID_FILE_ATTRIBUTES);
  HANDLE writer = CreateFileW((src + L"\\恢复.json").c_str(), GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK(writer != INVALID_HANDLE_VALUE);
  CHECK(!CreateVerifiedBackup(src, dst)); CloseHandle(writer);
  AccountWriterLease source_lease; CHECK(source_lease.Acquire(src));
  CHECK(CreateVerifiedBackup(src, dst));
  CHECK(CreateVerifiedBackup(src, root + L"-drive-backup"));
  CHECK(VerifyBackup(root + L"-drive-backup"));
  CHECK(VerifyBackup(dst));
  CHECK(!CreateVerifiedBackup(src, dst)); // immutable destination
  Put(dst + L"\\payload\\恢复.json", "changed");
  CHECK(!VerifyBackup(dst));
  Put(dst + L"\\payload\\恢复.json", "session work");
  CHECK(VerifyBackup(dst));
  Put(dst + L"\\payload\\extra", "unexpected");
  CHECK(!VerifyBackup(dst));
  CHECK(DeleteFileW((dst + L"\\payload\\extra").c_str()));
  CHECK(VerifyBackup(dst));
  CHECK(DeleteFileW((dst + L"\\payload\\localDB\\store.sqlite-wal").c_str()));
  CHECK(!VerifyBackup(dst));
  CHECK(CreateDirectoryW((root + L"\\interrupted").c_str(), nullptr));
  CHECK(!VerifyBackup(root + L"\\interrupted"));
  CHECK(!CreateVerifiedBackup(src, root + L"\\interrupted"));
  // Rollback data still verifies against its original source snapshot.
  CHECK(CreateVerifiedBackup(src, root + L"\\second"));
  CHECK(VerifyBackup(root + L"\\second"));
  CHECK(PrepareRollbackCopy(root + L"\\second", root + L"\\rollback"));
  CHECK(VerifyBackup(root + L"\\rollback"));
  CHECK(!PrepareRollbackCopy(root + L"\\second", root + L"\\rollback"));
  CHECK(!PrepareRollbackCopy(dst, root + L"\\corrupt-rollback"));
  CHECK(VerifyBackup(root + L"\\second"));
  Put(src + L"\\new-core-work", "new-generation-work");
  CHECK(PrepareActiveRollback(root + L"\\second", src, root + L"\\retained-core", root + L"\\active-rollback"));
  std::wstring nul_restore = root + L"\\nul-restore";
  nul_restore.push_back(L'\0'); nul_restore += L"\\hidden";
  CHECK(!PrepareActiveRollback(root + L"\\second", src, root + L"\\other-retention", nul_restore));
  CHECK(GetFileAttributesW((root + L"\\other-retention").c_str()) == INVALID_FILE_ATTRIBUTES);
  CHECK(GetFileAttributesW((root + L"\\nul-restore").c_str()) == INVALID_FILE_ATTRIBUTES);
  CHECK(!PrepareActiveRollback(root + L"\\second",src,root + L"\\retained-core",src));
  CHECK(!PrepareActiveRollback(root + L"\\second",src,root + L"\\retained-core",src + L"\\nested"));
  CHECK(GetFileAttributesW((src + L".data-core-rejoin").c_str())==INVALID_FILE_ATTRIBUTES);
  // The hold itself must not coincide with or be nested in another root.
  // Reject before creating retention, even when the four copy roots differ.
  const auto hold_parent = root + L"\\hold-parent";
  CHECK(CreateDirectoryW(hold_parent.c_str(), nullptr));
  const auto overlapping_restore = hold_parent + L"\\old";
  const auto overlapping_current = overlapping_restore + L".data-core-rejoin";
  CHECK(CreateDirectoryW(overlapping_current.c_str(), nullptr));
  Put(overlapping_current + L"\\evidence", "untouched");
  CHECK(!PrepareActiveRollback(root + L"\\second", overlapping_current,
      root + L"\\overlap-retention", overlapping_restore));
  CHECK(GetFileAttributesW((root + L"\\overlap-retention").c_str())==INVALID_FILE_ATTRIBUTES);
  CHECK(GetFileAttributesW((overlapping_current + L"\\evidence").c_str())!=INVALID_FILE_ATTRIBUTES);
  const auto inside_hold = overlapping_current + L"\\live";
  CHECK(CreateDirectoryW(inside_hold.c_str(), nullptr));
  CHECK(!PrepareActiveRollback(root + L"\\second", inside_hold,
      root + L"\\nested-hold-retention", overlapping_restore));
  CHECK(GetFileAttributesW((root + L"\\nested-hold-retention").c_str())==INVALID_FILE_ATTRIBUTES);
  // The hold must be beside the canonical restore envelope, not inside a
  // spelling with a trailing separator or a dot component.
  CHECK(CreateDirectoryW((root + L"\\path-alias").c_str(), nullptr));
  const auto canonical_restore = root + L"\\canonical-restore";
  const auto spelled_restore = root + L"\\path-alias\\..\\canonical-restore\\";
  CHECK(PrepareActiveRollback(root + L"\\second", src,
      root + L"\\canonical-retention", spelled_restore));
  CHECK(VerifyBackup(canonical_restore));
  CHECK(!RollbackHoldAbsent(canonical_restore + L"\\payload"));
  CHECK(GetFileAttributesW((canonical_restore + L".data-core-rejoin").c_str())!=INVALID_FILE_ATTRIBUTES);
  CHECK(!LegacyStartupAllowed(root + L"\\active-rollback\\payload"));
  CHECK(!RollbackHoldAbsent(root + L"\\active-rollback\\payload"));
  {SyncWriterFence restored;CHECK(!restored.Acquire(root + L"\\active-rollback\\payload",root + L"\\active-rollback\\payload"));}
  CHECK(PrepareActiveRollback(root + L"\\second", src, root + L"\\retained-core", root + L"\\active-rollback"));
  CHECK(VerifyBackup(root + L"\\retained-core"));
  CHECK(GetFileAttributesW((root + L"\\active-rollback\\payload\\new-core-work").c_str()) == INVALID_FILE_ATTRIBUTES);
  // Resume after retention committed but before the old restore was created.
  CHECK(CreateVerifiedBackup(src, root + L"\\retained-before-interrupt"));
  CHECK(PrepareActiveRollback(root + L"\\second", src, root + L"\\retained-before-interrupt", root + L"\\resumed-old"));
  CHECK(!LegacyStartupAllowed(root + L"\\resumed-old\\payload"));
  // Simulate death after the reservation, before restore creates a payload.
  CHECK(EnsureControlDirectory(root + L"\\held-before-copy.data-core-rejoin"));
  CHECK(!LegacyStartupAllowed(root + L"\\held-before-copy\\payload"));
  CHECK(PrepareActiveRollback(root + L"\\second",src,root + L"\\retained-before-interrupt",root + L"\\held-before-copy"));
  CHECK(VerifyBackup(root + L"\\held-before-copy") && !LegacyStartupAllowed(root + L"\\held-before-copy\\payload"));
  CHECK(CreateDirectoryW((root + L"\\partial-retention").c_str(), nullptr));
  Put(root + L"\\partial-retention\\evidence", "interrupted copy");
  CHECK(!PrepareActiveRollback(root + L"\\second", src, root + L"\\partial-retention", root + L"\\never-restored"));
  CHECK(GetFileAttributesW((root + L"\\partial-retention\\evidence").c_str()) != INVALID_FILE_ATTRIBUTES);
  Put(src + L"\\new-core-work", "later-work");
  CHECK(!PrepareActiveRollback(root + L"\\second", src, root + L"\\retained-core", root + L"\\active-rollback"));
  CHECK(VerifyBackup(root + L"\\retained-core"));
  std::puts("Windows backup: WAL, Unicode, empty directories, writer exclusion, corruption, extra/missing files, interrupted/unsealed backup PASS");
}
void JournalTests(const std::wstring& root) {
  const auto journal = root + L"\\upgrade.journal";
  UpgradeRecord first; first.attempt[0] = 42; first.backup_directory = root + L"\\second";
  UpgradeRecord read;
  CHECK(!ReadUpgradeJournal(journal, &read));
  CHECK(CreateUpgradeJournal(root + L".journal", first));
  CHECK(ReadUpgradeJournal(root + L".journal", &read));
  CHECK(DeleteFileW((root + L".journal").c_str()));
  CHECK(CreateUpgradeJournal(journal, first));
  CHECK(!CreateUpgradeJournal(journal, first));
  CHECK(ReadUpgradeJournal(journal, &read) && read.attempt == first.attempt);
  CHECK(!AdvanceUpgradeJournal(journal, first, UpgradePhase::kCoreActive));
  CHECK(AdvanceUpgradeJournal(journal, first, UpgradePhase::kBackupVerified));
  CHECK(!AdvanceUpgradeJournal(journal, first, UpgradePhase::kBackupVerified));
  CHECK(ReadUpgradeJournal(journal, &read));
  CHECK(read.phase == UpgradePhase::kBackupVerified);
  CHECK(AdvanceUpgradeJournal(journal, read, UpgradePhase::kImporting));
  CHECK(ReadUpgradeJournal(journal, &read));
  CHECK(AdvanceUpgradeJournal(journal, read, UpgradePhase::kCoreActive));
  CHECK(ReadUpgradeJournal(journal, &read) && read.phase == UpgradePhase::kCoreActive);
  // Simulate interruption in a next record: never interpret a torn suffix as
  // a missing journal or fall back to a previous writer phase.
  HANDLE h = CreateFileW(journal.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK(h != INVALID_HANDLE_VALUE);
  LARGE_INTEGER size; CHECK(GetFileSizeEx(h, &size));
  std::string full(static_cast<size_t>(size.QuadPart), '\0'); DWORD got = 0;
  CHECK(ReadFile(h, full.data(), static_cast<DWORD>(full.size()), &got, nullptr) && got == full.size());
  CloseHandle(h);
  for (size_t n : {size_t(0), size_t(1), size_t(17), full.size() - 1}) {
    Put(root + L"\\torn.journal", full.substr(0, n));
    CHECK(!ReadUpgradeJournal(root + L"\\torn.journal", &read));
    CHECK(!CreateUpgradeJournal(root + L"\\torn.journal", first));
  }
  full.back() ^= 1; Put(root + L"\\corrupt.journal", full);
  CHECK(!ReadUpgradeJournal(root + L"\\corrupt.journal", &read));
  CHECK(LegacyStartupAllowed(root));
  CHECK(CreateDirectoryW((root + L"\\PhiDataCoreMigration").c_str(), nullptr));
  CHECK(!LegacyStartupAllowed(root));
  CHECK(RemoveDirectoryW((root + L"\\PhiDataCoreMigration").c_str()));
  CHECK(CreateDirectoryW((root + L"\\Phi").c_str(), nullptr));
  CHECK(CreateDirectoryW((root + L"\\Phi\\users").c_str(), nullptr));
  CHECK(CreateDirectoryW((root + L"\\Phi\\users\\default-account-id").c_str(), nullptr));
  CHECK(LegacyStartupAllowed(root));
  CHECK(CreateDirectoryW((root + L"\\Phi\\users\\default-account-id\\dataCore").c_str(), nullptr));
  CHECK(!LegacyStartupAllowed(root));
  std::puts("Windows journal: monotonic CAS, identity, torn/corrupt recovery and pre-Chrome startup fence PASS");
}
struct DiskKernel : UpgradeKernel {
  bool ready = false, authority = false;
  int imports = 0, mounts = 0;
  std::array<unsigned char, 16> attempt{};
  std::shared_ptr<AccountWriterLease> mounted_fence;
  bool QuiesceAllLegacyWriters() override { return !mounted_fence; }
  bool ImportVerifiedBackup(const std::wstring& payload,
                            const std::array<unsigned char, 16>& id) override {
    CHECK(GetFileAttributesW((payload + L"\\legacy.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    if (imports++) CHECK(id == attempt);
    attempt = id; authority = ready; return ready;
  }
  bool HasCoreAuthority(const std::wstring&, const std::array<unsigned char,16>&) override { return authority; }
  bool Mount(std::shared_ptr<AccountWriterLease> fence) override {
    ++mounts; mounted_fence = std::move(fence); return true;
  }
};
void ConcreteHostTests(const std::wstring& root) {
  const auto source = root + L"\\auto-user", backup = root + L"\\auto-backup";
  CHECK(CreateDirectoryW(source.c_str(), nullptr)); Put(source + L"\\legacy.txt", "old signed-in fixture bytes");
  CHECK(CreateDirectoryW((source + L"\\Phi").c_str(), nullptr));
  CHECK(CreateDirectoryW((source + L"\\Phi\\users").c_str(), nullptr));
  // Interrupt after the backup phase, then simulate an old client edit.
  const auto stale = root + L"\\stale", snapshot = root + L"\\snapshot";
  CHECK(CreateDirectoryW(stale.c_str(), nullptr));
  Put(stale + L"\\legacy.txt", "before");
  DiskKernel changed;
  changed.ready = true;
  {
    WindowsUpgradeHost first(stale, snapshot, changed);
    UpgradePhase phase;
    CHECK(first.AcquireLease() && first.QuiesceLegacy() && first.ReadPhase(&phase));
    CHECK(first.BackupAndVerify() && first.SavePhase(UpgradePhase::kBackupVerified));
  }
  Put(stale + L"\\legacy.txt", "edited");
  {
    WindowsUpgradeHost retry(stale, snapshot, changed);
    CHECK(RunUpgrade(retry) == UpgradeResult::kBlocked);
    CHECK(!changed.imports && !changed.mounts && VerifyBackup(snapshot));
    UpgradeRecord saved;
    CHECK(ReadUpgradeJournal(stale + L".data-core-upgrade\\upgrade.journal", &saved));
    CHECK(saved.phase == UpgradePhase::kBackupVerified);
  }
  DiskKernel kernel;
  {
    WindowsUpgradeHost live(source, backup, kernel);
    CHECK(!live.RemountActive() && kernel.imports == 0);
    WindowsUpgradeHost ancestor(source, root, kernel);
    CHECK(!ancestor.AcquireLease());
    CHECK(GetFileAttributesW((source + L".data-core-upgrade").c_str()) == INVALID_FILE_ATTRIBUTES);
  }
  {
    WindowsUpgradeHost h(source, backup, kernel);
    CHECK(RunUpgrade(h) == UpgradeResult::kBlocked);
    CHECK(kernel.imports == 1 && kernel.mounts == 0);
    CHECK(VerifyBackup(backup) && !LegacyStartupAllowed(source));
    CHECK(LegacyStartupAllowed(backup + L"\\payload"));
  }
  UpgradeRecord record;
  CHECK(ReadUpgradeJournal(source + L".data-core-upgrade\\upgrade.journal", &record));
  CHECK(record.phase == UpgradePhase::kImporting && record.attempt == kernel.attempt);
  kernel.ready = true;
  {
    WindowsUpgradeHost live(source, backup, kernel);
    CHECK(!live.RemountActive() && kernel.imports == 1);
  }
  {
    WindowsUpgradeHost resumed(source, backup, kernel);
    CHECK(RunUpgrade(resumed) == UpgradeResult::kReady);
  }
  // The real filesystem lease outlives the dispatcher while the kernel worker
  // retains it. The mock proves ownership, not real core activation or sync.
  { AccountWriterLease other; CHECK(!other.Acquire(source)); }
  CHECK(kernel.imports == 2 && kernel.mounts == 1);
  kernel.mounted_fence.reset();
  {
    WindowsUpgradeHost active(source, backup, kernel);
    CHECK(active.RemountActive());
    CHECK(kernel.imports == 2);
  }
  kernel.mounted_fence.reset();
  // A completed core journal must not bypass a rollback reservation. This
  // prevents reopening stale core authority beside an older-browser writer.
  CHECK(CreateDirectoryW((source + L".data-core-rejoin").c_str(), nullptr));
  CHECK(!RollbackHoldAbsent(source) && !LegacyStartupAllowed(source));
  {
    WindowsUpgradeHost held_active(source, backup, kernel);
    CHECK(RunUpgrade(held_active) == UpgradeResult::kBlocked);
    CHECK(kernel.mounts == 2 && kernel.imports == 2);
  }
  CHECK(RemoveDirectoryW((source + L".data-core-rejoin").c_str()));
  CHECK(RollbackHoldAbsent(source));
  const auto late = source + L"\\Phi\\users\\late";
  const auto supplemental = source + L".data-core-upgrade\\account-late";
  CHECK(CreateDirectoryW(late.c_str(), nullptr));
  CHECK(CreateDirectoryW((late + L"\\localDB").c_str(), nullptr));
  CHECK(!WindowsUpgradeHost(source, backup, kernel).RemountActive(L"late", true));
  Put(late + L"\\localDB\\LocalStore.sqlite", "synthetic later account");
  CHECK(!WindowsUpgradeHost(source, backup, kernel).RemountActive(L"late"));
  CHECK(GetFileAttributesW(supplemental.c_str()) == INVALID_FILE_ATTRIBUTES);
  CHECK(WindowsUpgradeHost(source, backup, kernel).RemountActive(L"late", true));
  kernel.mounted_fence.reset();
  CHECK(VerifyBackup(supplemental) && VerifyBackup(backup));
  CHECK(!WindowsUpgradeHost(source, backup, kernel).RemountActive(L"late", true));
  CHECK(CreateDirectoryW((late + L"\\dataCore").c_str(), nullptr));
  CHECK(WindowsUpgradeHost(source, backup, kernel).RemountActive(L"late"));
  kernel.mounted_fence.reset();
  Put(supplemental + L"\\payload\\legacy.txt", "corrupt");
  CHECK(!WindowsUpgradeHost(source, backup, kernel).RemountActive(L"late"));
  CHECK(kernel.imports == 3 && VerifyBackup(backup));
  std::puts("PASS late account cold-only seal, replay refusal and corrupt supplement");
  const auto partial = root + L"\\partial-user", failed = root + L"\\partial-backup";
  CHECK(CreateDirectoryW(partial.c_str(), nullptr)); Put(partial + L"\\legacy.txt", "unchanged");
  CHECK(CreateDirectoryW(failed.c_str(), nullptr)); Put(failed + L"\\interrupted.txt", "retain me");
  DiskKernel blocked;
  for(int i=0;i<2;++i) {
    WindowsUpgradeHost h(partial, failed, blocked);
    CHECK(RunUpgrade(h) == UpgradeResult::kBlocked && blocked.imports == 0);
    CHECK(GetFileAttributesW((failed + L"\\interrupted.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
  }
  const auto sealed = root + L"\\sealed-user", sealed_backup = root + L"\\sealed-backup";
  CHECK(CreateDirectoryW(sealed.c_str(), nullptr)); Put(sealed + L"\\legacy.txt", "complete before phase append");
  CHECK(CreateVerifiedBackup(sealed, sealed_backup));
  DiskKernel sealed_kernel; sealed_kernel.ready = true;
  {
    WindowsUpgradeHost h(sealed, sealed_backup, sealed_kernel);
    CHECK(RunUpgrade(h) == UpgradeResult::kReady);
  }
  sealed_kernel.mounted_fence.reset();
  {
    WindowsUpgradeHost wrong(sealed, root + L"\\another-backup", sealed_kernel);
    CHECK(RunUpgrade(wrong) == UpgradeResult::kBlocked);
  }
  // Losing the user tree must not make its external reservation invisible.
  const auto missing = root + L"\\missing-user";
  CHECK(CreateDirectoryW((missing + L".data-core-upgrade").c_str(), nullptr));
  CHECK(!LegacyStartupAllowed(missing));
  std::puts("Concrete Windows host: persisted attempt/resume, immutable backup, mounted lease lifetime, active reopen and partial-backup refusal PASS");
}
int wmain(int argc, wchar_t** argv) {
  if(argc==2 && std::wstring(argv[1])==L"--identity-refused") {
    SyncIdentityLease identity;
    return identity.Acquire("synthetic-test-backend","synthetic-test-account")?2:0;
  }
  if(argc==2 && (std::wstring(argv[1])==L"--identity-crash" ||
                 std::wstring(argv[1])==L"--identity-available")) {
    SyncIdentityLease identity;
    CHECK(identity.Acquire("synthetic-test-backend","synthetic-test-account"));
    {SyncIdentityLease duplicate;CHECK(!duplicate.Acquire("synthetic-test-backend","synthetic-test-account"));}
    {SyncIdentityLease other;CHECK(other.Acquire("another-test-backend","synthetic-test-account"));}
    {SyncIdentityLease other;CHECK(other.Acquire("synthetic-test-backend","another-test-account"));}
    wchar_t executable[32768];
    const DWORD length=GetModuleFileNameW(nullptr,executable,32768);
    CHECK(length>0 && length<32768);
    std::wstring command=L"\""+std::wstring(executable,length)+L"\" --identity-refused";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    CHECK(CreateProcessW(executable,command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&process));
    CHECK(WaitForSingleObject(process.hProcess,15000)==WAIT_OBJECT_0);
    DWORD exit_code=99;CHECK(GetExitCodeProcess(process.hProcess,&exit_code) && exit_code==0);
    CloseHandle(process.hThread);CloseHandle(process.hProcess);
    std::puts("PASS identity lease: same account excluded across directories, backend/account separation");
    if(std::wstring(argv[1])==L"--identity-crash"){std::fflush(stdout);ExitProcess(77);}
    return 0;
  }
  if (argc == 6 && std::wstring(argv[1]) == L"--active-rollback") {
    AccountWriterLease lease;
    return lease.Acquire(argv[3]) &&
        PrepareActiveRollback(argv[2], argv[3], argv[4], argv[5]) ? 0 : 2;
  }
  if (argc == 4 && std::wstring(argv[1]) == L"--backup")
    return CreateVerifiedBackup(argv[2], argv[3]) ? 0 : 2;
  if (argc == 4 && std::wstring(argv[1]) == L"--restore")
    return PrepareRollbackCopy(argv[2], argv[3]) ? 0 : 2;
  if (argc == 3 && std::wstring(argv[1]) == L"--verify")
    return VerifyBackup(argv[2]) ? 0 : 2;
  if (argc == 3 && std::wstring(argv[1]) == L"--legacy-startup")
    return LegacyStartupAllowed(argv[2]) ? 0 : 2;
  PolicyTests(); CHECK(argc == 2); BackupTests(argv[1]); JournalTests(argv[1]); ConcreteHostTests(argv[1]); return 0;
}
#else
int main() { PolicyTests(); }
#endif
