# Migration safety tests

## Typed Windows runtime and dispatch

`runtime_host_test.cc` now uses Linux's generated codec against the exact Windows
ABI 1.70 schema. Generate it with:

```sh
python3 tools/generate-data-core-codec.py out/data-core-migration/data_core_generated
python3 tools/test-data-core-codec.py
```

Build the runtime probe with C++20, `/MT`, the generated include root, repository
include root, `client/phi_data_core_runtime.cc`, `client/phi_data_core_effects.cc`,
`client/phi_data_core_migration.cc`, `datacore/codec/wire.cc`, generated
`datacore/codec/host_v1.cc`, and the pinned `windows-preview-defaults/phi_ffi.lib`.
Link bcrypt, ntdll, userenv, ws2_32 and advapi32. This is an experimental executable;
the production DLL still does not link the Rust library.

Its single directory argument must be NEW. It exercises a real OS writer lease,
version negotiation, typed initialization and Space creation, effect refusal,
joined close, reopen/read, and a verified backup at `<directory>-retained`.
`--crash-after-edit <NEW-directory>` exits with code 77 after the core acknowledges
the edit, without C++ or Rust shutdown. `--verify <existing-test-directory>` then
reopens and checks the edit. Never run this on real data. Never open a sealed
backup directly: prepare an independent copy first, since mounting writes control
state even when the requested operation is a read.

`runtime_pending_close_test.cc` runs on Linux without exceptions and checks wrong
ABI refusal before Open, malformed events, buffer ownership, pending retirement,
and unavailable rather than missing credentials. It needs the same generated
codec and runtime/effects sources, but no Rust library.

The migration policy test now includes first-upgrade dispatch, closed validation
gates, missing-host refusal and interrupted dispatch without legacy fallback.
Its Windows CLI also has `--active-rollback OLD_BACKUP CURRENT RETAINED RESTORED`;
it takes a lease outside CURRENT, after the test runner stops all source writers.

The retained gmk test `active-core-rollback-gmk-resumed.log` ran the installed
0.12.0.39 browser against a restored synthetic guest and independently reopened
a preserved newly created core account. It verifies full-tree preservation of
both generations, not Windows legacy ABI activation or signed-in rollback.

## Native safety primitives

These use synthetic data only. `migration_test.cc` tests native safety
primitives; `runtime_host_test.cc` links the real pinned core and exercises
new guest accounts. Neither establishes migrated signed-in browser readiness.

On Linux, from the repository root:

```sh
mkdir -p out/data-core-migration
c++ -std=c++17 -Wall -Wextra -Werror -I . test/data_core/migration_test.cc -o out/data-core-migration/policy-test
out/data-core-migration/policy-test
```

From a Windows Visual Studio developer prompt (or clang-cl with the matching
Windows SDK and `-fuse-ld=lld` for a cross build):

```bat
clang-cl /nologo /std:c++17 /MT /EHsc /utf-8 /DNOMINMAX /DUNICODE /D_UNICODE /I. test/data_core/migration_test.cc client/phi_data_core_migration.cc /Fe:out/data-core-migration/migration-test.exe /link bcrypt.lib
out\data-core-migration\migration-test.exe C:\phi-data-core-unique-test-directory
```

The directory argument MUST NOT already exist. The test retains synthetic
fixtures so failures can be inspected. Delete only that test directory after
inspection. On shared machines first acquire `C:\phi-agent-lock.txt` with
`CreateNew`, never overwrite an existing lock, and release only your own lock
in a finally block. Do not touch installed Phi or real user profiles.

Coverage: success; failure at each of 12 host call boundaries followed by
retry; unknown journal phase; active journal without kernel authority;
corrupt/missing backup; account lease exclusion and release; byte preservation
of a multi-buffer file, WAL bytes, Unicode paths, empty directories; rejection
of a live source writer; immutable destination; changed, extra and missing
backup files; incomplete unsealed destination. WAL contents are synthetic;
this does not establish SQLite importer correctness or real crash recovery.

## Core ABI probe (experimental dependency only)

Build the candidate with `tools/build-data-core-candidate.py`; it pins the public
source and requests Rust's `+crt-static` to match the client's `/MT`. The earlier
mixed-CRT link failed and is not a supported package configuration. Compile
`core_probe.cc` against the candidate's header and `phi_ffi.lib`, linking
bcrypt, ntdll, userenv, ws2_32 and advapi32. Run with a new ASCII-only directory
on the locked test box. It returns nonzero when a synthetic empty account does
not mount, and always requests and joins close after an accepted open.

