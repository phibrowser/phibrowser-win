// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_KERNEL_BRIDGE_H_
#define PHI_DATA_CORE_KERNEL_BRIDGE_H_
#include "client/phi_data_core_migration.h"
#include "third_party/phi_data_core/phi_windows_import.h"
#include <functional>
#include <string>
#if defined(_WIN32)
namespace phi_client::data_core {
// The browser supplies quiescence and a mounted-worker callback. This adapter
// never treats a host journal or an accepted asynchronous Open as authority.
class WindowsKernelBridge final : public UpgradeKernel {
 public:
  using Import = decltype(&phi_windows_import_v1);
  using Version = decltype(&phi_windows_import_abi_version_v1);
  using MountWorker = std::function<bool(std::shared_ptr<AccountWriterLease>)>;
  WindowsKernelBridge(Version version, Import run, std::string backend,
      std::string account, std::string control_directory,
      std::array<unsigned char,16> target, std::function<bool()> quiesce,
      MountWorker mount);
  bool QuiesceAllLegacyWriters() override;
  bool ImportVerifiedBackup(const std::wstring& payload,
      const std::array<unsigned char,16>& attempt) override;
  bool HasCoreAuthority(const std::wstring& payload,
      const std::array<unsigned char,16>& attempt) override;
  bool Mount(std::shared_ptr<AccountWriterLease> fence) override;
 private:
  bool Bind(const std::wstring& payload, const std::array<unsigned char,16>& attempt);
  bool Call(uint32_t action, PhiWindowsImportResultV1* out);
  Version version_; Import run_;
  std::string backend_, account_, directory_, backup_;
  std::array<unsigned char,16> target_, attempt_{};
  std::array<unsigned char,32> verification_{};
  std::function<bool()> quiesce_; MountWorker mount_;
};
}
#endif
#endif
