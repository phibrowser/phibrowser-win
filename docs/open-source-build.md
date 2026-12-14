# Open-source build

Last updated: 2026-12-14

`build-client.py --oss-build` builds `phi_client.dll` as the open-source
build. It is the Windows counterpart of the Mac's `PhiBrowser-OpenSource`
scheme and its `PHI_OSS_BUILD` condition (phibrowser-mac
`docs/open-source-build.md`). It is off by default: an ordinary
`build-client.py` run, and every official build, produce the same client as
before.

## `PHI_OSS_BUILD`

`--oss-build` adds `-DPHI_OSS_BUILD=1` to every client source.
`client/phi_features.h` turns it into constants:

```cpp
kPhiOssBuild                // true only under PHI_OSS_BUILD
kPhiSupportsAuthentication  // !kPhiOssBuild (the Mac's PhiBuildCapabilities)
kPhiSupportsAI              // !kPhiOssBuild
```

Code gates on them with `if constexpr`, so both configurations keep
compiling; the updater and the analytics pipeline use `#if` so their code
and strings are not in the DLL at all. The flag is a build switch, never a
runtime preference: nothing reads it from a file, the registry or the
command line.

`build-client.py` records the `-DPHI_…` switches of an out dir
(`client_obj/switches.txt`) and recompiles everything when they change, so
one out dir never links objects built under the other configuration.

## What changes

| Area | Open-source behaviour | Where |
| --- | --- | --- |
| Authentication | Guest-only. The access gate is always Guest, no sign-in screen or onboarding login is shown, and `PhiAuth.dat` (a session left by another build) is never read, so no token is refreshed. Every sign-in entry point (Settings, the profile menu, the feedback form, the control channel) ends in `PhiAccountAndFeedback::RequestSignIn`, which does nothing. | `PhiCoordinator::ResolveInitialAccess`, `PhiAccountAndFeedback` |
| Sign-in menu | The profile menu's trailing **Sign in** row is not added. | `phi_shell_menus.cc` |
| Account settings | The Account pane is the Default Browser section alone: no profile card, account row or sign-in button. | `PhiSettingsWindow::BuildAccount` |
| Sync | Never runs: Phi sync, the sync key service and Chromium's account sync all follow the signed-in account, and there is none. The Sync pane is not mounted (rail, search and `settings.open`). | `phi_settings_window.cc` |
| AI | `kPhiAiEnabled` is already off on Windows. In addition the Chat capsule never shows and the Sidecar pane never opens, even when the framework has loaded the Sidecar extension. | `phi_shell_window.cc`, `PhiCoordinator::RequestToggleSidecar` |
| Chromium telemetry | `SetMetricsReportingEnabled(false)` at every launch (the Mac's `applicationDidFinishLaunching`): usage statistics and Crashpad uploads are off, and the per-user `HKCU\Software\Phi usagestats` value becomes 0. The user can still turn it on later, as on the Mac. | `PhiCoordinator::OnFrameworkReady` |
| Product analytics | `PhiTelemetry::Start` is compiled out: `phi_telemetry.json` is never read, so no collector is named and every event is dropped. | `phi_telemetry.cc` |
| Updates | `PhiUpdater` is a stub: no feed URL, no signing key, WinSparkle is never loaded. **Check for Update** is gone from Help and from Settings ▸ About, and no update pill appears. `build-client.py` does not stage `WinSparkle.dll` (and deletes one left in the out dir). | `phi_updater.cc`, `phi_app_menu.cc`, `phi_settings_window.cc` |

### The artifact check

Like the Mac's `scripts/prune_open_source_build.sh`, the build fails when the
product still carries a removed component. After linking, `build-client.py
--oss-build` searches `phi_client.dll` (ASCII and UTF-16) for strings only
the compiled-out code holds:

- updater: `WinSparkle.dll`, `win_sparkle_init`, `ota.phibrowser.com`;
- analytics: `phi_telemetry.json`, `phi_telemetry_spool.json`;
- sign-in: `PhiAuth.dat`.

and checks that no `WinSparkle.dll` is staged. When another component must be
kept out of the open-source product, compile it out and add its string to
`OSS_FORBIDDEN` in `build-client.py`.

## Mac behaviour with no Windows counterpart

These parts of the Mac's flag are not ported, on purpose:

- **Application identity.** The Mac OSS app has its own bundle id
  (`com.phibrowser.opensource.Mac`), so its preferences, Application Support
  and Chromium user data are separate from the official app's. On Windows the
  install folder, the registry key (`HKCU\Software\Phi`) and the default user
  data folder belong to the prebuilt framework (`Phi.exe`, `chrome_elf`), not
  to the client, so the client cannot give itself another identity. Run an
  open-source build with its own `--user-data-dir`. `usagestats` is per
  Windows user and shared with an installed Phi.
- **Sentry SDK and crash feedback.** The Windows client has no Sentry SDK and
  no crash-feedback prompt; crash capture is Chromium's Crashpad inside the
  framework. Its uploads follow the usage-statistics consent, which the
  open-source build switches off. The framework still reads `crash_endpoint`
  from a `phi_telemetry.json` in the user data dir; the official installer is
  what adds that file, and an open-source build ships none.
- **Sentinel.** There is no Sentinel on Windows.
- **Phi AI extensions.** The Mac tells Chromium not to enable Phi's AI
  extensions (`shouldEnablePhiExtensions`). The Windows framework has no such
  callback, so the Sidecar extension may still load from the framework's
  resources; the client never shows its capsule or pane.
- **Pruning of SDK binaries.** The Windows client links no Sparkle, Sentry or
  PostHog SDK; the only external updater binary, `WinSparkle.dll`, is simply
  not staged.

The flag is not a general network switch. The Send Feedback form still
works (as on the Mac), and pages, extensions and Chromium's own services
behave as in any Chromium. A new client feature that reaches a Phinomenon
service must add its own `kPhiOssBuild` boundary and, where it can, a string
to the artifact check.

## Verification

```
python build-client.py --out out\OpenSource --oss-build
```

The build prints `open-source build check OK` or fails. On a box, start
`Phi.exe --user-data-dir=<fresh dir>` from the out dir: the first window
opens without a sign-in screen. The suite `tests/suite-ossbuild.mjs` in
phibrowser-win-test checks the gate, the telemetry and metrics state, the
Help menu and the absence of connections to Phi, Auth0, PostHog and Sentry
hosts (it needs a `--dev-hooks` build for the control channel).
