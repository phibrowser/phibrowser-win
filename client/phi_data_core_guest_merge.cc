// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_guest_merge.h"
#include "client/phi_data_core_guest_transfer_win.h"
#include "client/phi_data_core_migration.h"
#include "client/phi_data_core_startup_fence.h"
#include "third_party/phi_data_core/phi_windows_guest.h"
#include <cstddef>
#include <cstring>
#if defined(PHI_DATA_CORE_LINKED)
#include "client/phi_data_core_kernel_bridge.h"
#include <bcrypt.h>
#endif
namespace phi_client::data_core {
#if defined(PHI_DATA_CORE_LINKED)
namespace {
std::string Utf8Path(const std::wstring& path) {
  int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path.c_str(),-1,nullptr,0,nullptr,nullptr);
  if(n<=1 || n>32769)return {};
  std::string bytes(n,0);
  if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path.c_str(),-1,bytes.data(),n,nullptr,nullptr))return {};
  bytes.pop_back();
  return bytes;
}
PhiWindowsTextV1 Text(const std::string& s) {
  return {reinterpret_cast<const uint8_t*>(s.data()),s.size()};
}
// The versioned x64 plan has four trailing padding bytes. Persist only
// the initialized fields, never uninitialized padding or pointer values.
constexpr size_t kPlanSize=offsetof(PhiGuestPlanV1,count)+sizeof(uint32_t);
static_assert(kPlanSize==124);
std::string Encode(const PhiGuestPlanV1& plan) {
  return {reinterpret_cast<const char*>(&plan),kPlanSize};
}
GuestTransferIntent Intent(const PhiGuestPlanV1& plan,const std::string& account) {
  return {{reinterpret_cast<const char*>(plan.source),16},"default-account-id",
          Encode(plan),account,{reinterpret_cast<const char*>(plan.target_store),16}};
}
}
#endif
bool MergeStoppedGuest(const std::wstring& root, const std::string& backend,
                       const std::string& account, const std::wstring& directory,
                       const std::string& title, std::map<std::string,std::string>* bindings) {
#if defined(PHI_DATA_CORE_LINKED)
  if (phi_windows_guest_merge_abi_version_v1()!=1 || root.empty() ||
      root.back()==L'\\' || root.find(L'\0')!=std::wstring::npos ||
      directory.empty() || directory.find_first_of(L"\\/:")!=std::wstring::npos ||
      directory.find(L'\0')!=std::wstring::npos || directory.back()==L'.' ||
      directory.back()==L' ' || account=="default-account-id" || title.empty()) return false;
  ChromiumStartupFence chromium;
  AccountWriterLease device;
  SyncIdentityLease guest_identity,target_identity;
  if (!chromium.Acquire(root) || !device.Acquire(root) ||
      !guest_identity.Acquire(backend,"default-account-id") ||
      !target_identity.Acquire(backend,account) || !RollbackHoldAbsent(root))return false;
  const auto reservation=root+L".data-core-guest-v1";
  if(!EnsureControlDirectory(reservation))return false;
  auto journal=WindowsGuestTransferJournal::Open(reservation);
  if(!journal)return false;
  const auto backup=reservation+L"\\before";
  const auto users=root+L"\\Phi\\users\\";
  const auto live=users+L"default-account-id\\dataCore";
  const auto attributes=GetFileAttributesW(live.c_str());
  const bool legacy=attributes==INVALID_FILE_ATTRIBUTES;
  if(legacy && GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
  const auto stage=reservation+L"\\staged-guest";
  const auto source=Utf8Path(legacy?stage:live);
  const auto target=Utf8Path(users+directory+L"\\dataCore");
  PhiGuestRequestV1 request{1,Text(backend),Text(account),Text(source),Text(target),Text(title),{}};
  GuestTransferIntent intent;
  GuestTransferReceipt receipt;
  using State=GuestTransferJournal::State;
  auto pending=journal->ReadIntent(&intent);
  auto saved=journal->ReadReceipt(&receipt);
  if(pending==State::kError || saved==State::kError)return false;
  if(pending==State::kAbsent) {
    if(saved!=State::kAbsent || !CreateVerifiedBackup(root,backup))return false;
    if(legacy) {
      // Activate a private replica from the sealed backup. A partial stage
      // is evidence of interrupted work and must never be overwritten.
      std::array<unsigned char,16> attempt{},replica{};
      if(GetFileAttributesW(stage.c_str())!=INVALID_FILE_ATTRIBUTES ||
         GetLastError()!=ERROR_FILE_NOT_FOUND ||
         BCryptGenRandom(nullptr,attempt.data(),16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0 ||
         BCryptGenRandom(nullptr,replica.data(),16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
        return false;
      WindowsKernelBridge kernel(phi_windows_import_abi_version_v1,phi_windows_import_v1,
          backend,"default-account-id",source,replica,[]{return true;},{});
      const auto payload=backup+L"\\payload";
      if(!VerifyBackup(backup) || !kernel.ImportVerifiedBackup(payload,attempt) ||
         !kernel.HasCoreAuthority(payload,attempt) || !VerifyBackup(backup))return false;
    }
    PhiGuestResultV1 inspected{};
    if(phi_windows_guest_merge_v1(&request,&inspected)!=0 || !inspected.plan.count)return false;
    request.plan=inspected.plan;
    intent=Intent(request.plan,account);
    GuestTransferIntent check;
    if(!journal->CreateIntent(intent) || journal->ReadIntent(&check)!=State::kPresent ||
       check!=intent || !VerifyBackup(backup) || !RollbackHoldAbsent(root))return false;
    request.action=2;
    PhiGuestResultV1 applied{};
    if(phi_windows_guest_merge_v1(&request,&applied)!=0 || !applied.committed)return false;
  } else {
    if(intent.source_snapshot.size()!=kPlanSize)return false;
    std::memcpy(&request.plan,intent.source_snapshot.data(),kPlanSize);
    if(intent!=Intent(request.plan,account))return false;
  }
  // Never dispatch from an existing intent, even after a lost reply.
  request.action=3;
  PhiGuestResultV1 resolved{};
  using Map=std::map<std::string,std::string>;
  Map mapped;
  auto visit=[](void* ctx,PhiWindowsTextV1 from,PhiWindowsTextV1 to)->uint32_t{
    auto str=[](PhiWindowsTextV1 x){return std::string(reinterpret_cast<const char*>(x.data),x.len);};
    return static_cast<Map*>(ctx)->emplace(str(from),str(to)).second ? 0 : 1;
  };
  if(!VerifyBackup(backup) || phi_windows_guest_visit_v1(&request,&resolved,visit,&mapped)!=0 ||
     !resolved.committed || Encode(resolved.plan)!=intent.source_snapshot)return false;
  GuestTransferReceipt expected{intent,"guest-additive-plan-v1"};
  if(saved==State::kAbsent && !journal->CreateReceipt(expected))return false;
  if(journal->ReadReceipt(&receipt)!=State::kPresent || receipt!=expected)return false;
  if(bindings)*bindings=std::move(mapped);
  return true;
#else
  return false;
#endif
}
}