The probe's small hand-encoded request is limited to the pinned schema's
OpenRequest; it is not a production codec or importer. It never enables sync.
Do not pass any existing directory. The production host must use a generated,
corpus-verified codec matching the selected ABI, as Linux does.

Current additions: `startup_probe.cc` loads the actual client DLL in a child and
checks the pre-Chrome initializer on ordinary and reserved profiles. Run it on
an interactive desktop; a service/SSH session cannot reliably drive its dialog.
Its second argument is a NEW task-owned test directory; it writes `probe.log` inside that directory. The native migration test now also checks the append-only host journal,
drive-root destinations and directory flushes. It creates a sibling
`<test-root>-drive-backup`, which must be included in fixture cleanup.

The Rust patch contains `windows_stage`, an offline synthetic-guest example:
`windows_stage <closed-guest-LocalStore.sqlite> <new-staging-directory>`. It
captures, seals, builds and independently verifies a PREPARED target; it never
activates a store or starts sync. Its fixed IDs are for tests, not production.
Actual older-browser fixture/run logs and preview packages are retained under
`out/data-core-migration`; see the current checkpoint in the migration document.

Current runtime fencing tests also cover retaining a lease through the last
shared worker-lifetime reference, successor refusal/reacquisition and migration
reservation rejection. Active rollback preparation tests cover a committed
current-generation archive followed by an interrupted restore, idempotent retry,
changed newer work and retained partial archives. A device writer lease creates
`<test-root>.data-core-writer.lock` beside the root; fixture cleanup must retain
or remove it only after all test workers have exited.

The private `windows_account` test captures a synthetic full account plus its
external clock, builds/verifies a PREPARED enrolled target, requires replay for
all six core kinds, refuses stale-clock builds and detects target corruption.
It does not unlock credentials, activate core, issue sync requests or validate
real signed-in account UI behavior.

`settings_signature_test.cc` compiles against the Windows client's host-clean
protobuf implementation. Build with `c++ -std=c++17 -Iphi-client-core/core
test/data_core/settings_signature_test.cc phi-client-core/core/client/phi_sync_proto.cc
-o out/data-core-migration/settings-signature-test` and run the output. The Rust
settings tests cover held values, full-width timestamps, invalid/duplicate
sidecars, and a staged unpublished edit retaining its stamp.

## Windows import extension and owning browser worker (continuation)

Use the current `data-core-windows-handoff.lock.json` and its package
`out/data-core-migration/windows-preview-handoff`. Earlier candidates are
preserved evidence, not cutover-approved packages. The extension header is
`third_party/phi_data_core/phi_windows_import.h`; its ABI version 1 is separate
from the core's 1.70 wire ABI. Shipping validation flags remain false.

Build the real Windows host tests (from the repository root):

```sh
python3 test/data_core/build_native_hosts.py \
  --clang /path/to/clang-cl --winsysroot /path/to/windows-sdk-root \
  --package out/data-core-migration/windows-preview-handoff \
  --generated out/data-core-migration/data_core_generated \
  --out out/data-core-migration/native-final
python3 test/data_core/make_signed_in_fixture.py \
  --core out/data-core-migration/core-source --matching-device-key \
  --out out/data-core-migration/NEW-synthetic-fixture
```

The generator refuses an occupied destination and uses actual legacy SQL DDL,
including primary keys, with synthetic snapshot rows. Extract its zip into a
new Windows `<root>\live`, holding the machine lock. The kernel test supports:

```text
kernel_bridge_test.exe upgrade <root> [prepare|activate|edit]
kernel_bridge_test.exe verify <root>
kernel_bridge_test.exe rollback <root>
kernel_bridge_test.exe verify-retained <root>
```

An interruption option deliberately exits 77. Resume `prepare` or `activate`
with plain `upgrade`; after `edit`, use `verify` (do not resubmit the edit as a
new operation). `rollback` preserves the active generation in `retained` before
making `restored\payload`. `verify-retained` creates a separate `inspect` copy,
opens its actual core store and checks the acknowledged Space edit. It refuses
an existing inspector destination. Keep the original and retained envelopes;
opening their payloads directly would modify backup evidence.

`browser_host_test.exe <new-root> missing|key|corrupt|mismatch` tests the owning
worker with the real core. Use a fresh extracted fixture for each mode. For
`mismatch`, omit `--matching-device-key` when generating the fixture. No real
credentials are used: the deterministic test key is DPAPI-protected locally,
and the HTTP effect stub returns 401. Expected states are respectively
DeviceKeyMissing, NotSignedIn, DeviceKeyUnavailable, and NeedsJoin. All but the
matching-key case must send zero HTTP requests; matching key sends one. Every
case checks joined retirement and the preserved rollback backup.

