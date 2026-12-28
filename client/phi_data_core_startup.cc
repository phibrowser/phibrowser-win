// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_startup.h"
#include "client/phi_data_core_guest_merge.h"
#include "client/phi_data_core_startup_fence.h"
#include "client/phi_data_core_linked_package.h"
#include "client/phi_account_storage.h"
#include "client/phi_auth.h"
#include "client/phi_file_io.h"
#include "base/json/json_writer.h"
#include "client/phi_data_core_trace.h"
#include "base/json/json_reader.h"
#include "base/strings/utf_string_conversions.h"
#if defined(PHI_DATA_CORE_LINKED)
#include "client/phi_data_core_offline_rows.h"
#include "client/phi_data_core_offline_settings.h"
#include "client/phi_theme.h"
#include "base/base64.h"
#endif
#include <windows.h>
#include <dpapi.h>
#include <bcrypt.h>
namespace phi_client::data_core {
namespace {
std::optional<BrowserHost::Upgrade> production;
bool guest_writer=false;
std::optional<std::string> Read(const std::wstring& path,bool missing_ok=false){
  if(path.size()<4 || path[1]!=L':' || path[2]!=L'\\' || path.find(L':',2)!=std::wstring::npos)return {};
  for(size_t i=3;i<path.size();++i)if(path[i]==L'\\'){
    const auto flags=GetFileAttributesW(path.substr(0,i).c_str());
    if(flags==INVALID_FILE_ATTRIBUTES || !(flags&FILE_ATTRIBUTE_DIRECTORY) || (flags&FILE_ATTRIBUTE_REPARSE_POINT))return {};
  }
  HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
  if(file==INVALID_HANDLE_VALUE)return missing_ok && GetLastError()==ERROR_FILE_NOT_FOUND ? std::optional<std::string>("") : std::nullopt;
  BY_HANDLE_FILE_INFORMATION info{};LARGE_INTEGER size{};std::optional<std::string> result;
  if(GetFileInformationByHandle(file,&info) && !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) &&
      GetFileSizeEx(file,&size) && size.QuadPart>0 && size.QuadPart<=4*1024*1024){
    std::string bytes(static_cast<size_t>(size.QuadPart),'\0');DWORD n=0;
    if(ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr) && n==bytes.size())result=std::move(bytes);
  }
  CloseHandle(file);return result;
}
}
static std::optional<BrowserHost::Upgrade> InspectSession(
    const std::wstring& root, bool* pending_onboarding) {
  if (pending_onboarding) *pending_onboarding = false;
  auto blob=Read(root+L"\\PhiAuth.dat");if(!blob)return {};
  DATA_BLOB in{static_cast<DWORD>(blob->size()),reinterpret_cast<BYTE*>(blob->data())},plain{};
  if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain))return {};
  auto auth=base::JSONReader::ReadDict(std::string_view(reinterpret_cast<char*>(plain.pbData),plain.cbData),base::JSON_PARSE_RFC);
  SecureZeroMemory(plain.pbData,plain.cbData);LocalFree(plain.pbData);
  if(!auth)return {};
  auto* user=auth->FindDict("user");const auto* subject=user?user->FindString("sub"):nullptr;
  const auto* refresh=auth->FindString("refreshToken");
  if(!subject || subject->empty() || subject->size()>4096 || subject->find('\0')!=std::string::npos ||
      ((!refresh || refresh->empty()) && !auth->FindBool("reauthRequired").value_or(false)))return {};
  const std::string account=*subject;
  // Do not retain decrypted token bytes in the startup plan.
  if(auto* token=auth->FindString("refreshToken"))SecureZeroMemory(token->data(),token->size());
  auth.reset();
  const auto directory=PhiAccountDirPath(root,account);
  auto defaults_bytes=Read(directory+L"\\defaults\\account_defaults.json");if(!defaults_bytes)return {};
  auto defaults=base::JSONReader::ReadDict(*defaults_bytes,base::JSON_PARSE_RFC);
  if (!defaults) return {};
  const auto phase = defaults->FindInt(kDefaultsLoginPhase);
  if (!phase || *phase < 0 || *phase > 6) return {};
  if (*phase < 6) {
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
    if (account != "synthetic|user" && account != "synthetic|second") return {};
#endif
    // Only an explicit in-progress phase can resume on an artifact-free
    // legacy tree. Missing files and failed DPAPI reads remain ambiguous.
    if (pending_onboarding) *pending_onboarding = true;
    return {};
  }
  // A complete signed-in account wins over the guest preference, exactly as
  // PhiDataAccountFor. Guest/fresh/onboarding paths remain explicitly gated.
  BrowserHost::Upgrade upgrade;upgrade.user_data=root;upgrade.backup=root+L".data-core-backup-v1";
  upgrade.request.backend_identity=PhiAuth::SyncBaseUrl();upgrade.request.account_storage_id=account;
  upgrade.request.control_directory=base::WideToUTF8(directory+L"\\dataCore");upgrade.request.data_file="data.sqlite";
  if(BCryptGenRandom(nullptr,upgrade.proposed_target.data(),16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return {};
  upgrade.validation=kWindowsUpgradeValidation;return upgrade;
}
std::optional<BrowserHost::Upgrade> DiscoverSignedInUpgrade(
    const std::wstring& root) {
  return InspectSession(root, nullptr);
}
namespace {
// The original sealed payload and the core-era retention are never launched.
// Build a third, disposable copy. The older client ignores our external hold,
// so also use its own reconfiguration journal and remove refresh capability.
bool StageOfflineSnapshot(const std::wstring& previous,
                          const BrowserHost::Upgrade& live, bool supplemental,
                          const UpgradeRecord& record, const std::wstring& retained) {
  const auto& subject = live.request.account_storage_id;
  const auto staging = previous + L".data-core-rejoin\\offline.pending";
  const auto target = previous + L"\\offline";
  if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES ||
      GetLastError() != ERROR_FILE_NOT_FOUND ||
      !PrepareRollbackCopy(previous, staging))
    return false;
  const auto copy = staging + L"\\payload";
  auto signed_in = DiscoverSignedInUpgrade(copy);
  if (!signed_in) return false;
  if (signed_in->request.account_storage_id != subject) {
#if defined(PHI_DATA_CORE_LINKED)
    // An original sibling shares the primary's device snapshot. The first-
    // mount reservation is only a hint. Action 3 recaptures the account
    // from the exact snapshot and checks its export seal, source digest,
    // migration UUID and backend/raw subject against active control state.
    // Opening a kernel lock or SQLite must never touch either sealed tree.
    const auto proof = previous + L".data-core-rejoin\\identity";
    if (supplemental || record.phase != UpgradePhase::kCoreActive ||
        !PrepareRollbackCopy(retained, proof)) return false;
    const auto dir = PhiAccountDirPath(proof + L"\\payload", subject) + L"\\dataCore";
    WindowsKernelBridge kernel(&phi_windows_import_abi_version_v1, &phi_windows_import_v1,
        live.request.backend_identity, subject, base::WideToUTF8(dir),
        live.proposed_target, []{return true;}, {});
    if (!kernel.HasCoreAuthority(copy, record.attempt) ||
        !VerifyBackup(staging) || !VerifyBackup(retained)) return false;
#else
    return false;
#endif
  }

  base::DictValue user, auth;
  user.Set("sub", subject);
  auth.Set("user", std::move(user));
  auth.Set("reauthRequired", true);
  std::string plain;
  if (!base::JSONWriter::Write(auth, &plain)) return false;
  DATA_BLOB input{static_cast<DWORD>(plain.size()),
                  reinterpret_cast<BYTE*>(plain.data())}, encrypted{};
  if (!CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &encrypted)) return false;
  const std::string blob(reinterpret_cast<char*>(encrypted.pbData), encrypted.cbData);
  LocalFree(encrypted.pbData);
  const auto login = copy + L"\\PhiAuth.dat";
  if (!PhiWriteFileAtomic(login, blob) || Read(login) != blob) return false;

  auto selected = DiscoverSignedInUpgrade(copy);
  if (!selected || selected->request.account_storage_id != subject) return false;
  const auto users = copy + L"\\Phi\\users";
  WIN32_FIND_DATAW entry{};
  HANDLE search = FindFirstFileW((users + L"\\*").c_str(), &entry);
  if (search == INVALID_HANDLE_VALUE) return false;
  bool ok = true;
  do {
    const std::wstring name = entry.cFileName;
    if (name == L"." || name == L"..") continue;
    const auto dir = users + L"\\" + name;
    const auto sync = dir + L"\\sync";
    if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !EnsureControlDirectory(sync)) {
      ok = false;
      break;
    }
    const auto core = dir + L"\\dataCore";
    const auto attrs = GetFileAttributesW(core.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
      // A later account's baseline can contain already migrated siblings.
      // Quarantine only their disposable copies outside the launch tree.
      if (!supplemental || name == base::UTF8ToWide(PhiAccountDirName(subject)) ||
          !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
          !MoveFileExW(core.c_str(), (staging + L"\\held-" + name).c_str(),
                       MOVEFILE_WRITE_THROUGH)) {
        ok = false;
        break;
      }
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
      ok = false;
      break;
    }
    const auto marker = sync + L"\\marker.json";
    auto bytes = Read(marker, true);
    if (!bytes) { ok = false; break; }
    base::DictValue journal;
    if (!bytes->empty()) {
      auto parsed = base::JSONReader::ReadDict(*bytes, base::JSON_PARSE_RFC);
      if (!parsed || parsed->FindInt("formatVersion") != 1 ||
          parsed->Find("resetOperationId") ||
          (parsed->Find("removalPending") && parsed->FindBool("removalPending") != false)) {
        ok = false;
        break;
      }
      journal = std::move(*parsed);
    }
    journal.Set("formatVersion", 1);
    journal.Set("requiresReconfiguration", true);
    std::string encoded;
    if (!base::JSONWriter::Write(journal, &encoded) ||
        !PhiWriteFileAtomic(marker, encoded) || Read(marker) != encoded ||
        !PhiRemoveFileIfPresent(sync + L"\\device_key.dat")) {
      ok = false;
      break;
    }
  } while (FindNextFileW(search, &entry));
  ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
  FindClose(search);
  return ok && VerifyBackup(previous) && !RollbackHoldAbsent(target) &&
         MoveFileExW(copy.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH);
}
}  // namespace

