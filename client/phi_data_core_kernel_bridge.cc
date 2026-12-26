// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_kernel_bridge.h"
#if defined(_WIN32)
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <climits>
namespace phi_client::data_core {
WindowsKernelBridge::WindowsKernelBridge(Version version, Import run, std::string backend,
    std::string account, std::string directory, std::array<unsigned char,16> target,
    std::function<bool()> quiesce, MountWorker mount)
    : version_(version), run_(run), backend_(std::move(backend)), account_(std::move(account)),
      directory_(std::move(directory)), target_(target), quiesce_(std::move(quiesce)), mount_(std::move(mount)) {}
bool WindowsKernelBridge::QuiesceAllLegacyWriters() {
  return version_ && run_ && version_()==1 && quiesce_ && quiesce_();
}
bool WindowsKernelBridge::Call(uint32_t action, PhiWindowsImportResultV1* out) {
  if (!version_ || !run_ || version_()!=1 || backup_.empty()) return false;
  auto text=[](const std::string& s) { return PhiWindowsTextV1{reinterpret_cast<const uint8_t*>(s.data()),s.size()}; };
  PhiWindowsImportRequestV1 r{}; r.action=action;
  r.backend=text(backend_); r.account=text(account_); r.backup_payload=text(backup_); r.control_directory=text(directory_);
  std::copy(attempt_.begin(),attempt_.end(),r.attempt); std::copy(target_.begin(),target_.end(),r.target);
  if(action==2) std::copy(verification_.begin(),verification_.end(),r.verification);
  r.wall_ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  *out={}; return run_(&r,out)==0;
}
bool WindowsKernelBridge::Bind(const std::wstring& payload,
    const std::array<unsigned char,16>& attempt) {
  if(payload.empty() || payload.size()>INT_MAX) return false;
  int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,payload.data(),static_cast<int>(payload.size()),nullptr,0,nullptr,nullptr);
  if(size<=0) return false;
  std::string backup(size,'\0');
  if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,payload.data(),static_cast<int>(payload.size()),backup.data(),size,nullptr,nullptr)!=size) return false;
  backup_=std::move(backup); attempt_=attempt;
  return true;
}
bool WindowsKernelBridge::ImportVerifiedBackup(const std::wstring& payload,
    const std::array<unsigned char,16>& attempt) {
  if (!Bind(payload,attempt) || directory_.empty() || directory_.size()>INT_MAX) return false;
  int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,directory_.data(),static_cast<int>(directory_.size()),nullptr,0);
  if(n<=0) return false;
  std::wstring dir(n,L'\0');
  if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,directory_.data(),static_cast<int>(directory_.size()),dir.data(),n)!=n ||
      !EnsureControlDirectory(dir)) return false;
  PhiWindowsImportResultV1 prepared{};
  if(!Call(1,&prepared)) return false;
  // Recheck the COMPLETE rollback envelope after source capture and before the
  // sole authority transaction. SQLite WAL reads must not alter backup SHM.
  constexpr wchar_t suffix[]=L"\\payload";
  if(!payload.ends_with(suffix) ||
      !VerifyBackup(payload.substr(0,payload.size()-(std::size(suffix)-1))))return false;
  std::copy(std::begin(prepared.verification),std::end(prepared.verification),verification_.begin());
  PhiWindowsImportResultV1 activated{};
  return Call(2,&activated) && activated.authority==2 && activated.stage==7;
}
bool WindowsKernelBridge::HasCoreAuthority(const std::wstring& payload,
    const std::array<unsigned char,16>& attempt) {
  if (!Bind(payload,attempt)) return false;
  PhiWindowsImportResultV1 status{};
  return Call(3,&status) && status.authority==2 && (status.stage==6 || status.stage==7);
}
bool WindowsKernelBridge::Mount(std::shared_ptr<AccountWriterLease> fence) {
  // The callback must wait for MountReady, own the worker and fence until join,
  // dispatch every terminal event, and must not start the legacy sync writer.
  PhiWindowsImportResultV1 status{};
  return fence && Call(3,&status) && status.authority==2 && (status.stage==6 || status.stage==7) && mount_ && mount_(std::move(fence));
}
}
#endif
