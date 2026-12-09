// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_METRICS_CONSENT_H_
#define PHIBROWSER_WIN_CLIENT_PHI_METRICS_CONSENT_H_

#include <windows.h>

#include <optional>

namespace phi_client {

// "Send usage statistics and crash reports": Chromium's consent, as the
// framework keeps it on Windows (PHI-2394).
//
// Every way to change the switch ends in metrics::ChangeMetricsReportingState:
// phi://settings/people's toggle directly, the client's own Settings switch
// and onboarding through PhiFramework::SetMetricsReportingEnabled. On Windows
// that writes the per-user `usagestats` value under HKCU\Software\Phi first
// (GoogleUpdateSettings::SetCollectStatsConsent, kept in HKCU whatever the
// install level) and then Local State's pref from what it reads back, and
// Crashpad reads the same value. At every launch Chromium also copies Local
// State's pref into it (BrowserProcessImpl -> ApplyMetricsReportingPolicy,
// a posted task), so after startup it is this profile's consent. That value
// is the one source of truth; the client's analyticsEnabled
// (PhiPreferences.json, which gates PostHog) mirrors it, and the client
// pushes only its own changes (its Settings switch, onboarding). The value
// is per Windows user: a second Phi profile running beside this one moves
// it too, as it moves Crashpad's consent. Before PHI-2394 nothing told the
// client about a change made on the settings page, and the client pushed
// its stale value back into Chromium at the next launch, turning the switch
// on again.

// The stored consent: true / false once anyone set it, nullopt while unset
// (a first launch, before onboarding pushed the client's choice).
std::optional<bool> PhiReadStoredMetricsConsent();

// Posts `message` to `hwnd` whenever a value under the consent's key is
// written (Chromium writes others there too: the reader compares). Arm() runs
// on the UI thread at start and again after each message, before the value
// is read, so a write between two notifications is never missed.
class PhiMetricsConsentWatch {
 public:
  PhiMetricsConsentWatch(HWND hwnd, UINT message);
  ~PhiMetricsConsentWatch();
  PhiMetricsConsentWatch(const PhiMetricsConsentWatch&) = delete;
  PhiMetricsConsentWatch& operator=(const PhiMetricsConsentWatch&) = delete;

  // (Re)registers the one-shot registry notification. False when the key or
  // the wait could not be set up; the client then only reads at startup.
  bool Arm();

 private:
  static void CALLBACK OnSignaled(void* context, BOOLEAN timed_out);

  HWND hwnd_;
  UINT message_;
  HKEY key_ = nullptr;
  HANDLE event_ = nullptr;
  HANDLE wait_ = nullptr;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_METRICS_CONSENT_H_
