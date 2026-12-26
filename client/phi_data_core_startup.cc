// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_startup.h"
#include "client/phi_data_core_startup_fence.h"
#include "client/phi_data_core_linked_package.h"
#include "client/phi_account_storage.h"
#include "client/phi_auth.h"
#include "client/phi_data_core_trace.h"
#include "base/json/json_reader.h"
#include "base/strings/utf_string_conversions.h"
#include <windows.h>
#include <dpapi.h>
#include <bcrypt.h>
namespace phi_client::data_core {
namespace {
std::optional<BrowserHost::Upgrade> production;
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
std::optional<BrowserHost::Upgrade> DiscoverSignedInUpgrade(const std::wstring& root){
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
  if(!defaults || defaults->FindInt(kDefaultsLoginPhase).value_or(0)<6)return {};
  // A complete signed-in account wins over the guest preference, exactly as
  // PhiDataAccountFor. Guest/fresh/onboarding paths remain explicitly gated.
  BrowserHost::Upgrade upgrade;upgrade.user_data=root;upgrade.backup=root+L".data-core-backup-v1";
  upgrade.request.backend_identity=PhiAuth::SyncBaseUrl();upgrade.request.account_storage_id=account;
  upgrade.request.control_directory=base::WideToUTF8(directory+L"\\dataCore");upgrade.request.data_file="data.sqlite";
  if(BCryptGenRandom(nullptr,upgrade.proposed_target.data(),16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return {};
  upgrade.validation=kWindowsUpgradeValidation;return upgrade;
}
RollbackPreparation PrepareProductionRollback(const std::wstring& root,const std::wstring& prefix){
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
  if(!ReadUpgradeJournal(root+L".data-core-upgrade\\upgrade.journal",&record) ||
      record.phase!=UpgradePhase::kCoreActive || record.backup_directory!=account->backup ||
      !VerifyBackup(record.backup_directory))return RollbackPreparation::kBlocked;
  // The immutable pre-upgrade snapshot remains untouched. Resume is allowed
  // only if the existing retained-current envelope still equals every source
  // byte; partial outputs and newer work are never overwritten on a retry.
  if(!PrepareActiveRollback(record.backup_directory,root,prefix+L"-current",prefix+L"-previous"))
    return RollbackPreparation::kBlocked;
  return RollbackPreparation::kPreparedHeld;
}
StartupStore PrepareProductionStartup(const std::wstring& root){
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
  auto upgrade=DiscoverSignedInUpgrade(root);if(!upgrade)return StartupStore::kBlocked;
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  if(upgrade->request.account_storage_id!="synthetic|user")return StartupStore::kBlocked;
#endif
  upgrade->validation=validation;
  // This callback runs synchronously on the acquiring thread before ChromeMain.
  upgrade->quiesce=[] {return ProductionStartupFenceHeld();};
  upgrade->prepared=PrepareLinkedBrowserUpgrade(*upgrade);
  if(!upgrade->prepared)return StartupStore::kBlocked;
  production=std::move(upgrade);return StartupStore::kCore;
}
std::optional<BrowserHost::Upgrade> TakeProductionUpgrade(const std::wstring& root){
  if(!production || production->user_data!=root)return {};
  auto result=std::move(production);production.reset();return result;
}
}