`http_transport_test.cc` runs real WinHTTP against an in-process loopback peer:
POST body, Date/Retry-After, no redirect follow, response cap, truncated-body
refusal. Link `client/phi_http.cc` with the same compatibility layer used by the
client, plus WinHTTP/Winsock. The test uses only `Bearer synthetic-only`.

The account-level old-browser proof lives in
`out/data-core-migration/signed-browser-rollback-gmk3.log`. It used installed
0.12.0.39 with a synthetic **reauthentication-required** identity, opened it
before migration and again after restoring its original data. Acknowledged
core edits were independently reopened from the retained copy. This proves
an offline rollback path; it does not prove online sync rejoin, installation
activation, new-browser UI routing, or physical power-loss durability.


## Shared read model, UI boundary and rollback sync isolation

`datacore/model/SOURCE.json` pins the 16 unmodified Linux model files by Git
blob hash. The production client build includes them. BrowserHost uses the
shared model on its worker and only becomes ready after all six families load.
The `BrowserStore` UI boundary rejects partial/stale/cross-account publications
and produces store/revision-bound commands; it does not replace the coordinator's
remaining legacy consumers yet. No production cutover is enabled.

Portable checks (generated codec include directory is required):

```sh
c++ -std=c++20 -Wall -Wextra -Werror -I. -Iout/data-core-migration/data_core_generated \
  test/data_core/read_model_test.cc datacore/model/*.cc \
  -o out/data-core-migration/read-model-test
out/data-core-migration/read-model-test
c++ -std=c++20 -Wall -Wextra -Werror -I. -Iout/data-core-migration/data_core_generated \
  test/data_core/browser_store_test.cc client/phi_data_core_store.cc datacore/model/*.cc \
  -o out/data-core-migration/browser-store-test
out/data-core-migration/browser-store-test
```

The updated real-core `browser_host_test` checks all six immutable UI views,
an acknowledged Space rename, refresh, stale queued-command refusal, and both
path and backend/account identity leases through joined retirement. All four
key-state cases still use synthetic identities; HTTP is a scripted 401.
`build_native_hosts.py --test browser_host_test` limits a rebuild to this host.

Additional Windows filesystem checks:

```text
migration_test.exe --identity-crash       # expected exit 77
migration_test.exe --identity-available   # expected exit 0
migration_test.exe C:\NEW-task-fixture
```

The identity modes spawn a second process, which must be excluded while the
first owns the lease. The second invocation proves recovery after process
exit without deleting a lock. The filesystem suite tests an external rollback
rejoin hold created before copying, resumption after interruption, rejection of
overlapping generations/backup paths, and unchanged sealed backups. These
markers are never automatically cleared. Older released browsers do not honor
them; these checks do **not** prove older-version online rejoin is safe.


## Isolated real-service authentication

Use the verified sync-service archive recorded in the migration report. Build
its Dockerfile as `phi-migration-sync-test:3aed344e` with Go 1.26 Alpine, then:

1. `python3 test/data_core/make_isolated_auth_fixture.py NEW_DIRECTORY`
2. Copy `isolated-compose.yaml` there; verify no other task owns its Compose
   project name. Start `db jwks` detached, run `migrate` explicitly, start
   `service` detached. All data belongs in the new directory.
3. Discover the service's private container IP. The internal network does not
   publish a host port. Run `isolated_service_probe.py NEW_DIRECTORY PRIVATE_IP`.
   This probe expects a fresh account and deliberately preserves its writes.
4. Build `build_native_hosts.py --test browser_host_test --isolated-service`
   with the existing required toolchain/package arguments. Under the gmk lock,
   use a new matching-key migration fixture and an SSH remote forward from
   `127.0.0.1:18089` on gmk to the private service IP:8080. Run
   `browser_host_test.exe NEW_ROOT service SYNTHETIC_TOKEN_FILE`.
5. Verify/reopen/rollback with the kernel test. Stop the forward and task
   containers; remove the remote short-lived token, preserve databases/backups.

The current service mode expects an authenticated account with **no enrolled
device**: HTTP 200/404 followed by NeedsJoin. It is not a successful encrypted
sync/replay test and does not exercise the production PhiAuth UI. The default
host test build contains no loopback HTTP adapter. Never substitute real
credentials into this test.


## Enrolled account and interrupted replay (currently failing acceptance)

`enrolled_fixture` is a test-only Rust binary that uses the pinned core's envelope
functions. Its known private keys are exclusively synthetic. Build with its
lockfile (`cargo run --offline --locked --manifest-path
 test/data_core/enrolled_fixture/Cargo.toml`) into a separate target directory;