namespace {
#if defined(PHI_DATA_CORE_LINKED)
// Work only on the already held, private edited view. Keep all excluded
// folders outside the launch root and never swap files under a writer.
bool IsolateOfflineAccount(const std::wstring& view, const std::wstring& scratch,
                           const std::wstring& folder, const std::wstring& control) {
  const auto users=view+L"\\Phi\\users";
  const auto states=view+L"\\Phi\\syncstate";
  const auto held=scratch+L"\\other-users";
  const auto cursors=scratch+L"\\other-cursors";
  if (!MoveFileExW(users.c_str(),held.c_str(),MOVEFILE_WRITE_THROUGH) ||
      !EnsureControlDirectory(users) ||
      !MoveFileExW((held+L"\\"+folder).c_str(),(users+L"\\"+folder).c_str(),
                   MOVEFILE_WRITE_THROUGH)) return false;
  if (GetFileAttributesW(states.c_str())!=INVALID_FILE_ATTRIBUTES) {
    if (!MoveFileExW(states.c_str(),cursors.c_str(),MOVEFILE_WRITE_THROUGH) ||
        !EnsureControlDirectory(states)) return false;
    const auto leaf=L"\\"+folder+L".json";
    if (!MoveFileExW((cursors+leaf).c_str(),(states+leaf).c_str(),MOVEFILE_WRITE_THROUGH) &&
        GetLastError()!=ERROR_FILE_NOT_FOUND) return false;
  } else if (GetLastError()!=ERROR_FILE_NOT_FOUND) return false;

  const auto prefs=view+L"\\PhiPreferences.json";
  const auto defaults=users+L"\\"+folder+L"\\defaults\\account_defaults.json";
  auto shared=Read(prefs,true), account=Read(defaults);
  if (!shared || !account) return false;
  auto settings=base::JSONReader::ReadDict(shared->empty()?"{}":*shared,base::JSON_PARSE_RFC);
  auto local=base::JSONReader::ReadDict(*account,base::JSON_PARSE_RFC);
  if (!settings || !local) return false;
  base::DictValue side;
  sqlite3* db=nullptr;
  const auto path=base::WideToUTF8(control+L"\\data.sqlite");
  bool ok=sqlite3_open_v2(path.c_str(),&db,SQLITE_OPEN_READONLY,nullptr)==SQLITE_OK &&
      offline::ReadSettings(db,[&](const offline::Setting& s,const std::string& space) {
        side.Set(s.key+".phiSyncTs",std::to_string(s.stamp));
        side.Set(s.key+".phiSyncVal",base::Base64Encode(std::string_view(s.signature)));
        if (!space.empty()) {
          local->Set(kDefaultsDefaultSpaceId,space);
          side.Set(s.key+".mirror",s.text);
        } else if (s.key=="PhiCurrentThemeId" && s.text=="default") {
          settings->Set(s.key,"pure");
          side.Set(s.key+".phiSyncHeld","default");
          side.Set(s.key+".phiSyncHeldLocal","pure");
        } else if (s.kind==3) {
          if (s.key=="PhiCurrentThemeId" && PhiThemeById(s.text).id!=s.text) return false;
          settings->Set(s.key,s.text);
        } else if (s.kind==2) settings->Set(s.key,static_cast<int>(s.number));
        else settings->Set(s.key,s.number!=0);
        return true;
      });
  if (sqlite3_close(db)!=SQLITE_OK || !ok) return false;
  auto write=[](const std::wstring& file,const base::DictValue& dict) {
    std::string bytes;
    return base::JSONWriter::Write(dict,&bytes) && PhiWriteFileAtomic(file,bytes) &&
           Read(file)==bytes;
  };
  return write(defaults,*local) && write(prefs,*settings) &&
         write(view+L"\\PhiSyncSidecars.json",side);
}

// Only Windows-owned presentation keys may cross from the selected live
// account into its offline copy. Sync-owned fields require core authority.
bool ProjectAccountPreferences(const std::wstring& input, const std::wstring& view) {
  constexpr auto suffix = L"\\defaults\\account_defaults.json";
  auto current = Read(input + suffix);
  auto baseline = Read(view + suffix);
  if (!current || !baseline) return false;
  if (*current == *baseline) return true;
  auto src = base::JSONReader::ReadDict(*current, base::JSON_PARSE_RFC);
  auto dst = base::JSONReader::ReadDict(*baseline, base::JSON_PARSE_RFC);
  if (!src || !dst || src->FindInt(kDefaultsLoginPhase) != 6 ||
      dst->FindInt(kDefaultsLoginPhase) != 6) return false;
  bool changed = false;
  if (src->Find(kDefaultsSidebarWidth)) {
    auto width = src->FindDouble(kDefaultsSidebarWidth);
    // PhiPreferences::SetSidebarWidth persists integral DIP values.
    if (!width || !(*width >= 193 && *width <= 500) ||
        *width != static_cast<int>(*width)) return false;
    if (dst->FindDouble(kDefaultsSidebarWidth) != width) {
      dst->Set(kDefaultsSidebarWidth, *width);
      changed = true;
    }
  }
  if (src->Find(kDefaultsWinSpaceSaturations)) {
    const auto* map = src->FindDict(kDefaultsWinSpaceSaturations);
    if (!map) return false;
    for (const auto [id, value] : *map) {
      if (id.empty() || !value.is_int() || value.GetInt() < 0 || value.GetInt() > 100)
        return false;
    }
    // The complete map is written together, so an explicit empty map
    // clears overrides. The final Space-reference check validates every ID.
    dst->Set(kDefaultsWinSpaceSaturations, map->Clone());
    changed = true;
  }
  if (!changed) return true;
  std::string bytes;
  return base::JSONWriter::Write(*dst, &bytes) &&
         PhiWriteFileAtomic(view + suffix, bytes) && Read(view + suffix) == bytes;
}

// A GUID match in LocalStore does not guarantee the corresponding Chromium
// profile survived in the snapshot. Never let a missing secondary directory
// silently turn into a new empty profile on first launch.
bool CheckNativeOwners(sqlite3* db, const std::wstring& view) {
  sqlite3_stmt* stmt = nullptr;
  constexpr char sql[] = R"sql(
    SELECT profileId FROM profile p WHERE profileId!='Default' AND
      (bookmarkRootGuid IS NOT NULL OR syncId IS NOT NULL OR
       EXISTS(SELECT 1 FROM space WHERE profileId=p.profileId) OR
       EXISTS(SELECT 1 FROM tab WHERE profileId=p.profileId))
  )sql";
  if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
  int rc;
  while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
    auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    if (!text) break;
    std::string name(text, sqlite3_column_bytes(stmt, 0));
    // Chromium's generated secondary folder names are Profile N.
    if (!name.starts_with("Profile ") || name.size() <= 8 || name.size() > 18 ||
        name.find_first_not_of("0123456789", 8) != std::string::npos) break;
    auto dir = view + L"\\" + base::UTF8ToWide(name);
    auto flags = GetFileAttributesW(dir.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY) ||
        (flags & FILE_ATTRIBUTE_REPARSE_POINT)) break;
    auto prefs = GetFileAttributesW((dir + L"\\Preferences").c_str());
    if (prefs == INVALID_FILE_ATTRIBUTES ||
        (prefs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) break;
  }
  sqlite3_finalize(stmt);
  return rc == SQLITE_DONE;
}

