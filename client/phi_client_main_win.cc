// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
//
// phi_client.dll's entry points. The prebuilt Phi.exe host owns process
// startup and loads this DLL in the browser process only, so client code
// stays out of the sandboxed children. The host forwards the framework's
// PhiClient* lookups to the exports below.

#include <windows.h>

#include <cstdint>
#include <string>

#include "base/command_line.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "content/public/common/content_switches.h"
#include "client/phi_auth.h"
#include "client/phi_data_core_migration.h"
#include "client/phi_data_core_linked_package.h"
#include "client/phi_data_core_startup_fence.h"
#include "client/phi_data_core_startup.h"
#include "client/phi_client_logging.h"
#include "client/phi_coordinator.h"
#include "client/phi_startup_profile.h"

namespace {

// The user data dir the host resolved, held from PhiClientInitialize.
std::wstring& UserDataDir() {
  static base::NoDestructor<std::wstring> dir;
  return *dir;
}

}  // namespace

// The contract this DLL was built against; the host checks it before calling
// anything else here.
extern "C" __declspec(dllexport) uint32_t PhiClientAbiVersion() {
#if defined(PHI_DEV_HOOKS)
  // suite-hostsplit's stand-in for a client built against another framework.
  // One shot: the marker beside the exe is deleted first.
  std::wstring marker(32768, L'\0');
  marker.resize(::GetModuleFileNameW(nullptr, marker.data(),
                                     static_cast<DWORD>(marker.size())));
  marker.resize(marker.find_last_of(L'\\') + 1);
  marker += L"phi-dev-abi-mismatch";
  if (::DeleteFileW(marker.c_str())) {
    return phi_framework::kPhiFrameworkAbiVersion + 1;
  }
#endif
  return phi_framework::kPhiFrameworkAbiVersion;
}