retain the JSON ciphertext output as `enrolled-envelopes.json` beside a NEW auth
fixture directory. `seed_enrolled_service.py AUTH_DIRECTORY PRIVATE_IP` requires
a fresh account and registers the valid device/profile/domain envelopes.

The Windows host's `enrolled` mode creates the synthetic DPAPI key, migrates,
edits, unlocks, and requires a completed successful sync round. `replay` reopens
that exact same root without replacing its key or repeating the edit. Both use
the compile-time `--isolated-service` adapter and a synthetic token file.

Current result: Ready is reached, but the same account's restarted sync fails
with UnnamedFailure and two failed rounds. This acceptance test is deliberately
not marked passed. Preserve its partially published service database and core
store for diagnosis. The migration report names the retained fixtures/logs.


### Resolved enrolled failure, replay and UI replies (2026-12-25)

The earlier UnnamedFailure was the test callback supplying `Synthetic` for the
imported Default profile named `Main 主账号`. Corrected inventory passes with the
unchanged isolated-read package; see the current migration report for retained
failure evidence and exact results. Do not relax core's stale-inventory check.

`browser_host_test` also supports `interrupt` (requires an already edited live
root; exits 77 after an actual synced name commit reaches the service but before
core receives its reply) and `receive` (a new fixture with existing mappings,
receives the edit). An optional fifth argument supplies the expected Space name.
`replay` after interruption should use `Interrupted account edit`. The native UI
surrogate now sends Profile observations asynchronously through the production
worker reply queue. Production cutover flags are unaffected.

`kernel_bridge_test rollback ROOT LABEL [EXPECTED_NAME]` and `verify-retained`
accept a new safe label so a later verified generation is retained separately
instead of overwriting evidence. Existing unlabeled paths retain their meaning.

`make_mapped_replay_fixture.py ORIGINAL_ZIP DISPOSABLE_CORE_DB NEW_ZIP` is a
synthetic witness, not a production rollback exporter. Omitting identities
allocated by core creates distinct remote/local objects. It does not resolve
unsynced data, transfer cursors or release a rollback hold.

The `enrolled_fixture` crate also builds `--bin sync_probe`. Together with
`verify_encrypted_service.py AUTH_DIR PRIVATE_IP PROBE_EXE NEW_OUTPUT
[EXPECTED_SPACE_NAME PROFILE_COUNT]`, it independently authenticates/decrypts the
known synthetic fixture, compares full replay and requires an empty cursor
delta. All output is in a new directory; existing evidence is never reused.
The original fixture expects 1 settings, 3 spaces and 2 profiles. The preserved
failed-peer experiment leaves a third Profile, explicitly counted in the later
witness. Bookmarks, pins and rules need separate populated fixtures.

`native_profiles_test` checks the production Windows native query adapter's
UTF-8 inventory, refusal semantics, duplicate IDs, case comparison, excluded
profile and reserved names. `legacy_sync_reader_test` uses the real legacy
Windows wire and crypto implementations on downloaded core ciphertext; it must
not be described as a full older-browser online rollback test.

### Mixed guest transfer and two-account remount

Use the guest candidate pin above. Build `--test guest_merge_win_test` and
`--test browser_host_test` with `build_native_hosts.py`. Use separate new
directories beginning with `C:\phi-cu-general-rejoin-` on a locked test
machine. Never use installed user data. Keep the machine lock until exit.

* Extract `guest-mixed-v13.zip` in the first directory. Pass that directory
  to `guest_merge_win_test.exe`. The four synthetic SQLite files are the
  guest and destination stores from the Rust mixed-tree test immediately
  before inspection. The archive SHA-256 is
  `3865eba2231bd724d5ce329660341145bbdf9b37a015b45dccef7bf85c615e2e`.
  The executable verifies writer exclusion, backup, account mismatch and
  receipt recovery. It leaves the guest intact.
* Generate the second archive with `make_signed_in_fixture.py --two-accounts`
  and the usual `--core` and `--out` arguments. Extract it into the second
  directory. Run `browser_host_test.exe <directory> remount`. This uses
  two synthetic identities, a single sealed device backup, four generations
  and no service. The host verifies the untouched sibling against the backup before
  activating it on its first mount. The host must see distinct edits
  after each switch and reject every prior-generation view.

These are native host tests. Neither test drives browser sign-in or authorizes
opening the production migration gate.

### Interactive handoff on a locked Windows test machine