// Snapshot account defaults also point at Spaces. Publishing a deleted
// default or dangling per-Space preferences would leave the old reader
// to choose another owner. Check the actual scratch projection first.
bool CheckOfflineDefaults(const std::wstring& account, const std::wstring& view) {
  auto defaults = Read(account + L"\\defaults\\account_defaults.json");
  if (!defaults) return false;
  auto path = base::WideToUTF8(account + L"\\localDB\\LocalStore.sqlite");
  sqlite3* db = nullptr;
  sqlite3_stmt* stmt = nullptr;
  constexpr char sql[] = R"sql(
    SELECT json_type(?1)='object' AND NOT EXISTS (
      SELECT 1 FROM json_each(?1) d
      WHERE (d.key='defaultSpaceId' AND
        (d.type!='text' OR NOT EXISTS(SELECT 1 FROM space WHERE spaceId=d.value)))
      OR (d.key IN ('spaceThemeIds','spaceOverlayOpacities','winSpaceSaturations','spaceThemePalettes')
          AND (d.type!='object' OR EXISTS(
            SELECT 1 FROM json_each(d.value) p
            WHERE NOT EXISTS(SELECT 1 FROM space WHERE spaceId=p.key)))))
  )sql";
  bool ok = sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
            sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK &&
            sqlite3_bind_text(stmt, 1, defaults->data(), static_cast<int>(defaults->size()),
                              SQLITE_STATIC) == SQLITE_OK &&
            sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == 1;
  sqlite3_finalize(stmt);
  if (ok) ok = CheckNativeOwners(db, view);
  return sqlite3_close(db) == SQLITE_OK && ok;
}
// The offline reader shares this file across accounts. Only carry explicit
// device options, never an account's synced values, paths or sync sidecars.
bool ProjectDevicePreferences(const std::wstring& input, const std::wstring& view) {
  const auto path = view + L"\\PhiPreferences.json";
  auto current = Read(input + L"\\PhiPreferences.json", true);
  auto original = Read(path, true);
  if (!current || !original) return false;
  if (current->empty() || *current == *original) return true;
  auto src = base::JSONReader::ReadDict(*current, base::JSON_PARSE_RFC);
  auto dst = base::JSONReader::ReadDict(original->empty() ? "{}" : *original,
                                        base::JSON_PARSE_RFC);
  for (auto* dict : {&src, &dst}) {
    if (!*dict || ((*dict)->Find("schema") && (*dict)->FindInt("schema") != 1))
      return false;
  }
  bool changed = false;
  for (const char* key : {"restoreLastSession", "showTabPreviews",
                          "showOpenTabIndicators", "dimUnloadedTabIcons",
                          "keepPinnedTabsLoaded"}) {
    if (!src->Find(key)) continue;
    auto value = src->FindBool(key);
    auto before = dst->FindBool(key);
    if (!value || (!before && dst->Find(key))) return false;
    if (value != before) {
      dst->Set(key, *value);
      changed = true;
    }
  }
  if (!changed) return true;
  std::string bytes;
  return base::JSONWriter::Write(*dst, &bytes) &&
         PhiWriteFileAtomic(path, bytes) && Read(path) == bytes;
}
#endif
bool RecoverableJournal(const std::wstring& root, UpgradeRecord* record) {
  if (!RollbackHoldAbsent(root) ||
      !ReadUpgradeJournal(root + L".data-core-upgrade\\upgrade.journal", record) ||
      record->backup_directory != root + L".data-core-backup-v1")
    return false;
  return record->phase == UpgradePhase::kBackupVerified ||
         record->phase == UpgradePhase::kImporting ||
         record->phase == UpgradePhase::kCoreActive;
}
std::optional<std::wstring> OfflineSource(const std::wstring& root,
                                          const UpgradeRecord& record,
                                          const std::string& subject) {
  auto old = DiscoverSignedInUpgrade(record.backup_directory + L"\\payload");
  if (!old) return {};
  if (old->request.account_storage_id == subject) return record.backup_directory;
  const auto folder = base::UTF8ToWide(PhiAccountDirName(subject));
  const auto control = root + L".data-core-upgrade";
  const auto supplemental = control + L"\\account-" + folder;
  const auto primary = base::UTF8ToWide(PhiAccountDirName(old->request.account_storage_id));
  auto distinct = [&](const wchar_t* other) {
    const int cmp = CompareStringOrdinal(folder.c_str(), -1, other, -1, TRUE);
    return cmp && cmp != CSTR_EQUAL;
  };
  if (record.phase != UpgradePhase::kCoreActive || folder.empty() ||
      !distinct(primary.c_str()) || !distinct(L"default-account-id") ||
      GetFileAttributesW((control + L"\\first-" + folder).c_str()) != FILE_ATTRIBUTE_DIRECTORY)
    return {};
  const auto original = record.backup_directory + L"\\payload\\Phi\\users\\" + folder;
  const auto flags = GetFileAttributesW(original.c_str());
  if (flags != INVALID_FILE_ATTRIBUTES) {
#if defined(PHI_DATA_CORE_LINKED)
    // Candidate only. StageOfflineSnapshot requires kernel proof before
    // rewriting the copied session, including for snapshot-only recovery.
    if ((flags & FILE_ATTRIBUTE_DIRECTORY) && !(flags & FILE_ATTRIBUTE_REPARSE_POINT) &&
        GetFileAttributesW(supplemental.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetLastError() == ERROR_FILE_NOT_FOUND) return record.backup_directory;
#endif
    return {};
  }
  if (GetLastError() != ERROR_FILE_NOT_FOUND || !VerifyBackup(supplemental)) return {};
  auto late = DiscoverSignedInUpgrade(supplemental + L"\\payload");
  if (!late || late->request.account_storage_id != subject) return {};
  return supplemental;
}
}  // namespace