// Called once by the host, before ChromeMain, with the user data dir it
// resolved (--user-data-dir, the installer's Software\\Phi\\UserDataDir, the
// default). A null or empty dir means the host could not resolve one.
extern "C" __declspec(dllexport) void PhiClientInitialize(
    const wchar_t* user_data_dir) {
  UserDataDir() = user_data_dir ? user_data_dir : L"";
  base::CommandLine::Init(0, nullptr);
#if defined(PHI_DATA_CORE_LINKED)
  // Read-only package preflight; this neither opens an account nor grants
  // migration authority. The static package is pinned by build-client.py.
  if(!phi_client::data_core::LinkedCorePackageCompatible()){
    ::MessageBoxW(nullptr,L"Phi's data package is incompatible. Reinstall this version before opening your data.",L"Phi Browser",MB_OK|MB_ICONWARNING);
    ::ExitProcess(ERROR_REVISION_MISMATCH);
  }
#endif
  const bool isolated = base::CommandLine::ForCurrentProcess()->HasSwitch("phi-offline-account");
  const bool local_edits = isolated || base::CommandLine::ForCurrentProcess()->HasSwitch("phi-offline-edits");
  if(local_edits || base::CommandLine::ForCurrentProcess()->HasSwitch("phi-prepare-rollback") ||
     base::CommandLine::ForCurrentProcess()->HasSwitch("phi-offline-snapshot")){
    const auto prefix=base::CommandLine::ForCurrentProcess()->GetSwitchValueNative("phi-prepare-rollback");
    const bool offline = local_edits || base::CommandLine::ForCurrentProcess()->HasSwitch("phi-offline-snapshot");
    const bool held=phi_client::data_core::PrepareProductionRollback(UserDataDir(),prefix,offline,local_edits,isolated)==
        phi_client::data_core::RollbackPreparation::kPreparedHeld;
    ::MessageBoxW(nullptr,held && isolated ?
        L"Open only -previous\\offline-account in the older browser. This copy contains the selected "
        L"Phi account and shared Chromium profile data. Keep both backups. Stay offline, do not "
        L"switch accounts and do not enable sync." :
        held && local_edits ?
        L"Offline local rows ready in -previous\\offline-edited. Only the selected account's tabs, "
        L"Pins, profiles, Spaces, URL rules and supported preferences were converted. Synced settings and other accounts use the snapshot. "
        L"Keep both backups. Stay signed out and do not set up sync." :
        held && offline ?
        L"Offline pre-upgrade snapshot ready in the offline folder under -previous. "
        L"Later edits remain in -current. Only open the offline folder in the compatible older browser. "
        L"Stay signed out of online services and do not set up sync. Keep both sealed backups." :
        held ?
        L"Verified recovery copies are ready at the requested path with -current and -previous suffixes. "
        L"The current copy retains all work since upgrading. The previous copy contains pre-upgrade data. "
        L"Online rollback is still held: do not open either copy in an older browser until current edits and sync state have been converted and verified." :
        L"Phi could not safely prepare rollback. Close all browsers using this data folder and retry with a separate recovery path. "
        L"Existing data, backups and any partial recovery copies have been kept.",
        L"Phi Browser recovery",MB_OK|(held?MB_ICONINFORMATION:MB_ICONWARNING));
    ::ExitProcess(held?ERROR_SUCCESS:ERROR_REVISION_MISMATCH);
  }
  // Dispatch before ChromeMain, profile loading, account recovery or sync.
  // A validated build discovers and prepares the signed-in account offline;
  // the coordinator consumes its one-use mount after the native handoff.
  if (!UserDataDir().empty() &&
      phi_client::data_core::PrepareProductionStartup(UserDataDir()) ==
          phi_client::data_core::StartupStore::kBlocked) {
    const auto& root = UserDataDir();
    if (phi_client::data_core::CanOfferOfflineRecovery(root)) {
      FILETIME now{};
      ::GetSystemTimeAsFileTime(&now);
      const auto prefix = root + L".recovery-" + std::to_wstring(
          (static_cast<uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime);
      const auto question =
          L"Phi could not finish opening your upgraded data. Create a separate offline "
          L"copy from the verified pre-upgrade backup?\n\n"
          L"Later changes will be saved separately. Your current folder will stay in place. "
          L"Choose No to close and retry later.\n\nRecovery location\n" + prefix + L"-previous\\offline";
      if (::MessageBoxW(nullptr, question.c_str(), L"Phi Browser recovery",
                        MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES) {
        const bool ready = phi_client::data_core::PrepareProductionRollback(root, prefix, true) ==
                           phi_client::data_core::RollbackPreparation::kPreparedHeld;
        const std::wstring message = ready
            ? L"Offline pre-upgrade snapshot ready. Stay signed out and do not set up sync. "
              L"Open only this folder with the compatible older browser\n" + prefix +
              L"-previous\\offline\n\nLater edits remain in\n" + prefix + L"-current"
            : L"Recovery could not finish safely. Close other Phi windows and check free disk space. "
              L"Your data and backups are preserved. Do not open partial copies.";
        ::MessageBoxW(nullptr, message.c_str(), L"Phi Browser recovery",
                      MB_OK | (ready ? MB_ICONINFORMATION : MB_ICONWARNING));
      }
    } else {
      ::MessageBoxW(nullptr,
          L"Phi could not safely open this data folder. Close other Phi windows and retry "
          L"with a compatible version. Your data has been kept. Do not open this folder "
          L"or a sealed backup with an older browser.",
          L"Phi Browser", MB_OK | MB_ICONWARNING);
    }
    ::ExitProcess(ERROR_REVISION_MISMATCH);
  }

  phi_client::InitEarlyClientLogging();

  // The file log the feedback zip picks up, warnings and up unless the launch
  // names its own logging: AttachClientLoggingToBrowserLog reads these from
  // this module's command line. chrome.dll applies the same default
  // (ChromeMainDelegate::BasicStartupComplete).
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch(switches::kEnableLogging)) {
    command_line->AppendSwitch(switches::kEnableLogging);
    if (!command_line->HasSwitch(switches::kLoggingLevel)) {
      command_line->AppendSwitchASCII(switches::kLoggingLevel, "1");
    }
  }
}

#if defined(PHI_DEV_HOOKS)
namespace {

// suite-hostsplit's fault inside this module, on the browser's UI thread. One
// shot: the marker is deleted first, so the next launch starts normally.
void CrashIfDevMarkerPresent() {
  if (::DeleteFileW((UserDataDir() + L"\\phi-dev-crash-client").c_str())) {
    *static_cast<volatile int*>(nullptr) = 1;
  }
}

}  // namespace
#endif  // defined(PHI_DEV_HOOKS)

// Called once by the framework to obtain the client delegate. Leaked
// deliberately: it must outlive ChromeMain, which never returns in normal
// operation.
extern "C" __declspec(dllexport)
phi_framework::PhiFrameworkDelegate* PhiClientCreateDelegate() {
#if defined(PHI_DEV_HOOKS)
  CrashIfDevMarkerPresent();
#endif
  // The coordinator is the composition root; the delegate the framework
  // talks to is the member it owns (docs/architecture-review.md §3.4), so
  // the leak keeps both alive.
  auto* coordinator = new phi_client::PhiCoordinator();
  return &coordinator->framework_dispatcher();
}

// Chromium sync's server (--sync-url), resolved by the framework at startup
// (ChromeMainDelegate::BasicStartupComplete) — the Mac's ChromiumLauncher
// passes the same switch. It follows the Auth0 tenant, so a token and the
// server it is sent to always belong together.
extern "C" __declspec(dllexport) const char* PhiClientSyncServerUrl() {
  static const base::NoDestructor<std::string> url(
      phi_client::PhiAuth::SyncServerUrl());
  return url->c_str();
}

// The profile the browser process starts in, asked by the host and the
// framework at startup: the default Space's profile as the client last
// recorded it (phi_startup_profile.h), "" for Chromium to use "Default".
// Resolved from the same user data dir Chromium will use (--user-data-dir,
// the installer's Software\Phi\UserDataDir, the default).
extern "C" __declspec(dllexport) const char* PhiClientStartupProfile() {
  static const base::NoDestructor<std::string> profile([] {
    return UserDataDir().empty()
               ? std::string()
               : phi_client::PhiReadStartupProfile(UserDataDir());
  }());
  return profile->c_str();
}
