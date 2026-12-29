// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_STARTUP_FENCE_H_
#define PHI_DATA_CORE_STARTUP_FENCE_H_
#include <string>
#include <windows.h>
namespace phi_client::data_core {
// Main-thread pre-profile ownership. Uses Chromium's actual startup mutex,
// existing singleton window and lockfile, including non-cooperating older
// binaries. Acquire never creates/truncates a user file or kills a process.
// Hold from before backup until Chromium owns its singleton. Only the acquiring
// thread may hand off or destroy this object. This does not fence remote copies
// or replace the account/backend sync identity lease.
class ChromiumStartupFence {
 public:
  ~ChromiumStartupFence();
  ChromiumStartupFence()=default;
  ChromiumStartupFence(const ChromiumStartupFence&)=delete;
  ChromiumStartupFence& operator=(const ChromiumStartupFence&)=delete;
  bool Acquire(const std::wstring& user_data);
  // Requires this process's actual singleton window AND an exclusive native
  // lockfile, on the acquiring thread. Failure keeps the startup mutex held.
  bool CompleteNativeHandoff();
  bool held()const{return mutex_!=nullptr;}
 private:
  HANDLE mutex_=nullptr;
  DWORD thread_=0;
  std::wstring root_;
};
// Process-lifetime startup binding; called only on the main startup/UI thread.
// The acquisition is gated by the immutable release-validation result.
bool AcquireProductionStartupFence(const std::wstring& user_data);
// Only on the original thread after pre-Chrome dispatch has failed.
void AbortProductionStartupFence();
bool ProductionStartupFenceHeld();
bool CompleteProductionStartupHandoff();
}
#endif