Use the candidate above, the v20 framework and a private app copy built
with both `--dev-hooks` and `--data-core-synthetic-test`. The release
client omits the witness timer. Generate fixtures with
`make_signed_in_fixture.py --interactive --core <core> --out <new-path>`.
This creates the two-account ZIP and a separate `-guest.zip` overlay.

1. Under an exclusive machine lock named `shipping-rollback-TAG`, use a
   fresh `C:\phi-cu-core-integration-TAG` root. Use an alphanumeric tag.
   Put the app in `shipping-rollback-TAG\app` beneath the root.
2. Extract the first ZIP at the root. In the interactive user's DPAPI
   CurrentUser context protect two UTF-8 JSON documents with empty refreshToken,
   reauthRequired true and user.sub set to `synthetic|user` and
   `synthetic|second`. Store these as A.dat and B.dat beside the app directory.
   Copy A.dat to live\PhiAuth.dat. Create empty switch-witness and tag-witness
   files under live. Run `browser_host_test.exe <root> switch`. Require exit 0.
3. Move live\PhiPreferences.json to a fresh path outside live and extract
   the guest overlay at the root. In `interactive_handoff.ps1.in` substitute
   ROOT, REMOTE and TAG with the root, the absolute shipping-rollback-TAG
   directory and the tag. Run under the same user's limited interactive
   token. Require a PASS report without forced stop. Verify the original
   guest LocalStore hash against live.data-core-guest-v1\before\payload,
   absence of a live guest dataCore and cleared guestModeEnabled. Keep the
   source and both backups. Release only the matching lock after exit.

This tests the visible browser with local credential changes, a real
framework tab and account-specific sidecars. It does not exercise an
identity provider or authorize production sync or rollback.

### Two-account private sync

Use a new internal-only service project and empty database. Mount only
the public JWKS directory on the fixture web server. Keep token files
owner-readable only. Do not reuse real profiles, credentials or endpoints.

* Generate both subjects with `make_isolated_auth_fixture.py <root> --dual`.
  The signing key is ephemeral. The private fixture issues six-hour bearer
  tokens and does not implement interactive authorization or refresh.
* Put the existing synthetic enrolled-envelopes fixture beside the root.
  Run `seed_enrolled_service.py <root> <private-service-IP> --dual`. Both
  accounts use the same deterministic test-device material. They must be
  isolated by the service account namespace.
* Build `browser_host_test` with `--isolated-service`. Generate the device
  fixture with `--interactive --matching-device-key`. Extract only its
  primary ZIP under a new locked `C:\phi-cu-general-rejoin-` directory.
  Use an exclusive loopback forward from Windows port 18089 to the new
  private service. Supply the two restricted synthetic token files to
  `browser_host_test.exe <directory> dual <A-file> <B-file>`. Remove the
  temporary tokens and tunnel before releasing the lock.
* Require four completed enrolled sync rounds and the A-B-A-B witness.
  B is now activated automatically from the original sealed backup. A
  mismatched requested directory must be refused. No service response,
  token, key or recovery code belongs in the report.

For a live guest writer, start with the two-account ZIP and the guest
overlay already installed. Omit the host staging step and the initial
PhiAuth.dat copy. Add an empty `writer-witness` file beside the other two
markers. The template launches an unsigned guest, installs the synthetic
session only after the window opens, checks the live writer defers migration,
closes normally and restarts for the stopped merge. The first launch must
not reserve a device upgrade. The synthetic timer drives the handoff
directly from a protected session. The actual provider UI remains untested.

### Visible browser with private two-account sync

For this check combine the live guest writer and private sync fixtures.
Use the generated native Chromium profile inventory, including Profile 1.
A missing profile can allow the UI to open but prevent publication.
Use a fresh service and an exclusive reverse loopback tunnel as above.
The signed-in accounts need the matching synthetic DPAPI device key
in each account's sync directory before the first backup.

Create an empty `sync-witness` alongside the other synthetic markers.
Supply A.jwt and B.jwt beside the private app directory from the disposable
issuer only. The limited test launcher consumes both files and removes them
before starting Phi. The synthetic-only transport chooses the matching
subject, checks the fixture issuer and audience and accepts loopback only.
The harness waits for both a successful sync report and matching sidecars
for each generation. Clean up temporary files on any launch failure.
Keep the issuer, account service and all test profiles isolated from
production. The normal Windows two-box harness shares one identity and
defaults to production, so it does not meet these conditions.

After shutdown compare each stopped database against its own expected
rows. For rollback use a separate full native archive under a hold.
The legacy projection and typed settlement verifier here target account
A only. A pass does not authorize a switch to B in the older client.
