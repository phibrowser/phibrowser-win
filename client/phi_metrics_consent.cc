// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_metrics_consent.h"

namespace phi_client {

namespace {

// install_static::GetClientStateKeyPath() for Phi's install mode (product
// path "Phi", no app GUID, no suffix), and google_update::kRegUsageStatsField.
// The framework reads and writes it in the 32-bit view (KEY_WOW64_32KEY);
// HKCU\Software is shared between the views, so both name the same key.
constexpr wchar_t kConsentKey[] = L"Software\\Phi";
constexpr wchar_t kUsageStatsValue[] = L"usagestats";
// google_update::Tristate.
constexpr DWORD kTristateFalse = 0;
constexpr DWORD kTristateTrue = 1;

}  // namespace

std::optional<bool> PhiReadStoredMetricsConsent() {
  DWORD value = 0;
  DWORD size = sizeof(value);
  if (::RegGetValueW(HKEY_CURRENT_USER, kConsentKey, kUsageStatsValue,
                     RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6432KEY, nullptr, &value,
                     &size) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  if (value == kTristateTrue) {
    return true;
  }
  if (value == kTristateFalse) {
    return false;
  }
  return std::nullopt;  // TRISTATE_NONE: never chosen.
}

PhiMetricsConsentWatch::PhiMetricsConsentWatch(HWND hwnd, UINT message)
    : hwnd_(hwnd), message_(message) {
  // Created when missing: Chromium writes its first value into the same key,
  // and a notification needs the key open before that write.
  if (::RegCreateKeyExW(HKEY_CURRENT_USER, kConsentKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE,
                        KEY_NOTIFY | KEY_QUERY_VALUE | KEY_WOW64_32KEY,
                        nullptr, &key_, nullptr) != ERROR_SUCCESS) {
    key_ = nullptr;
    return;
  }
  event_ = ::CreateEventW(nullptr, /*bManualReset=*/FALSE,
                          /*bInitialState=*/FALSE, nullptr);
  if (!event_ ||
      !::RegisterWaitForSingleObject(&wait_, event_, &OnSignaled, this,
                                     INFINITE, WT_EXECUTEDEFAULT)) {
    wait_ = nullptr;
  }
}

PhiMetricsConsentWatch::~PhiMetricsConsentWatch() {
  // INVALID_HANDLE_VALUE: wait for a callback in flight, so none runs on a
  // destroyed watch.
  if (wait_) {
    ::UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE);
  }
  if (key_) {
    ::RegCloseKey(key_);  // Signals a pending notification; nobody waits.
  }
  if (event_) {
    ::CloseHandle(event_);
  }
}

bool PhiMetricsConsentWatch::Arm() {
  if (!key_ || !event_ || !wait_) {
    return false;
  }
  // Thread-agnostic: the registration outlives nothing of the calling
  // thread's, and the UI thread re-arms it after every notification.
  return ::RegNotifyChangeKeyValue(
             key_, /*bWatchSubtree=*/FALSE,
             REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC, event_,
             /*fAsynchronous=*/TRUE) == ERROR_SUCCESS;
}

// static
void CALLBACK PhiMetricsConsentWatch::OnSignaled(void* context,
                                                 BOOLEAN /*timed_out*/) {
  auto* self = static_cast<PhiMetricsConsentWatch*>(context);
  ::PostMessageW(self->hwnd_, self->message_, 0, 0);
}

}  // namespace phi_client