bool CanOfferOfflineRecovery(const std::wstring& root) {
  UpgradeRecord record;
  if (!RecoverableJournal(root, &record) || !VerifyBackup(record.backup_directory))
    return false;
  auto live = DiscoverSignedInUpgrade(root);
  return live && OfflineSource(root, record, live->request.account_storage_id).has_value();
}

RollbackPreparation PrepareProductionRollback(const std::wstring& root,const std::wstring& prefix, bool offline_snapshot, bool local_edits, bool isolated_account){
  if (isolated_account && !local_edits) return RollbackPreparation::kBlocked;
  if (local_edits && !offline_snapshot) return RollbackPreparation::kBlocked;
  if(prefix.empty() || !RollbackHoldAbsent(root))return RollbackPreparation::kBlocked;
  // Hold Chromium's real singleton startup mutex as well as the cooperating
  // account/backend leases. No process is killed and no live SQLite is copied.
  ChromiumStartupFence chromium;
  if(!chromium.Acquire(root))return RollbackPreparation::kBlocked;
  auto account=DiscoverSignedInUpgrade(root);if(!account)return RollbackPreparation::kBlocked;
  SyncIdentityLease identity;AccountWriterLease device;
  if(!identity.Acquire(account->request.backend_identity,account->request.account_storage_id) ||
      !device.Acquire(root) ||
      !RollbackHoldAbsent(root))return RollbackPreparation::kBlocked;
  UpgradeRecord record;
  if(!RecoverableJournal(root, &record) ||
      record.backup_directory!=account->backup ||
      !VerifyBackup(record.backup_directory))return RollbackPreparation::kBlocked;
  // The immutable pre-upgrade snapshot remains untouched. Resume is allowed
  // only if the existing retained-current envelope still equals every source
  // byte; partial outputs and newer work are never overwritten on a retry.
  auto source = offline_snapshot ? OfflineSource(root, record, account->request.account_storage_id)
                                 : std::optional<std::wstring>(record.backup_directory);
  if(!source || !PrepareActiveRollback(*source,root,prefix+L"-current",prefix+L"-previous"))
    return RollbackPreparation::kBlocked;
  if (offline_snapshot && !StageOfflineSnapshot(prefix + L"-previous",
                                               *account, *source != record.backup_directory,
                                               record, prefix + L"-current"))
    return RollbackPreparation::kBlocked;
  if (local_edits) {
#if defined(PHI_DATA_CORE_LINKED)
    // Run only against copies. The baseline and both retained envelopes
    // remain intact even on failure or process death during conversion.
    const auto previous = prefix + L"-previous";
    const auto scratch = previous + L".data-core-rejoin\\edits";
    const auto user = L"\\Phi\\users\\" + base::UTF8ToWide(PhiAccountDirName(account->request.account_storage_id));
    const auto input = scratch + L"\\current\\payload";
    const auto view = scratch + L"\\view\\payload";
    const auto current = prefix + L"-current";
    const auto destination = previous + (isolated_account ? L"\\offline-account" : L"\\offline-edited");
    if (record.phase != UpgradePhase::kCoreActive || !EnsureControlDirectory(scratch) ||
        !PrepareRollbackCopy(current, scratch + L"\\current") ||
        !CreateVerifiedBackup(previous + L"\\offline", scratch + L"\\view"))
      return RollbackPreparation::kBlocked;
    const auto control = input + user + L"\\dataCore";
    const auto& request = account->request;
    WindowsKernelBridge kernel(&phi_windows_import_abi_version_v1,&phi_windows_import_v1,
        request.backend_identity,request.account_storage_id,base::WideToUTF8(control),
        account->proposed_target,[]{return true;},{});
    if (!kernel.HasCoreAuthority(*source + L"\\payload",record.attempt) ||
        !offline::Project(base::WideToUTF8(view + user + L"\\localDB\\LocalStore.sqlite"),
                          base::WideToUTF8(control + L"\\data.sqlite"),
                          request.account_storage_id,request.backend_identity,record.attempt.data()) ||
        !ProjectAccountPreferences(input + user, view + user) ||
        !ProjectDevicePreferences(input, view) ||
        (isolated_account && !IsolateOfflineAccount(view, scratch,
            base::UTF8ToWide(PhiAccountDirName(request.account_storage_id)), control)) ||
        !CheckOfflineDefaults(view + user, view) ||
        !VerifyBackup(current) || !VerifyBackup(previous) || !VerifyBackup(*source) ||
        RollbackHoldAbsent(destination) ||
        !MoveFileExW(view.c_str(),(destination).c_str(),MOVEFILE_WRITE_THROUGH))
      return RollbackPreparation::kBlocked;
#else
    return RollbackPreparation::kBlocked;
#endif
  }
  return RollbackPreparation::kPreparedHeld;
}
bool GuestWriterActive(){return guest_writer;}
static StartupStore DispatchProductionStartup(const std::wstring& root){
  if(!RollbackHoldAbsent(root))return StartupStore::kBlocked;
  auto validation=kWindowsUpgradeValidation;
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  // Only a separately named test artifact can exercise cutover. No runtime
  // switch opens shipping gates or accepts a real account/service here.
  if(!root.starts_with(L"C:\\phi-cu-core-integration-") || PhiAuth::SyncBaseUrl()!="http://127.0.0.1:18089")return StartupStore::kBlocked;
  TraceRoot(root);
  validation={true,true,true,true};
#endif
  if(!validation.complete())return DispatchUpgrade(LegacyStartupAllowed(root),validation,nullptr);
  if(production || !AcquireProductionStartupFence(root))return StartupStore::kBlocked;
  bool pending_onboarding = false;
  auto upgrade = InspectSession(root, &pending_onboarding);
  if(!upgrade){
    // An unsigned first launch needs the legacy onboarding UI before
    // an account exists. Never infer a guest transfer from this admission.
    if (!LegacyStartupAllowed(root)) return StartupStore::kBlocked;
    if (!pending_onboarding &&
        (GetFileAttributesW((root+L"\\PhiAuth.dat").c_str()) != INVALID_FILE_ATTRIBUTES ||
         GetLastError() != ERROR_FILE_NOT_FOUND)) return StartupStore::kBlocked;
    auto prefs = Read(root+L"\\PhiPreferences.json", true);
    if (!prefs) return StartupStore::kBlocked;
    if (!prefs->empty() && !base::JSONReader::ReadDict(*prefs, base::JSON_PARSE_RFC))
      return StartupStore::kBlocked;
    guest_writer=true;
    Trace(pending_onboarding ? "onboarding resumed" : "guest writer admitted");
    return StartupStore::kLegacy;
  }
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  if(upgrade->request.account_storage_id!="synthetic|user" && upgrade->request.account_storage_id!="synthetic|second")return StartupStore::kBlocked;
#endif
  // After an identity change while Phi was closed the device may already
  // be active, but the selected sibling has never run its own import.
  // Never recreate a missing primary store from the pre-upgrade baseline.
  UpgradeRecord journal;
  if (RecoverableJournal(root, &journal)) {
    const auto control = base::UTF8ToWide(upgrade->request.control_directory);
    if (GetFileAttributesW(control.c_str()) == INVALID_FILE_ATTRIBUTES) {
      if (GetLastError() != ERROR_FILE_NOT_FOUND || !VerifyBackup(upgrade->backup))
        return StartupStore::kBlocked;
      auto primary = DiscoverSignedInUpgrade(upgrade->backup + L"\\payload");
      if (!primary) return StartupStore::kBlocked;
      const auto& subject = upgrade->request.account_storage_id;
      if (journal.phase == UpgradePhase::kCoreActive) {
        const auto folder = base::UTF8ToWide(PhiAccountDirName(subject));
        const auto original = base::UTF8ToWide(PhiAccountDirName(primary->request.account_storage_id));
        const int comparison = CompareStringOrdinal(folder.c_str(), -1, original.c_str(), -1, TRUE);
        if (!comparison || comparison == CSTR_EQUAL)
          return StartupStore::kBlocked;
        upgrade->active_only = true;
        upgrade->first_mount_directory = folder;
        upgrade->cold_import = true;
      } else if (primary->request.account_storage_id != subject) {
        return StartupStore::kBlocked;
      }
    } else if (journal.phase == UpgradePhase::kCoreActive) {
      const auto folder = base::UTF8ToWide(PhiAccountDirName(upgrade->request.account_storage_id));
      if (GetFileAttributesW((root + L".data-core-upgrade\\account-" + folder).c_str()) != INVALID_FILE_ATTRIBUTES) {
        upgrade->active_only = true;
        upgrade->first_mount_directory = folder;
      }
    }
  } else if (LegacyStartupAllowed(root)) {
    upgrade->first_mount_directory = base::UTF8ToWide(
        PhiAccountDirName(upgrade->request.account_storage_id));
    upgrade->cold_import = true;
  }
  upgrade->validation=validation;
  // This callback runs synchronously on the acquiring thread before ChromeMain.
  upgrade->quiesce=[] {return ProductionStartupFenceHeld();};
  upgrade->prepared=PrepareLinkedBrowserUpgrade(*upgrade);
  if(!upgrade->prepared)return StartupStore::kBlocked;
  // A completed signed-in identity and the persisted guest preference
  // together indicate a handoff. Never infer consent from a guest directory.
  auto prefs=Read(root+L"\\PhiPreferences.json",true);
  if(!prefs)return StartupStore::kBlocked;
  if(!prefs->empty()){
    auto parsed=base::JSONReader::ReadDict(*prefs,base::JSON_PARSE_RFC);
    if(!parsed)return StartupStore::kBlocked;
    if(parsed->FindBool("guestModeEnabled").value_or(false)){
      const auto guest=PhiAccountDirPath(root,kGuestAccountId);
      const auto attributes=GetFileAttributesW(guest.c_str());
      if(attributes==INVALID_FILE_ATTRIBUTES){
        const auto error=GetLastError();
        if(error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)return StartupStore::kBlocked;
      }else{
        if(!(attributes&FILE_ATTRIBUTE_DIRECTORY) || (attributes&FILE_ATTRIBUTE_REPARSE_POINT))
          return StartupStore::kBlocked;
        // Chrome's startup fence remains held. Transfer takes its own device
        // and identity leases. Recheck authority before granting a mount.
        Trace("guest preparing");
        upgrade->prepared.reset();
        const auto& subject=upgrade->request.account_storage_id;
        if(!MergeStoppedGuest(root,upgrade->request.backend_identity,subject,
             base::UTF8ToWide(PhiAccountDirName(subject)),"Imported from Guest",
             &upgrade->guest_bindings))return StartupStore::kBlocked;
        upgrade->guest_committed=true;
        Trace("guest committed");
        auto current=DiscoverSignedInUpgrade(root);
        if(!current || current->request!=upgrade->request)return StartupStore::kBlocked;
        upgrade->cold_import=false;
        upgrade->active_only=true;
        upgrade->prepared=PrepareLinkedBrowserUpgrade(*upgrade);
        if(!upgrade->prepared)return StartupStore::kBlocked;
      }
    }
  }
  production=std::move(upgrade);return StartupStore::kCore;
}
StartupStore PrepareProductionStartup(const std::wstring& root) {
  const bool owned = ProductionStartupFenceHeld();
  const auto result = DispatchProductionStartup(root);
  // A modal recovery prompt must never hold Chromium's process-wide
  // startup mutex. All tentative mounts have unwound by this point.
  if (!owned && result == StartupStore::kBlocked && ProductionStartupFenceHeld())
    AbortProductionStartupFence();
  return result;
}
std::optional<BrowserHost::Upgrade> TakeProductionUpgrade(const std::wstring& root){
  if(!production || production->user_data!=root)return {};
  auto result=std::move(production);production.reset();return result;
}
}
