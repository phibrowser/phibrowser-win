## Account-sidecar retirement continuation (2026-12-26)

The complete uncommitted data-core checkout is also preserved in
`patches/phi-data-core-windows-export-wip.patch`, a binary-safe Git diff from
`aa256d5fc0035c90c9a58905b87323b8d4d1c708` to the local work snapshot
`d69b4d28f2d1fc743b0f14b835f2c96e04cfed96`. Its SHA-256 is
`ae699a94487f92df258d2ea50c694b40f81c714f8e210b6a5cd4af3a9a0c1063`.
It is preserved work, not the package's pinned patch or an approved cutover.

The archive store can now read an unresolved hold's operation, target Space,
and entry IDs in one read transaction. It refuses incomplete or inconsistent
evidence; this is inspection only and does not prove the framework outcome or
release the hold. The gmk crash/reopen test covers this and a deliberately
missing referenced record (`archive-hold-evidence-test/gmk.log`). The rebuilt
client passed the isolated package suite (`archive-hold-evidence-client-gmk.log`);
both fixtures were retained and the machine lock was released.

Legacy account handoff now refuses to detach an archive while a scan, close
poll or restore completion is running, while close/restore queues or dirty
activity remain, while a durable restore hold exists, or while an expected
archive store cannot be opened. This is a fail-closed admission check, not a
complete sidecar drain or core-account remount. A callback-safe admission fence,
durable hold resolution, and browser account-switch verification are still
required. Older binaries do not enforce the hold, so rollback remains held.
The rebuilt x64 client passed the isolated gmk package suite
(`archive-handoff-check-gmk.log`), with the fixture retained and lock released.
The suite does not exercise this handoff check in an actual browser switch.

Archive restores now commit a FULL-synchronous reservation of the exact
records before dispatch. Reserved records cannot be replaced, deleted, or
removed with their profile. Completion atomically removes successful records
and records the exact outcome; retrying that completion is operation-bound.
If the browser result is missing, partial, or interrupted, the reservation
remains held and a new restore is refused. The gmk store test terminated a
process after reservation and verified the hold, conflict refusal and exact
completion after reopen (`archive-durable-hold-test/gmk.log`). This does not
prove what the browser did, provide a hold-resolution UI, verify physical power
loss, or make older binaries respect the hold. Core account remount and guest
merge remain disabled and unfinished.
An additional gmk test injected an SQLite deletion failure and confirmed that
the hold and archived record remained, then removed the fault and verified
idempotent completion (`archive-durable-hold-fault-test/gmk.log`). The v4
client passed the isolated gmk package suite (`archive-durable-hold-v4-gmk.log`).
Neither test exercises a framework crash or malformed browser reply in a real
browser; fixtures were retained and the gmk lock was released.

Archive store admission now sets and reads back SQLite WAL and FULL synchronous
mode, refusing to open for writes if either is not in effect. A real Windows
store test saved and reopened a record on gmk (`archive-durability-test/gmk.log`);
its fixture was retained and the lock released. This is not proof of physical
power-loss durability; the reservation added afterward is described above.
The rebuilt client passed the isolated package suite on gmk
(`archive-durability-client-gmk.log`); that suite does not exercise the
browser's crash window.

The framework's `RestoreTabs` accepts no operation ID and returns transient
tab IDs, with no restart-queryable outcome. A crash between creating tabs and
recording the result cannot safely be classified as before or after dispatch.
A durable pre-dispatch hold can prevent automatic redispatch but cannot by
itself prove completion or safely release the hold; automatic recovery needs
an operation-bound framework result and restart lookup, or an explicitly
handled unresolved state. The reservation above holds that uncertainty but
does not resolve it or complete the account drain; remount remains fenced.

Archive restore completion now latches its dispatched result in memory and
retries archive-row removal without dispatching the tabs again. It refuses
completion on a different store generation and blocks reentrant dispatch; the
completion queue remains held on write failure. A focused settlement test
passed locally and on gmk (`archive-restore-settlement/gmk.log`). The client
rebuilt (`archive-restore-settlement-relink.log`). The later durable reservation
retains ambiguous state across restart; an actual browser/storage-failure
test and complete sidecar drain are still missing.
The rebuilt client also passed the isolated gmk package suite
(`archive-restore-settlement-client-gmk.log`), which does not exercise that
browser restore failure; its fixture was retained and lock released.

The retained isolated synthetic service was restarted after saving a separate
database dump, and a new gmk fixture passed composite Space, Pin and URL-rule
creation, encrypted sync and browser restart
(`core-browser-composite-20261226ab.log`). Its separate native harness passed
split and undo routing and backup/journal interruption checks. The browser
bundle predates the latest account-defaults change. The database backup and
stopped browser archive were retained, the machine lock was released, and the
isolated service was stopped. This does not verify guest merge or remount.

Account defaults now remember failed writes, expose a retrying `Flush`, and
hold a legacy account switch when that flush fails. The new focused Windows
test forces a missing-directory write failure, creates the directory, retries,
and verifies the value after reopening (`account-defaults-retry-test/gmk.log`).
The x64 client rebuilt and passed its isolated gmk package suite
(`account-defaults-drain-gmk.log`). This is not a complete core remount.

A separate synthetic-test client (before the account-defaults change) ran in
a new gmk browser fixture against a new issuer and new isolated database. It
passed automatic upgrade, authenticated sync, Space/bookmark/profile edits,
and restart (`core-browser-fresh-20261226x.log`); its backup, stopped user
archive and database were retained and its lock released. This run did not
test guest merge, account switching, or the newer account-defaults changes.

Session-restore saves now report write failure to the coordinator. A failed
save retains its dirty bit and schedules a retry; a legacy account switch is
held instead of loading the next account over that unsaved state. This is one
sidecar prerequisite, not a complete core-account drain or remount. Other
sidecar writes and archive restore completion still need durable drain logic.
The normal x64 client rebuilt (`restore-save-retry-build-v2.log`) and its
isolated package suite passed on gmk (`restore-save-retry-gmk.log`); the
fixture was retained and lock released. That suite does not inject restore
file failures or exercise an actual browser account switch. A separate
synthetic-test client and bundle were built, but its browser runner writes to
the previously used synthetic sync account; no browser run was started against
that shared state in this continuation.

Pending archive restores now retain the generation of their source store and
are held if another account has been opened, before reading any archive row.
This prevents a stale queued restore from touching same-ID rows in the later
account. A generation mismatch remains pending; this is not a completed
account drain or remount, and a real browser restore test is still required.
The x64 client rebuilt successfully (`archive-restore-generation-build.log`).
Gmk timed out before acquiring its lock; nuc loaded the rebuilt DLL and passed
the closed-cutover preflight, then its application policy blocked the first
standalone test. The nuc fixture was retained and its lock released
(`archive-restore-generation-nuc.log`).

The accessible core checkout now has a read-only `Store::receipt_for_request`
that checks the mounted store and request digest before returning a receipt.
The focused Rust test covers absent receipt, reopening, mismatched inputs and
wrong store. This method is not exposed through the host ABI and is not a
guest merge; it does not establish complete guest snapshot or merge semantics.

The guest transfer host now verifies a dispatch result by querying the
backend's operation-bound outcome before persisting the host receipt. A missing
or different lookup leaves the intent held and a later attempt queries rather
than dispatching again. The focused test passed locally and on gmk
(`guest-transfer-verified-v2/gmk.log`); the gmk lock was released. This is a
protocol guard using a fake backend, not the missing core merge or a restart
test of its durable evidence. Existing core command receipts are committed in
the same SQLite transaction as individual commands, but bookmark and pin
imports remain separate operations and cannot provide a whole-guest receipt.

On core-account retirement the coordinator now stops new automatic archive
scans, while leaving the poll that settles already-issued closes and restores
running against the old store. It refuses a new prepared core mount while its
account-local sidecars remain attached, even after the core worker joins.
This is a fail-closed handoff fence; it does not yet detach, remount, or resume
the new account.

Archive close completion now latches whether the close succeeded or was
refused, retries a failed archive commit/removal without issuing the close
again, and refuses to write if the archive store's generation changed. A
failed SQLite removal commit is rolled back before retry. The portable policy
test covers both write-failure paths, latched outcomes and wrong-generation
refusal. It does not exercise a real browser close or SQLite I/O failure.

Account remount still needs a complete old-sidecar drain. In particular, a
restore can successfully create tabs while archive-row removal fails; its
post-dispatch removal state is currently retained only in memory. The archive timer,
notification and completion callbacks can reenter while work is in flight,
and dirty activity writes and restore saves do not expose a durable-success
result. A queue-empty check alone would incorrectly authorize a switch. Do not
drop pending records or reopen another account until a lifecycle-safe drain,
durable failure handling and actual cross-account browser tests exist.

The concrete missing atomic guest-merge contract and recovery requirements
are recorded in `docs/guest-transfer-core-dependency.md`. Linux main still pins
`328a7226694b35c6cac0daa546ce946bc487dbdc`, ABI 1.69; the Windows candidate
remains ABI 1.70. Older browser versions still do not honor the external
rollback hold or cooperating leases, so held preparation is not installation.
No cutover gate was opened.

The updated x64 client compiled and linked successfully in
`out/data-core-migration/archive-retry-final-client` (build log
`archive-retry-final-build.log`). The host archive-close policy test passed.
The gmk attempt timed out before acquiring its lock. On fallback nuc, a fresh
fixture loaded that exact client DLL and passed the closed-cutover package
preflight, but Windows refused to start the first standalone test executable;
the runner stopped and released its lock. See `archive-retry-final-nuc.log`.
Thus this build has not passed the remaining Windows tests, real browser
account-switch/restore tests, or the requested end-to-end release gates.

Continuation: gmk became reachable and the complete isolated package suite
passed for the same DLL (`archive-retry-gmk-q.log`), including startup, held
rollback preparation, runtime binding, UI queue, guest guards and journal,
inventory, and archive-close policy. Its machine lock was released. These are
not browser end-to-end tests. A locked nuc diagnosis
(`nuc-start-diagnosis.log`) identified the executable startup failure as
Windows application control policy blocking the file; its lock was released.

The accessible core source is `out/data-core-migration/core-source` and has
existing uncommitted Windows changes to preserve. Its guest-shaped import test
(`crates/phi-runtime/src/import_settings_tests.rs`) imports a never-synced
legacy store under its own storage ID; it does not demonstrate an atomic merge
into an existing account. Further core implementation and full-fidelity tests
are still needed before concluding the required contract is satisfied.

## Interrupted continuation: synthetic rollback admission (2026-12-26)

After reconnecting, the prior build log showed success and the gmk journal test
showed success and a released lock; the journal test was not repeated. A new gmk
fixture ran the previously outstanding client smoke test against that build.
Terra then added a bounded, duplicate-rejecting guest inventory comparator. It
rejects empty inventories because equality alone cannot prove a complete guest
snapshot. It is an isolated primitive, not a snapshot or transfer backend.

Synthetic rollback archive admission now rejects Windows-ambiguous paths,
device names (including superscript aliases), alternate streams, empty and
parent components, file-as-directory collisions and symlinks before creating
output. The retained v27 Windows archive still passes. Focused tests refused
18 unsafe or mismatched archive/source cases and confirmed source preservation.
The synthetic materializer, checkpoint exporter and local-row projector refuse
Python optimized mode because their safety checks use assertions. These changes
do not provide a shipping rollback installer.

The retirement path now schedules the join before UI cancellation can destroy
the dispatcher owner. Its barrier stays raised until both the worker has
stopped and UI cancellation has finished, even if either finishes first. Native
tests exercise reentrant replacement, early worker completion and binding
destruction during cancellation. This remains a safety barrier, not a completed
account-switch remount.

The x64 candidate client rebuilt and linked with the current changes
(`guest-inventory-final-build-v2.log`). The exact DLL was loaded in a fresh gmk
fixture with cutover closed, and startup, held rollback preparation, retirement,
queued UI, guest route, journal-protocol and inventory tests passed
(`guest-inventory-final-gmk.log`). The gmk lock was released. The separately
run Windows filesystem-journal tests are `guest-transfer-journal-win/gmk-v4.log`;
they cover read-back and altered-receipt refusal, not a concrete import backend.

Terra checked the pinned core ABI before attempting to wire that backend.
`ReadSnapshot` is a presentation view; the Pin view omits dormant Pins,
other-scope backups and held sync input. The existing bookmark/Pin import
commands are separate transactions and can skip or transform data. The legacy
migration session builds and activates a replacement store; it is not a merge
into an existing account. A safe guest transfer therefore still needs a
core-owned, versioned complete snapshot and an operation-bound destination
merge that commits all mappings and a durable receipt atomically, plus a
post-restart outcome query and writer/lease rules. Running existing commands
one by one would expose partial imports and cannot prove exactly-once recovery.
The current inventory comparator and journal deliberately do not claim to
provide that missing core operation.

## Retirement barrier, guest journal and held rollback (2026-12-26)

The coordinator and successive `SessionBinding` instances now share a
retirement barrier. It is raised before UI cancellation can reenter, and remains
raised until UI cancellation has finished, the old runtime's `Stop` has joined
and the retirement closure has dropped its runtime owner. The join is scheduled
before cancellation callbacks, which can destroy the binding or its owner. A
replacement binding cannot start while it is raised. Tests cover reentrant
replacement, a Stop blocked on another thread, early worker completion, runtime
destruction, binding destruction during cancellation and subsequent admission.
A queued native-effect callback
may independently retain a lease after the runtime owner is dropped; the real
writer/identity leases still refuse conflicting mounts. A complete account
switch still needs to drain those callbacks, prepare a validated new mount and
perform its remount; this barrier does not implement that flow.

Terra added an isolated guest-transfer protocol and Windows journal. The journal
uses a fixed, locked, local directory, create-only bounded records, flushes
records and directory entries, and refuses unsafe paths, links, partial records
and conflicting attempts. A resumed record is flushed before use, and a stored
receipt is rechecked against the backend's operation-bound durable evidence;
a nonempty file alone is never proof of an import. Host tests and synthetic
Windows journal tests, including altered receipt and read-only record refusal,
passed on gmk (`guest-transfer-journal-win/gmk-v3.log`). These are process and
filesystem tests, not physical power-loss evidence. The backend is currently an
abstract interface: there is no concrete guest snapshot, verified import,
source/destination lease wiring, cleanup or account remount. A crash after the
intent is written but before dispatch is conservatively held until the backend
can prove its outcome. Production guest transfer is not enabled.

Held rollback preparation now validates the external rejoin hold as a fifth
disjoint root and derives it from the canonical restore destination. gmk tests
cover hold/live overlap and a restore path with dot components and a trailing
separator (`backup-path-v3/gmk.log`). This does not install a rollback or make
an older browser enforce the hold. The synthetic checkpoint exporter also refuses
inbound acceptance versions other than the version it emits; its ten negative
receipt/replay cases passed without changing the source database or WAL.

Production cutover stays `{true,false,false,false}`. Fresh/guest bootstrap,
guest transfer and account-switch remount, shipping rollback installation,
and the remaining deletion, held-state, UI/split/undo and end-to-end gates are
unfinished. No commits or pushes.

## Account isolation and guest-transition fence (2026-12-26)

Terra added per-binding lifetime guards to the coordinator's queued native
effect completions and sync events. Retirement or failed binding invalidates
the token before a later session can receive old work. `UiSession::BindQueued`
also fences queued views, completions, admissions and worker posts; retirement
invalidates its token before dispatching cancellation callbacks. The store's
existing monotonic-generation check is retained. The native tests exercise
retirement, failed binding, destruction, reused-generation refusal and delayed
queued work across a rebind. They do not establish a complete account-switch
remount or real browser account-switch flow.

Both guest-to-account entry points now refuse the legacy path-based guest
transfer when the store route is not legacy. The coordinator keeps the current
access and guest data, and onboarding asks before recording completion analytics
or advancing its signed-in phase. A warning is shown at most once per signed-in
subject; it currently falls back to English. Authentication may already have
completed. This is a safety fence, not a guest transfer or a retry mechanism.
The route-policy truth table passed; the blocked coordinator/onboarding path has
not been exercised in an actual core guest browser because guest activation is
not wired yet.

The final x64 client was cross-built and linked with the pinned test package
(`guest-guard-final-build-v5.log`; the two concurrently changed client objects
were forced to rebuild first). Its DLL load with cutover closed, startup-fence,
signed-in discovery, held rollback preparation, runtime binding, queued UI and
guest-route policy tests all passed on gmk (`guest-guard-final-gmk.log`). The
earlier v2 build failed with invalid UTF-8 diagnostics despite unchanged, valid
source and SDK files; a four-worker retry and the forced-object final build
passed. The cause of that compiler failure was not established. The gmk lock was
released and synthetic fixtures retained.

Production cutover remains `{true,false,false,false}`. Guest/fresh bootstrap,
durable core guest-to-account transfer, account-switch retirement and validated
remount, shipping rollback installation and the remaining UI/split/undo and
deletion/held-state matrices still require implementation or end-to-end tests.

## Backup path admission hardening (2026-12-26)

Backup and rollback path admission now rejects embedded NUL characters before
any Win32 call, and compares normalized directory components in both directions.
This also treats a drive root correctly: a backup may not be inside its source,
and an existing ancestor cannot be used as the backup. The upgrade host applies
the same rule before acquiring its lease or reserving a journal. No cutover
validation flags were changed.

The native Windows safety suite was cross-built and run under the gmk machine
lock (`backup-path-v2/gmk.log`). It passed the embedded-NUL source/destination,
volume-root overlap, and ancestor-backup cases, plus the existing backup,
rollback-copy, journal and interruption coverage. The new cases verify that no
partial destination or upgrade journal is created. This is synthetic filesystem
coverage, not physical power-loss or reparse-point race verification.

Terra proposed releasing the process-wide Chromium startup mutex on failed
preparation. Review rejected that change: after a partial migration it could
allow an older browser to open the tree while the blocked process still shows
its error dialog. The existing fence is retained until process exit on failure.
The preliminary client build and gmk tests in `backup-path-client-gmk.log`
included the rejected proposal and are not final-build evidence.

## Published bookmark deletion and held older-browser rejoin (2026-12-26)

The desktop failure was a focus problem: the Library was still showing
Downloads while another synthetic window overlapped the target. Raising the
owning shell immediately before the click opened Spaces; the v26 rerun then
created the folder clone. Its synthetic JWT had expired, so the service
rejected sync and the clone was retained in the stopped v26 archive. The old
issuer files were preserved, a fresh six-hour synthetic issuer was made, and
only the isolated service was restarted. The harness now requires an
authenticated clean round before making a clone and refuses a rejected token.

With the renewed isolated issuer, desktop v27 cloned a folder and child,
published them, deleted them, and observed clean rounds after deletion. A
normal explicit Sync Now was also requested. The original rows were preserved.
The stopped core archive is `phi-cu-core-integration-20261226-v18-desktopv27-user.zip`,
SHA-256 `b2ad492bcf15b45c6774fe839ac473b016263c446055fbe6e35ded56a6a584bd`.

The prior typed rollback verifier refused the stopped checkpoint because the
two accepted deletions also had replay arrival records. Its synthetic-only
extension binds each terminal bookmark cursor, tombstone arrival and older
superseded arrival to the exact typed, accepted deletion request and receipt,
server identity/version, tag and birthday. Any unbound terminal cursor or
other unresolved arrival remains refused. `rollback_bookmark_deletion_test.py`
accepted the real stopped checkpoint and rejected ten altered evidence cases,
including an extra unbound terminal cursor, without changing the source. The
incremental reproducible source change after the existing settlement patch is
`patches/phi-data-core-windows-rollback-bookmark-deletions.patch`. This is a
closed-copy test verifier, not a shipping rollback installer.

The held synthetic exporter now writes the two legacy bookmark tombstone
cursors. The independent Windows legacy adapters read the v27 projection on
gmk: 39 Spaces, 14 local bookmark rows, two Pins, one rule and 13 settings,
with no outbound changes or deletions. The v2 projection test additionally
checks the manifest's exact deleted-cursor count. The actual older browser
opened the projection offline and then replayed the isolated encrypted service
with zero commits. One intentional later Space edit was accepted with its
response interrupted; recovery and restart did not repeat it. There were 118
HTTP 200 requests: five pulls, one intended commit and 112 key/enrollment
requests; the proxy recorded no error. The stopped check passed 58 cursors,
including both retained tombstones. Full replay refreshed their retention
timestamps without changing their server IDs or versions; the check refuses
timestamp regression. The stopped legacy LocalStore contains neither deleted
GUID and retains the source folder. The complete older tree and hold are
`phi-cu-general-rejoin-20261226-v27-stopped-user.zip`, SHA-256
`30d1be5fbc0dfd6745e31d087fc02747aa35d7e4254b560744e15c476a43effb`.
Logs: `desktop-v27-gmk.log`, `general-projection-v27-v2-gmk.log`,
`general-older-rejoin-v27-gmk.log`, `general-rejoin-v27-final-settlement-v2.log`.
The expected WebSocket timeout is the intentionally interrupted response.

The current Linux main tree is `693ba5182c086adc1472bf82b6501b671734e899`;
its model tree remains `82d5f2c8c9f3a53cfd15fe4d22c6b38f3c7d5696`, and its
lock still pins `328a7226694b35c6cac0daa546ce946bc487dbdc`, ABI 1.69. The
Windows candidate remains ABI 1.70. This comparison is not full platform parity.

Release remains blocked: automatic production cutover is disabled; held-copy
projection/rejoin is synthetic tooling, not shipping rollback installation;
older processes cannot enforce the hold; other deletion/held-state families,
fresh/guest/account-switch startup, and remaining UI/split/undo cases still
need implementation or validation. No commits or pushes.

## Desktop deletion witness continuation (2026-12-26)

The retained v25b test initially issued a desktop command before the browser
published `CDPAgentSocket`. The desktop harness now waits up to 120 seconds for
a fresh, nonempty two-line pointer and a synthetic app process before reporting
ready. The existing v25b browser eventually published its pointer; a resumed
`published-clone-deletion` request then failed with `published clone missing`
before the deletion step (`desktop-v25b/reply-002.json`). This does not verify
publication, synced deletion, or rollback. Preserve this failed evidence and
diagnose the Library interaction before repeating the witness.

The local Linux core `space_deletion` integration test passed all three frozen
schedule/uncertain-hide cases using the installed stable toolchain. This is not
an end-to-end Windows deletion test. Python compilation of the harness and both
repository whitespace checks passed. Production cutover remains disabled.

## General synthetic rejoin and composite Space routes (2026-12-26, in progress)

The existing branch and all prior changes/backups remain intact. No commit or
push. Shipping cutover is still `{true, false, false, false}`; the pinned Windows
package was not replaced. No duplicate Chromium build was started.

Rechecked Linux `main` through the authorized GitHub connector: root tree
`1a0a6c97bdef3a5609608773a50c2c437fd8cf82`, data-core model tree
`82d5f2c8c9f3a53cfd15fe4d22c6b38f3c7d5696` (unchanged). The immutable views,
serialized host callbacks, typed receipt handling and fresh-view completion
remain aligned with its current integration. Linux's README still requires
preserving and testing earlier store fixtures across core pin upgrades.

### Verified larger older-browser rejoin

`general-older-rejoin-v1-gmk.log` passed the actual older browser (0.13.0.41,
Chromium 158, with the previously documented synthetic token hook) against the
complete stopped v9 Chromium 160 native tree. It retained 12 native profiles,
19 Spaces, six synced bookmarks, all 24 stored tab/root rows and 13 settings,
including active-core profile rename, Space rename and bookmark edits. Original
native files, original LocalStore and old sync files were retained beside the
new synthetic projection. No original archive was overwritten.

The standalone Rust `rollback_settlement` verifier reuses the mount's typed
native/lifecycle/journal validators. The exporter then checks account/backend,
store incarnation, activation, clock floor, per-kind replay/enrollment state,
settled cursor provenance and local/held intents. Reviewed terminal histories
are accepted; unknown, incomplete or unresolved histories stay held. The v9
copy has 22 completed native records and 38 cursors. Settings/Space baselines use
the old engine's payload form; bookmark/Pin/rule cursors retain full envelopes.
Profile metadata is retained separately because the older engine does not write
that family. Pin tuple conversion rejects case-folding and ambiguous keys.

The independent Windows verifier loads the projected LocalStore using the real
legacy adapters and runs `SnapshotSpaces`, `OwnedSnapshot`, `OwnedTombstones`
and the settings codec. It caught a real bug: truncating a native nanosecond
creation date made one bookmark one millisecond older and produced an unintended
outbound difference. Conversion now uses the core's nearest-ties-away-from-zero
wire rule. The original higher precision remains in the core backup. Corrected
projections exactly matched every baseline (`general-projection-v3-gmk.log`).

The native older-browser witness forced a full encrypted replay and observed
**zero commits**. It then edited through the production UI API and terminated
the browser after the service accepted the commit, before delivering the HTTP
response. Recovery and restart preserved all tested rows, with **no duplicate
commit**. Total transport evidence: 86 requests, five pulls, one intended commit,
all HTTP 200, no proxy error. The fixture and its hold remain at
`C:\phi-cu-general-rejoin-20261226-online-v1`; the service exited 0, processes
stopped, temporary token removed, tunnel closed and machine lock released.
The transport log is `phi-cu-general-rejoin-20261226-online-v1-transport.json`.
A separate read-only final check passed for all 25 Space/bookmark cursors,
settings baseline and entity identity, birthday/marker, all profile/Space
mappings and a non-regressing HLC (`general-rejoin-final-settlement-v2.log`).
The WebSocket timeout in this run is the deliberately interrupted response.

Five existing unsafe-checkpoint cases and ten new native/lifecycle/identity/
clock/replay cases were refused. Process-death tests verified that partially
written database/checkpoint outputs retain a durable hold, lack a completion
manifest, cannot overwrite prior evidence, and leave source database/WAL hashes
unchanged. See `general-rejoin-negative-tests.log`,
`general-rejoin-safety-tests.log`, `reverse-v9-nearest-tests.log`. The complete
new held materialization is `general-rejoin-v9-native-v2.zip`. The failed first
materialization (Windows ZIP directory separator handling) is also preserved.

### Composite UI work

Space create/update now use a sequence of typed core commands, wait for each
receipt and its fresh immutable view, and explicitly return partial progress.
They never undo a partial operation by deleting newly created user data.
The Space forms submit asynchronously; activation follows successful completion.
Local palette serialization reuses the production manager's lossless encoding.
A failed form request ends its theme preview. Legacy undo keeps its synchronous
path and remains refused on core until its own full row restoration is mapped.

The first native composite run (`composite-browser-v10-gmk.log`) saved creation
and the name edit but found a revision conflict before the theme step. Its
complete stopped tree is retained, SHA-256
`848a159021737151febcd0a19e81cf1eac210451fa9f132f6fea2f4b705fe0b3`.
The initial fix retried only explicit StaleRevision rejections, at most three times,
after a fresh view proves the target Space unchanged. Every rejected attempt
keeps its receipt identity; the next attempt gets a distinct ID. Unknown outcomes
are never replayed and concurrent target edits still return partial conflict.
Native composite v13 and v14 passed create/update, durable response fields,
stale-revision unit coverage, authenticated encrypted publication and restart.
v14 made no manual sync request. The stopped v13 new-Space cursor had accepted
server version 259, byte-equal server/reconciled payloads and no local/pending
intent. The earlier v11/v12 60-second waits remain preserved as failed evidence;
they do not establish a failed sync round (v12 reported zero failed rounds).
The core permits a two-minute interrupted Profile review; the witness now waits
through that interval and still requires a later successful round.

The explicit `syncNow` control route now queues core RequestSync when core owns
the account; setup operations still refuse instead of opening the old key layer.
Synthetic traces include typed sync request outcomes and reduced SyncReport
fields, never credentials or HTTP bodies. Removed the coordinator's redundant
foreground request after each local receipt: the core worker already schedules
accepted local edits with its own coalescing window. Native v16 preserved a
partial create when three immediate stale retries were exhausted during sync.
The new retry scheduler backs off 250 ms to 2 s, at most six retries (7.75 s
total), still comparing the exact original target row in a fresh view. Step
and attempt occupy separate operation-ID bytes. Retirement cancels deferred
callbacks; unknown outcomes and creates are never replayed. Native v17 passed
composite create/update, automatic encrypted sync and restart, plus backup and
12 interruption-boundary tests. Its stopped tree SHA-256 is
`951f984468e3c3b119a1a4b8861269a6afa52975cebdd9c649237b54a6a60683`.

Pin creation/placement now uses one scope-fenced CreatePins command and waits
for its receipt and fresh view. Both control dialects route through the core;
the older remove route also waits for a durable receipt. Library New Pin,
Bookmark and Folder now use asynchronous completion and report failure without
inventing an ID or touching the legacy store. These Library prompts still need
a direct desktop interaction witness. Native v18 passed Pin command/unit,
migration safety, composite creation, Pin/rule creation and encrypted sync, but
failed its Pin-list assertion on restart; the exact row remains in its stopped
database. That archive is retained with SHA-256
`1ba476579981460a835170e4c1551a7dda7d620a9b80fc7fb0bf7c62301b87f3`.
The reader incorrectly required an active Space for profile/app-scoped Pins;
scope-appropriate ownership checks and empty-Space regression coverage are now
implemented. The corrected client passed two native restarts of that same
account (`core-refresh-v20-gmk.log`), retaining the original app and the
absolute-path-bound upgrade journal/verified backup. Before refreshing the app,
the runner compared every stopped user-tree file with its archived SHA-256.
It did not recreate upgrade authority at a new path. Post-refresh archive SHA-256:
`3237a2567abd25eeb960a076d5530cf92375cffe2977f2e4c2bbb1e8b7a9d96c`.
The unsettled v18 checkpoint is refused for online rejoin with all source
database/WAL hashes unchanged. Its later convergence reached 20 Profiles and a
successful sync round, while still reproducing the old Pin-list failure; that
failed witness and complete pre-fix tree are also preserved.

The v14 whole-account witness resumed the same archived synthetic account,
without edits or manual sync demand, and progressed 8 -> 11 -> 14 -> 17 native
Profiles followed by a successful round. The closed full archive is
`phi-cu-core-integration-20261226-v14-settled-user.zip`, SHA-256
`e6d913639a916d4f478f62e431b37b40902eb03ccc8d6cf962100baff0bd937a`.
Independent settlement passed: 34 terminal native effects, no pending entity
work, 17 mapped Profiles, 31 mapped Spaces, six synced bookmark/folder rows,
and 13 settings. Two duplicate read-only default-flag GET journals remain in
the core backup. The typed verifier accepts them only with zero dispatched
writes, the same current mapping, and a Ready journal for the identical intent,
enrollment epoch and security generation. A regression test proves that a
Ready adoption cannot substitute for a pending default-flag intent, and that
missing mappings, unfinished creation and uncertain writes still refuse.
All 15 prior unsafe-checkpoint scenarios passed again.

The exact v14 checkpoint was converted into `general-rejoin-v14-native-v3.zip`
and passed the independent Windows legacy adapters, including byte-exact
projections and no generated outbound changes. Profile/Space dates now use
TowardZero, matching their core wire projection; bookmark/Pin/rule dates retain
NearestTiesAwayFromZero. Boundary and process-death tests pass. The previous
intermediate projections remain retained.

`general-older-rejoin-v14-gmk.log` passed native older-browser offline reads,
full encrypted replay with zero commits, one intended edit interrupted after
service acceptance, recovery and restart with no duplicate commit. This uses
the same synthetic account and preserves the active-core composite Space edits.
The native UI checked all 31 Spaces, all 17 native profile IDs/names and all
three URL-bookmark contents; the independent verifier checked all six synced
bookmark/folder rows. Transport: 106 requests, five pulls, one commit, all
HTTP 200, no proxy error. Final read-only verification passed for all 37
Space/bookmark cursors, exact unchanged baselines except the intended Space,
settings identity, profile mappings, birthday/marker and a non-regressing HLC
(`general-rejoin-v14-final-settlement-v2.log`). The first check log is retained:
PowerShell's default non-UTF-8 decoding rejected the Unicode witness; explicit
UTF-8 fixed that diagnostic reader. Tests stopped their writers, removed the
temporary token, closed the tunnel and released the machine lock.

Rollback reservations now block both legacy startup and existing core authority,
including prepared core mounts. New held materializations reserve the Windows
`user.data-core-rejoin` directory durably before copying payload files. v4 adds
this external hold; its user data derives from the same verified v14 checkpoint.
The earlier v3 is the artifact used in the native online-rejoin run. No hold
release or shipping rollback activation was added.

Rollback materialization now correlates both database files and both possible
WALs with the full native archive before creating output. The original v9 copy
passes; mismatched databases/WALs, missing/extra WALs, missing databases,
case-colliding archive paths and symlink sources are refused. Seven negative
combinations pass (`materialize-source-tests-v1.log`). The v12 unsettled copy is
refused for online rejoin with unchanged source hashes. The larger native
witness derives its profile names, Spaces and bookmark expectations from the
exact checkpoint rather than fixed fixture counts. Post-recovery checks require
that only the deliberately edited Space advances its accepted baseline.

### Nonempty Pin/rule rollback and settlement

The same synthetic account, after active-core Space/Pin/rule edits, passed the
actual older browser offline, encrypted full replay, an accepted edit interrupted
before response delivery, recovery and restart (`general-older-rejoin-v20-gmk.log`).
There were **118 requests, five pulls, one deliberate commit, all HTTP 200**;
replay generated zero commits and recovery did not repeat the accepted commit.
The WebSocket timeout is the expected interruption. The old UI checked 20 native
Profiles, 39 Spaces, three URL bookmarks, one Pin and one URL rule. Independent
legacy adapters checked all six synced bookmark/folder rows, the Pin/rule and
13 settings byte-for-byte, with no generated changes or deletions. The complete
projection retains 45 tab/root rows and all original native/core data beside it.

The final stopped check passed **47 Space/bookmark/Pin/rule cursors**, with only
the intended Space advancing (`general-rejoin-v20-final-settlement.log`). It now
also requires completed replay of all owned kinds, unchanged enrollment identity,
exact cursor-key case and owners, and no pending owner/partner, held-profile,
refused, deleted or rekey state. Settings identity/baseline, birthday, mappings
and HLC floor are preserved. External rollback holds remain present; no release
permission was granted. All test writers stopped, the token was removed, the
tunnel closed and the machine lock released. The complete stopped older-browser
tree and external hold are retained locally as
`phi-cu-general-rejoin-20261226-v20-stopped-user.zip`, SHA-256
`7102dd1b530f81d72d7245d4a8677d789661e9fc272a561715bb7a1e200e33bb`.

The typed settlement verifier recognizes kind-15 immutable Rule publication
captures only after mount validators bind their content/digest to the exact root
request, and a decoded receipt accepts every live Rule in that request. Uncertain,
split, conflicted or withdrawn histories remain refused. It also rejects pending
Pin content/seed or Rule edit/deletion work. The real closed checkpoint passes;
eight corrupted/pending variants fail, with original database/WAL hashes unchanged
(`rollback-rule-settlement-tests-v1.log`). The prior v14 checkpoint also passes
the strengthened verifier. Reproducible source patch SHA-256:
`037b8ffb7402ba4df4593c09d1f9574bd7510e9d27c7d4b439a41abfd4a8dfdc`.

Latest client build: `composite-browser-build-v13.log` (239 files, success).
Native tab reader, composite retry/Pin command, backup and interruption tests
passed. Shipping core package/lock and cutover gates are unchanged. Library
prompt interactions are built but have not yet been exercised on the desktop.

### Follow-up: atomic clone routing (2026-12-26)

Cross-Space bookmark/folder clones now route to the pinned core CloneBookmarks
transaction. The request contains the complete immutable subtree in pre-order,
marks whole folders, names the target owner/parent/index, and refuses roots,
unavailable owners, invalid destinations, negative indices and over-1000-row
copies before dispatch. No legacy row-by-row copy runs on the core route.
Completion uses the existing durable receipt/fresh-view command owner.

`clone-client-build-v1.log`: client build passed (239 files).
`clone-native-routing-v1.log`: native Windows routing tests passed under the gmk
machine lock; evidence retained and lock released. This is a command-routing
witness, not a full browser clone/undo or sync-replay witness. Existing migration
backups and all earlier native evidence remain intact.

The later desktop continuation below implements held shipping rollback
preparation, atomic split saving and conservative clone undo/redo, and verifies
Library operations on gmk's active console. General undo/restore and online
rollback installation remain incomplete. No commit/push; cutover stays disabled.

### Desktop routes and held rollback entry point (2026-12-26)

The shipping client now recognizes `--phi-prepare-rollback=<absolute-prefix>`
before ChromeMain. It acquires Chromium's real startup fence and the device and
account/backend writer leases, validates the active upgrade journal and original
backup, then prepares `<prefix>-current` and `<prefix>-previous` as independently
verified envelopes. The current envelope retains post-upgrade work. The previous
envelope remains under the external rejoin hold. Identical retries verify the
existing copies; later source changes or partial/corrupt copies block instead of
replacing data. This command **does not convert active edits, launch an older
browser, or authorize online rejoin**. Those shipping steps remain incomplete.

Native gmk tests passed (`rollback-dispatch-native-v1.log`): signed-in discovery,
writer exclusion, current/old snapshot equality, held target startup, identical
resume and refusal after newer source work. The original backup is unchanged.

Sidebar and Library Duplicate now submit one core CloneBookmarks operation.
Clone undo/redo waits for a durable receipt and matching fresh view; undo removes
only its copied subtree, and redo makes new IDs. An intervening change to the
owner tree, another account/generation, unresolved command, or newer publication
refuses the inverse. Existing legacy undo is not used for these entries. Native
routing tests cover subtree membership, target owner, delayed receipts, and
refusal to erase intervening edits.

Stored bookmark pane edits and live split creation now use one core command.
Bookmark secondary/extra panes and Pin reciprocal membership are supplied at
creation. Live tabs bind only after the created IDs are published and only if
their URLs, tags and owning window still match the capture. Pin layout changes
use SetPinSplit with the current scope generation. Full Pin pane-content edits,
all split transformations, and their general undo matrix still need completion.

Direct Library desktop verification on the same migrated synthetic account
passed for New Bookmark, New Folder and New Pinned Tab: real prompts and input,
visible rows, corresponding immutable core views, and settled encrypted sync
with zero failed rounds. Evidence: `desktop-v23/` and `desktop-v23-gmk.log`.
Stopped full native archive SHA-256:
`a5493f8673c1b91e5fb56f0ec7d4557b6e6a07d538d3815753fcdb9be5dfac1a`.
An early desktop harness selected a window outside the synthetic process while
opening/closing Library; no data edit was sent there. The private input server
now restricts both HWND targets and foreground typing to the test app path.

The desktop probe also exposed an initial window arriving before the core Space
view: it had an empty Space binding and stayed hidden. The new binding path waits
for a fresh view, checks the window's native Profile, and reuses that same browser,
HWND and tabs. `desktop-v24/reply-005.json` verifies automatic visible startup
without a rescue window, Library Duplicate on a folder and child, keyboard Undo
removing only the copy, and Redo allocating fresh IDs. Both source rows survive.
The capture is `desktop-v24/capture-005.png`; encrypted sync settled with zero
failed rounds. Native split saving then returned durable ID
`4FB40D5D-104F-801A-9376-545295FDBCB1`; the stopped core row independently contains
both `http://127.0.0.1:9/split-left` and `/split-right`, vertical layout.

The exact post-desktop native archive is
`phi-cu-core-integration-20261226-v18-desktopv24-user.zip`, SHA-256
`66ffccb5db15efff492c6da5c0505928b9bb5be42b19f1577f4d825f07dab042`.
Its typed core settlement check passed (31 retained native records), and the
general held projection preserved 20 profiles, 39 Spaces and 52 tab/root rows.
The actual older Windows adapters independently compared 12 bookmark/folder
entities, two Pins, one rule, all 39 Spaces and 13 settings against the exact
settled cursor baselines, with no outbound edits/deletions.

`general-older-rejoin-v24-gmk.log` then passed offline older-browser startup,
authenticated full encrypted replay with **zero commits**, an intentional Space
edit accepted by the isolated service but interrupted before response delivery,
recovery and restart with **no duplicate commit**. Transport evidence contains
118 successful requests: five pulls and one intentional commit; the remaining
112 are enrollment/key-service requests. The stopped check verifies 54 cursors,
unchanged identities/baselines except the intended Space, birthday, mappings,
enrollment and non-regressing HLC. The full older user tree and hold are retained
as `phi-cu-general-rejoin-20261226-v24-stopped-user.zip`, SHA-256
`aa673c681884ac104e39b31376a6a6e0ed49e15aeae96a68c6d891ce8beff333`.

Five malformed checkpoint cases and ten native/lifecycle/identity/clock/replay
cases were refused. Process death while exporting leaves an unsealed held
output; a retry cannot overwrite it. The safety harness now selects a retained
effect by primary key rather than assuming a particular operation kind survives
compaction. Failed harness attempts remain alongside the successful v3 evidence.

The split-replacement route now submits one bookmark pane edit, binds only after
persistence and only if the incoming page/tag still match. It cannot fall back
to synchronous legacy writes. Pending editor callbacks also leave a newer live
navigation alone. The additional client build passed (`split-replacement-build-v5.log`);
native replacement-drag behavior is not yet verified. Multi-Pin content edits
remain explicitly refused because this pinned ABI has no atomic command for
that operation.

### Boundaries still held

The shipping entry point prepares verified held recovery envelopes. Conversion
and online rejoin still use synthetic verification tools, not a shipping
installer. General Windows rollback installation, full legacy-process enforcement, remaining
Pin scope and deletion/held-state matrices, multi-row Pin layouts, unknown
presentation fields, the remaining undo/split matrix, and fresh/guest/account-switch
startup still need implementation or validation before release gates can open.
The tested older browser cannot enforce the new hold by itself; these runs use
exclusive machine ownership and isolated endpoints. No owner-only blocker is
currently established. The core verifier's reproducible source is included in
`patches/phi-data-core-windows-rollback-settlement.patch`; the shipped candidate
package/lock and all earlier patches remain unchanged.

---

## Offline native downgrade passed on nuc (2026-12-26)

`test/data_core/run_native_downgrade.py` uses the pinned older browser bundle and
the complete stopped v9 Chromium 160 native user tree in a new fixture, replacing
only its LocalStore with the held reverse projection and retaining the original
SQLite file beside it. Local State and native profile files are not rewritten.
Input hashes are checked after transfer; no existing fixture is overwritten.

The gmk connection timed out before lock acquisition (`native-downgrade-v1-gmk.log`).
The authorized nuc fallback was reachable. Because DPAPI is machine-bound, the
original synthetic PhiAuth blob was retained as `.gmk-copy`, and only the same
reauthentication-required synthetic identity was resealed for nuc. No access token
was provided; sync/account/update origins pointed at loopback port 9. The online
hold was retained. No production endpoint or installed browser was used.

**Passed first launch and restart:** the actual older browser read 19 Spaces,
12 actual native profiles, the active core profile rename, the active Space edit
and moved/edited bookmarks through its production control API. See
`out/data-core-migration/native-downgrade-v1-nuc.log`. Fixture:
`C:\phi-cu-native-downgrade-20261226-nuc-v1`. Test processes stopped and the
exclusive machine lock was released. This proves the tested offline reads, not
cookie/password portability, every native database or safe online sync rejoin.

Still outstanding: general settled cursor/native-receipt conversion and online
rejoin with interruptions, remaining composite UI routes, and shipping rollback
dispatch. Cutover remains disabled. No commit or push; all backups and earlier
evidence preserved. No owner-only blocker identified.

---

## Reverse local-row projection after active browser edits

Added `test/data_core/reverse_local_rows.py`, a held-copy exporter for the Windows
LocalStore schema. It maps arbitrary profile/Space/bookmark counts, historical
bookmark roots, ordinary and paired Pin rows, stored tab metadata, BGRA assets,
bookmark extra panes, URL-rule targets and local Pin scope. It refuses hidden
Spaces, multi-row Pin grids, encoded images, pending scope conversions and
unreviewed schemas. Unsupported values are not silently discarded. Nanosecond
native timestamps project toward zero to Windows milliseconds; original precision
remains in the retained core backup. This is a synthetic verification tool, not a
shipping rollback dispatcher or authorization to reconnect an older browser.

The real v9 browser archive produced 12 profiles, 19 Spaces, 24 stored rows and
one settings row. Independent SQL checks verified the active Space rename,
bookmark edit/move, native profile rename and parent/owner references. A separate
process exited during the database transaction: the incomplete output retained
its durable online-rejoin hold, had no completion manifest, recovered SQLite
integrity and could not be overwritten. Source database/WAL hashes stayed
unchanged. See `out/data-core-migration/reverse-v9-tests-v2.log`. The first test
attempt's forkserver sandbox failure remains recorded; the corrected Linux test
uses an explicit fork context. Completion manifests use fsync and atomic rename.

General online rejoin is still held. The v9 store has 38 cursors across settings,
Spaces, bookmarks and profiles, and 22 retained native-operation records. The old
checkpoint exporter accepts only the earlier two-profile fixture and rejects all
native records; extending it requires typed settlement validation and independent
cursor/local-state comparison, not simply dropping that guard. Complete native
profile downgrade testing, remaining composite UI routes and production rollback
dispatch are outstanding. No owner-only blocker identified. Cutover disabled;
no commits/pushes; all original backups and evidence preserved.

---

## Native production coordinator path passed (2026-12-26)

`core-browser-integration-v9-gmk.log` passed automatic synthetic upgrade, Space
edit, folder/bookmark creation, atomic bookmark move and edit, durable native
profile creation/rename, authenticated encrypted sync, process stop and restart,
and matching persisted UI/store views after restart. The same synthetic account
was used throughout. Service exit was 0; the test stopped its processes, removed
its temporary token, closed the tunnel and released the exclusive machine lock.
The closed user archive SHA-256 is
`19837b971bc1a2cdd92d73c5d824fed00a763abadec019b9d1d6fa840bc83393`.
The archive and all pre-upgrade/earlier failure evidence remain preserved.
This is a restricted synthetic build, not validation of shipping cutover or
full general older-version rollback. Those gates remain disabled.

## Resumed native coordinator verification (2026-12-26)

Work remains on `feature/phi-data-core-migration`; no commit or push. Shipping
cutover remains disabled. No duplicate framework build was started.

Native runs v4–v7 retained their separate fixtures and backups. They exposed and
fixed an incorrect legacy mutable Space lookup in bookmark control routes and
blank lists during refresh. BrowserStore now retains the last complete immutable
publication for display; mutation admission still uses the fresh revision.
Native Space, profile and tab adapter tests passed (`space-display-gmk.log`,
`profile-display-gmk.log`, `tab-display-gmk.log`); portable store routing passed.

The host now distinguishes `UNKNOWN_EFFECT` from fatal completion errors, so
an already retired effect does not terminate the account. The portable runtime
test checked accepted, expired, invalid and busy statuses, malformed input,
secret completion and joined-close fence retention. The synthetic browser build
passed. Run v7 passed encrypted sync and Space/folder/bookmark creation, move and
edit, then stopped at profile creation (`create_failed` after name checking).
The account remained active. This is not a full migration/restart/rollback pass.
Run v8 identified `StoreErrorCode::kStaleSession` during the native name check.
Creation now retries that exact idempotent operation at most three times in the
same mount, preserving its operation ID. A portable test passed for the retained
ID, old-ticket rejection, receipt/view completion and unknown-outcome refusal.
The updated Windows build and native run v9 passed. Unknown native outcomes are not retried
with new IDs.

The v7 closed complete synthetic user archive was copied and verified:
`phi-cu-core-integration-20261226-v7-stopped-user.zip`, SHA-256
`13f3ee972364e6588299b0a3ef2d4ecee4d40322e1b768e375a28f58df5e52a8`.
Original backups and earlier partial-sync evidence remain intact. General reverse
export, arbitrary active-edit older-browser rejoin, remaining composite UI routes
and fresh/guest/account-switch startup remain unverified. No owner-only blocker
has been established.

---

## Native browser, production startup owner and isolated sync continuation

The full Chromium build completed (7,783 resumed steps, then a zero-step
incremental check). The separately built `phi_client` scaffold target also passed
(5 steps). No duplicate full build was started. Preserved build evidence is in
`out/data-core-migration/native-framework-resumed-steps.log`,
`native-framework-resumed-build.log` and `native-scaffold-steps.log`.

Staging now validates the executable's embedded assembly manifest, required Phi
client-host exports and the production import ordering. Two earlier bundles were
retained: an obsolete Phi.exe had a Chromium 158 assembly dependency, and generic
chrome.exe did not load the client DLL. The real scaffold uses Chromium
160.0.8195.79. A third test reached native create successfully but its ExitProcess
teardown crashed; the interruption witness now terminates only its own disposable
process without DLL teardown.

**Passed on gmk:** real Chromium startup mutex/singleton handoff; durable profile
create; interruption before the core receipt; rename; a second interruption;
restart lookups; independent Local State verification of one profile and its
persisted name; and torn-receipt refusal without redispatch. See
`native-framework-real-browser-v4-gmk.log`. All earlier fixtures and good/torn
receipts remain intact.

Production startup now has read-only DPAPI subject discovery and a concrete
pre-profile preparation path. It refuses missing/corrupt identity, unfinished
onboarding and unsupported guest/fresh layouts without guessing from directory
names. A one-use prepared mount holds both writer and backend/account identity
leases continuously across native startup, then transfers them to the worker.
Tests verify wrong-account and duplicate mount refusal, changes to native files
after the backup, immutable backup verification, and release after joined close
(`prepared-startup-gmk.log`). Discovery tests passed with synthetic credentials
including reauthentication and torn defaults (`startup-discovery-gmk.log`).

The coordinator now owns SessionBinding, FIFO UI dispatch, native effect replies,
subject-bound authenticated transport, and joined retirement before PhiAuth is
destroyed. Legacy account opening, guest recovery, orphan cleanup and legacy sync
are fenced on the core route. Production build passed with that binding
(`client-startup-binding-build.log`). Bookmark creation/folder creation and moves
now use typed commands and fresh receipt publications; native routing tests passed
(`tab-create-move-gmk.log`). Sidebar tree moves and control routes use this path.

A separate `--data-core-synthetic-test` build is restricted to dev hooks, a pinned
package, a migration-test output directory, `C:\phi-cu-core-integration-*`, the
subject `synthetic|user`, and loopback service port 18089. It does not change the
shipping validation constant `{true, false, false, false}`. Its first real
browser run automatically migrated and successfully completed authenticated
encrypted sync through the production coordinator. The first UI rename was
rejected as stale (published revision 49; durable rejection at revision 51), and
the Space stayed unchanged. Evidence is retained in `core-browser-v1-evidence.zip`
and `core-browser-v1-finding.json`. The run exposed a sync feedback loop; scheduling
has been changed to unlock transitions and confirmed local receipts, rather than
every publication/Ready event. The corrected browser build and rerun are pending.

Remaining: finish that native coordinator edit/restart witness, remaining async
UI paths (pins/splits/conversions/undo/images and pin scope/default-role controls),
guest/fresh/account-switch paths, and general reverse export plus older-browser
online rejoin after arbitrary active-core edits. Earlier online rollback evidence
is still bounded; it is not approval for general rejoin. Existing backups remain
unchanged; the original rollback zip still hashes to
`1ec798eff07600f9e8a925929722283519ae73522c62fcd9d74423d957f88607`.
No commits or pushes. No owner-only blocker has been established. Shipping
cutover remains disabled.

---

## Continued production settings, stored rows and startup exclusion

Work remains in the authorized `/home/jx/Phi` workspace. Existing edits and
backups were preserved; nothing was committed or pushed. The client remains on
`feature/phi-data-core-migration`. The previously clean, detached shared
`phi-client-core` checkout now has local branch
`feature/windows-data-core-tab-routing` for the tab façade changes.

`PhiPreferences` now routes all 11 ordinary core settings through typed,
revision-bound commands. Published values live in a separate projection; native
local-only settings keep their existing persistence. Core values never enter
`PhiPreferences.json`, and stale/retired routes cannot fall back to its writer.
Unknown peer values retain the displayed supported value within the account;
account/generation changes reset it. The coordinator publishes the corresponding
preference notifications without triggering the legacy sync publisher. The native
test caught and fixed an incorrect operation-ID length. The corrected test passed
on gmk, including saving/reloading the real preferences file and checking that
core values were absent from it (`preferences-core-final-gmk.log`).

The shared `PhiTabStore` has an optional immutable reader, supplied by the
Windows core adapter. Production sidebar/control reads now project owned Pins,
paired and 3/4-pane cells, bookmark trees, folder icons, and historical per-profile
default roots. Core's default-role holder is not substituted for a historical
default tree. Search-only legacy override titles remain metadata; the grid uses
the core title, matching Linux. Unsupported synchronous mutation paths are fenced
while routed. Basic title/URL edits, bookmark folder icon/layout edits and deletes
have typed core commands; converted control verbs answer only after the receipt
and a fresh publication. No optimistic legacy mutation occurs. Publication drops
missing-row native bindings only when the complete core view is fresh. The native
façade and command/receipt tests passed on gmk (`tab-reader-gmk.log`,
`tab-work-gmk.log`); the final title-metadata refinement also passed
(`tab-work-title-final-gmk.log`).

Startup exclusion now uses Chromium's actual
`Local\ChromeProcessSingletonStartup!` mutex, existing singleton window and
lockfile contract. It never truncates a stale lockfile, creates a user-data tree,
or terminates another browser. Handoff requires the acquiring thread, this
process's singleton window and the native exclusive lockfile. Failed handoff keeps
the mutex held. The acquisition is bound to the immutable validation gate before
ChromeMain; release is bound to OnFrameworkReady. Native synthetic tests cover
conflicting owners, same-thread recursive acquisition, wrong-thread handoff,
retained evidence and interruption recovery, including a child dying while
owning the kernel mutex (`startup-fence-gmk.log`,
`startup-fence-interrupted-gmk.log`: passed). The full Chromium profile witness
now uses this same handoff and will test it against the real singleton, not only
a simulated message window. Its former test client is retained unchanged in
`native-framework-client`; the new one is `native-framework-startup-client`.

The account-open and legacy sync constructors are fenced when core owns the UI
route. This is **not complete production startup ownership**: pre-profile account
discovery/preparation, queued native effects/auth transport, runtime retirement
and joined shutdown still need to be connected. `DispatchUpgrade` still has no
production account host, and the build validation gate remains
`{true, false, false, false}`. Fresh-install/account-switch handling must also be
validated before that gate can change. These are engineering gaps, not a request
for an owner-supplied core package.

Other remaining work: async creation/move/split/conversion/undo and image reads,
Pin-scope/default-role changes, full painted browser UI verification, and a general
active-core reverse exporter plus safe older-browser online rejoin. The prior
successful signed-in rollback/replay witness is still deliberately bounded; it
must not be mistaken for general rollback approval. The old backup archive's
SHA-256 remains
`1ec798eff07600f9e8a925929722283519ae73522c62fcd9d74423d957f88607`.

Final linked client build passed (`client-account-fences-final-build.log`). Its
SHA-256 is `8ee893c2358760e41fc2e528ab567df5fde269099ec37489a76a036d1284e502`.

The one existing Chromium user-service build continues without a duplicate.
Native browser outcomes and final client-build evidence are recorded below when
available. Package-pin and legacy SQLite namespace checks passed again; the
portable UI lifetime/retirement test passed with the new settings and tab code.
No owner-only blocker has been established. Cutover remains disabled.

---

## Production Space/rule routes and pinned static client package

Continued in the existing li workspace; Astra is a model designation. The
existing `phi-migration-native-verification.service` is still the only Chromium
build/verification chain. It stopped after 18,622 completed steps on the existing
DevTools raw-pointer container rule. The narrow fix uses `raw_ptr` in that set;
the exact failed compilation passed, failure logs were retained, and the same
exited service was restarted incrementally (10,101 steps remained). No commit or push, no backups replaced, no gates opened.

Production `PhiSpaceManager` now projects core Spaces into its read-only UI
model, retaining complete appearance and lossless Windows palette JSON. Lists,
lookups, default role and palette reads do not fall back to the old store while
core is loading, stale or retired. Rename, reorder, icon, theme, scalar slider
and linked-palette changes use revision-bound commands. Legacy saves and queued
legacy Space sync writes are refused while core owns the route. Publication
refreshes the browser UI; admission does not optimistically change either store.
The missing scalar-clear ABI is explicitly refused rather than mapping inheritance
(-1) to a pinned value. Creation/deletion/rebind and some presentation operations
still need coordinated native/undo integration and remain gated.

`PhiUrlRouter` now supplies core rules to the production editor and navigation
routing table. The editor keeps persistent IDs and its original revision;
conflicts/refusals preserve its draft, and successful saves close only after the
typed receipt and fresh publication. Default-role targets stay roles, null paths
stay distinct from `/`, unavailable native-profile targets do not enter the
routing table, and retirement clears it. Index-only legacy mutators are fenced.
The actual painted editor has compiled, but still needs native browser interaction
verification; the production router/manager tests use a mock framework surface.

The Windows package is now pinned by its exact manifest digest in
`data-core-windows-package.lock.json`. `build-client.py --data-core-package PATH`
verifies every member and client contract, statically links it, and rejects other
architectures or altered inputs. `PhiClientInitialize` performs a read-only ABI /
schema preflight when linked. This is package/startup preflight, not account
migration dispatch: the existing dispatch still has no production account host.
`LinkedBrowserRuntimeFactory` binds only these static symbols, with no DLL search.

A real client link exposed duplicate SQLite exports. The legacy client's public
and Windows-specific SQLite symbols are now namespaced at source compilation,
including all consumers; core's pinned archive is unchanged. No duplicate-symbol
suppression or binary rewriting is used. The exact normal release configuration
with the candidate package compiled and linked successfully.

Verification (all evidence retained under `out/data-core-migration`):

- `space-manager-core-nuc.log` and `space-manager-palette-gmk.log`: production
  manager lists, immutable reads, typed mutations, palette fidelity, stale and
  retirement behavior, and zero legacy writes passed under the machine lock.
- `url-router-core-gmk.log`: production navigation table, stable IDs/default role,
  exact-root path, revision conflict, deferred save, unavailable targets and
  retirement passed. Nuc refused this unsigned test under application control;
  its policy was left unchanged and the successful test ran on gmk.
- `client-static-core-isolated-build.log`: release client + pinned static core
  build/link passed, after preserving the two duplicate-symbol failure logs.
- `client-static-core-load-nuc.log`: the real built DLL loaded and its exported
  startup entry point passed ABI24/package preflight without creating the
  synthetic data directory. DLL SHA-256:
  `1485556fb15392916bb1a5dde7d76440430432b4d138d254ae989b71cec6c06c`.
- `sqlite-coexistence-gmk.log`: simultaneously open legacy/core databases,
  durable core edits/reopen/backup, preserved legacy data, complete palette JSON
  and a default-role exact-root rule passed with the real pinned core.
- `package_pin_test.py`: altered manifest/library and wrong architecture refused.
  `sqlite-namespace-verification.log`: no unprefixed legacy SQLite export remains.
  Framework header parity, the portable reentrant UI-session test
  (`ui-session-final-test.log`) and `git diff --check` passed.
- Original `signed-account-upgrade-rollback-gmk.zip` remains SHA-256
  `1ec798eff07600f9e8a925929722283519ae73522c62fcd9d74423d957f88607`.

Linux main's `datacore/README.md` was reread through the authorized GitHub
connector (blob `66ff366fa517137df911dd3e36a678c6187e606a`): family views,
sequence ownership, typed completion, retirement and secret handling remain the
alignment points. The added appearance fields preserve Linux's compact view.

Still incomplete: production account/startup ownership and quiescence handoff,
remaining persistent settings/Pins/bookmark routes, full native browser migration
verification, and a general active-core reverse exporter / older-browser online
rejoin. The earlier successful rejoin witness remains intentionally bounded.
No owner-only blocker has been established; shipping cutover remains disabled.

---

## Concrete startup-factory refusal checks

The native verification user service was inspected and remains active; no
second build was launched. The workspace hostname is `li`; local project docs
use Astra as a model designation. Work continues in the authorized
`/home/jx/Phi` workspace, without assuming a different remote machine.

The concrete Windows runtime factory now shares an atomic consumption flag
across copies of its `std::function`. Copying a prepared factory can no longer
construct two runtimes for the same attempt. Account/generation mismatches
refuse before consuming it.

`browser_factory_test.cc` links the real Windows BrowserHost, migration host,
kernel bridge and runtime adapter. It checks wrong account/generation, copied
factory reuse, and the currently closed build gate. The gate must refuse before
quiescence or any core call, create neither the user-data directory nor backup,
and retire/join cleanly. CoreApi is deliberately empty to detect accidental
access past that gate. This is a concrete refusal-path check, not successful
production startup or native-browser migration verification.

Evidence is below `out/data-core-migration/browser-factory-test` and
`client-factory-final-link.log`. The concrete refusal-path test **passed on gmk**
under the machine lock (`browser-factory-gmk.log`), and the final release-client
compile/link **passed**. The existing Chromium build remains active; native
browser verification has not run yet.
Shipping startup, the remaining UI routes and general rollback/rejoin still need
completion. Cutover stays disabled, backups/evidence are retained, no commit/push.
No owner-only blocker has been established.

---

## Runtime/UI ownership binding

The existing Chromium user service remains active; it was inspected without
starting a duplicate. Native-browser verification still awaits that build.

`SessionBinding` now owns the UI/runtime lifetime boundary. It binds the queued
UI callbacks to one account/generation, rejects duplicate starts, forwards native
effect answers only while attached, and retires the UI before enqueuing runtime
Stop/join on a separate executor. New mounts are refused until that join returns.
The queued retirement task owns the runtime independently of the UI object, so
closing/destroying the UI does not prematurely release the worker's leases.
Failed starts use the same retirement path. Cancellation callbacks may reenter
or destroy the binding; retirement detaches its members first.

`BrowserRuntimeFactory` connects this owner to the concrete Windows BrowserHost
and its upgrade/lease protocol. It verifies that the UI identity and generation
match the upgrade request before construction. The factory is single-use. The
production startup owner must supply ordered non-inline UI and retirement
executors, use the build validation gate, and keep UiSession alive until the
binding is retired. This factory is not yet wired into shipping startup; the
remaining UI families and general rollback still prevent that cutover.

`session_binding_test.cc` uses a fake runtime to verify duplicate admission,
account/generation delivery, immediate UI retirement, delayed worker join,
failed-start cleanup and destruction with a pending join. The concrete adapter
is compiled with the release client. These checks do not replace a full native
browser upgrade/rejoin test. Evidence: `session-binding-test/build.log`,
`session-binding-gmk.log`, `client-session-binding-build.log` below
`out/data-core-migration`. The ownership test **passed on gmk** under its
machine lock. The release-client build passed after 235 files; the final two
binding sources were forcibly recompiled, with the final dependency rebuild
and link recorded in `client-session-binding-final-link.log`. This test uses a
fake runtime; real BrowserHost migration/sync has separate existing witnesses,
and full native-browser integration remains pending.

Backups and prior sync/rejoin evidence are retained. Cutover remains disabled;
no commit/push, and no owner-only blocker has been established.

---

## URL-rule control routes

The existing native-verification user service was confirmed active and left
running. No duplicate Chromium build or native browser test was launched.

Core-bound URL-rule list/add/update/delete control verbs now use immutable
Rules views and revision-bound `EditRules` commands. Stable IDs replace legacy
index/generation aliases in this route. Updates preserve the original target
when it is absent from the request, and preserve the distinction between an
absent path prefix and `/`. Creates, updates and deletes reply only after typed
success and a fresh publication. Unknown IDs, dropped/malformed rows, stale
views and retired sessions refuse access. Core rows never pass through the
legacy URL-rule persistence writer. Old index-based coordinator mutators are
held while core is bound.

This is not complete URL-routing integration: the Settings editor's direct
router access, navigation table publication and other persistent families still
need conversion before the shipping account/runtime owner can bind core.
Automatic startup binding and general rollback remain gated.

`rules_ui_test.cc` checks stable IDs, preserved target, exact root path, unknown
and dropped-row refusal, receipt/revision/staleness and retirement. Its Windows
build and run evidence live under `out/data-core-migration/rules-ui-test` and
`rules-ui-gmk.log`: **passed on gmk** under its machine lock. The release client
build **passed** after compiling 233 files and linking the DLL
(`client-rules-ui-build.log`). These are adapter/build checks; the new verbs
have not yet been exercised inside the rebuilt native browser.

Linux `datacore/README.md` was reread read-only from main through the owner's
GitHub connection (blob SHA `66ff366fa517137df911dd3e36a678c6187e606a`). Immutable
family caches, single-sequence delivery, explicit retirement and typed receipts
remain the applicable reference. No Linux source was changed.

Backups and prior encrypted-replay/rejoin evidence remain untouched. Cutover is
disabled; no commit/push. No owner-only blocker has been established.

---

## Core Space list and rename routes

The existing user-service Chromium build was confirmed active and left running;
no duplicate build or native test was started. Native verification is still
pending its completion.

`UiSession` now exposes fresh immutable Space reads and a revision-bound rename
command. Unknown/unavailable profiles, stale views, empty names and retired
sessions refuse admission. The production coordinator's rename path uses this
command when core is bound. The control rename verb defers its reply until the
typed Changed/Unchanged outcome and a fresh publication. It does not edit the
legacy model or schedule its persistence writer.

The production Space-list verb reads core rows and default-role identity when
bound; unavailable core state is an explicit error, never a legacy fallback.
An empty core theme remains an inheritance marker rather than consulting old
preferences. Full settings/theme resolution and other Space operations still
need conversion. This does not enable shipping runtime/startup binding.

`space_ui_test.cc` exercises authoritative names/default role, unavailable
profile refusal, no optimistic rename, receipt/revision/stale-view handling and
retirement. Test/build evidence is under `out/data-core-migration/space-ui-test`
and `client-space-ui-build.log`. The Space adapter test **passed on gmk**
under the machine lock (`space-ui-gmk.log`). The release-client build passed
after 233 files. The final Space verb edit was then forcibly recompiled
(`client-space-ui-final-build.log`) and relinked separately
(`client-space-ui-final-link.log`). This validates the adapter and build; the
new control routes have not yet run inside the rebuilt native browser.

Cutover remains disabled. Backups and previous rollback/rejoin evidence remain
untouched; no commit/push and no owner-only blocker established.

---

## User-service build and queued UI bridge

Another session shutdown stopped the detached build after 611 steps (0 compiler
failures); no build or continuation process survived. The interrupted log is
preserved as `native-framework-interrupted-third.log`. After checking that no
duplicate existed, the build/native-test sequence moved to the transient user
service `phi-migration-native-verification.service`, with a nonblocking flock.
Its control group is under the user service manager's `app.slice`, independent
of the interactive tool process group. `systemctl --user show
phi-migration-native-verification -p ActiveState -p SubState -p MainPID` and
`framework-verification-state.json` must both be checked before any restart.
Do not launch a second build or repeat a completed remote stage.

`resume_native_verification.sh` runs the existing build followed by the retained
native verification continuation. Logs stay below `out/data-core-migration`,
including `native-verification-service.log`. The service was observed active
and compiling. This is not a passing native-browser result yet.

`UiSession::BindQueued` now supplies worker-facing view/completion callbacks and
marshals admission replies onto the same FIFO UI dispatch queue. It never reads
UI-owned state from the worker. Immutable publications are account/generation
bound; retired work and destroyed owners reject late delivery. Effects remain
on the runtime effect route. `ui_queue_test.cc` covers queued admission before
completion, deferred view installation, remount and owner destruction. This is
the bridge for later account/runtime startup binding; it does not enable that
binding or finish the other persistent UI families.

The queued bridge passed on nuc under its machine lock (`ui-queue-nuc.log`):
FIFO admission/completion, deferred publication, old-generation rejection and
owner destruction. gmk timed out before acquiring its lock (`ui-queue-gmk.log`);
no gmk mutation ran. The release-client rebuild **passed** after compiling 233 files and linking
the DLL (`client-ui-queue-build.log`). The native verification service remains
active; full Chromium/native results are still pending.

Cutover remains disabled. All backups and earlier sync evidence remain retained;
no commit or push, and no owner-only blocker established.

---

## Second disconnect recovery

The restart stopped the full framework build at **10,604 completed steps** of
that resumed graph (34 minutes); its final status was interruption by signal,
not a completed native-browser check. The release client build also stopped.
Both were confirmed absent from the process table before restarting. Their
logs and the previous continuation state are preserved with `interrupted-second`
and `before-second-resume` names under `out/data-core-migration`.

The framework build, its verification continuation and release-client build
were resumed detached. `second-resume-processes.json` records their PIDs/logs;
`framework-verification-state.json` records the native-test phase. The continuation
accepts `--resume-waiting` only for the pre-test waiting phase, so it does not
repeat staging or a prior remote test. Always inspect processes and state before
another resume. The release build resumed with **127 files** requiring compilation and then
**passed**, linking `ui-session-release-client/phi_client.dll` without development
hooks (`client-ui-session-release-build.log`). The framework build and native
verification continuation remain running; those are not yet passing results.

Completed before this disconnect and not repeated remotely:

- gmk production profile UI through UiSession: PASS, including retirement and
  zero legacy framework access.
- portable UiSession: PASS, including a callback-triggered remount and reused
  ticket isolation.
- older-browser online rejoin, response-loss interruption, same-root recovery,
  and independent encrypted replay: PASS for the bounded synthetic fixture.
- full development-client build: PASS (484 files).

The coordinator now explicitly retires pending UI work at the beginning of its
destructor, while callback dependencies remain alive. The successful resumed release build
includes this final lifetime change. Framework headers and whitespace checks
pass. The retained signed-account upgrade/rollback archive still has SHA-256
`1ec798eff07600f9e8a925929722283519ae73522c62fcd9d74423d957f88607`, matching its
prior backup audit (209 backup files and 213 retained-current files).

Cutover remains disabled; no commit or push. Full native-browser verification,
shipping runtime/startup binding, remaining persistent UI routes and the general
rollback exporter are still unfinished. No owner-input blocker is established.

---

## Resumed verification — older-browser rejoin and UI session

Cutover is still disabled. No commits or pushes; original backups and failed
partial-sync evidence remain retained. This is continued implementation, **not
completion of the full shipping migration**.

The timeout left both auth-hook client builds complete and the detached full
Chromium build running. It was not restarted. `framework-verification-state.json`
and its continuation log remain the authority for whether the real ABI 24
browser test has run. The native adapter compiled earlier; a pending full build
must not be reported as native runtime verification.

### Actual older browser, same synthetic signed-in account

The exact ABI 23 framework **0.13.0.41** and older client `bfa1bebe` now pass the
bounded synthetic rollback fixture on gmk under the machine lock:

- Offline: **3 Spaces**, including `Interrupted account edit` from active core.
- Online: authenticated pull displays `Legacy interrupted rejoin edit`; the
  actual old-browser control rename writes `Older browser rejoin edit`, sync
  acknowledges it, and the same user-data folder retains it across restart.
- Independent encrypted replay: **1 settings + 3 Spaces + 3 Profiles**, identical
  full replay and empty cursor delta. The third Profile is the already-retained
  failed-peer fixture, not a new rollback duplicate.
- Interruption: a loopback test proxy forwards the unchanged encrypted request
  to the isolated service, receives HTTP 200, then kills only the staged older
  browser **before delivering that response**. The same folder recovers with
  **1 pull and 0 repeated commits**. Across this witness there are **3 pulls and
  1 commit**, all HTTP 200. The recovered name is `Older browser interrupted
  edit`; independent encrypted replay again matches and the delta is empty.

Evidence: `older-browser-rejoin-online-final-gmk.log`,
`older-browser-rejoin-encrypted-witness.log`,
`older-browser-rejoin-interrupted-gmk.log`,
`older-browser-interrupted-transport.json`,
`older-browser-interrupted-encrypted-witness.log`, and two new database dumps
(`older-browser-rejoin-after.dump`, `older-browser-interrupted-after.dump`).
All are below `out/data-core-migration`. The test removes temporary bearer files
and releases its machine lock. The older binary is a development-hook build
with the documented token-reader patch; this is not a signed release test.

This does **not** authorize general online rollback. The bounded converter still
refuses arbitrary changed bookmarks/Pins/rules, new native profile directories,
held or unreadable data and unsettled work. Those remain in retained core data.
Neither the original rollback hold nor the shipping gate has been released.

### Production UI receipt/lifetime integration

`UiSession` now owns the coordinator's BrowserStore, ProfileWork and CommandWork.
It creates work owners after a complete view, routes completions only for the
same account/store/generation, automatically advances deferred profile replies
on publications, and detaches pending work before retirement callbacks. It
rechecks identity after a reentrant callback, preventing a prior mount's ticket
from reaching a newly mounted account.

`CommandWork` binds ordinary commands to store/revision and stable operation IDs.
It waits for a typed outcome and a fresh publication at that outcome's revision;
admission, stale views, interrupted outcomes and old callbacks cannot become a
successful UI reply. A completed command's typed intent (for example a requested
Pin scope change) still needs its later effect; callers retain that distinction.

`BrowserStore::Retire` now remains **Unavailable**, rather than switching to
Legacy while the worker could still be closing. A greater generation can bind
a new core mount. Legacy rollback requires a separate verified startup handoff.

The actual production profile-service test passes through UiSession on gmk,
including deferred creation, wrong-generation rejection, pending rename
retirement and **zero legacy framework reads/writes**
(`profile-ui-session-gmk.log`). The standalone retirement test also passes
(`profile-ui-retirement-gmk-retry.log`). Its first runner incorrectly observed a
null PowerShell Start-Process ExitCode despite test success; the runner now owns
a .NET Process handle and verifies the real exit code. The same harness correction
was applied to the pending native-browser test.

The full development client build passes: **484 files**, linked DLL
(`client-ui-session-build-retry.log`). Framework header parity and diff whitespace
checks pass. Portable UiSession/CommandWork checks and release-mode build results
are recorded below as they finish.

Remaining engineering: bind the shipping account/runtime owner and automatic
startup backend; convert all persistent UI families (Spaces and URL rules still
share a mutable legacy model); complete the general reverse exporter/rejoin
handoff and run populated-data, native-profile and signed release upgrade tests.
No owner-input blocker has been established. Linux's immutable views, owning
sequence, typed completions and explicit retirement remain the integration basis.

---

## Continuation after timeout — profile receipts and older-browser fixture

Cutover remains disabled (`{true, false, false, false}`), with no commits or
pushes. No original backup or partial-sync evidence was replaced.

The disconnected Chromium build had stopped at 23,339 steps. Its log is retained
as `native-framework-interrupted-20261225.log`. The resumed build is detached.
`framework-verification-state.json` records a detached continuation that waits
for it, runs a final incremental pass (source edits occurred during the first
pass), stages an isolated ABI 24 bundle and runs the real native profile test
under the machine lock. It stops on failure, never enables cutover, and never
uses the installed browser. Check this state/log before repeating remote work.
A pending build or prepared test is not a passing browser result.

Changes in this continuation:

- Native ABI now observes an existing physical profile and persists its
  incarnation. Missing/unreadable/deleting profiles remain unavailable; absence
  is never inferred. Directory and operation guards survive through the UI
  callback. The coordinator supplies current import/agent blockers.
- `ProfileWork` associates profile creation/rename with opaque operation IDs,
  admission tickets and one account/store generation. A typed successful
  receipt plus a matching fresh view is required before a UI success reply.
  Wrong tickets, duplicate operation IDs, stale views, unresolved outcomes,
  remounts and late callbacks cannot become successful mutations.
- The actual `PhiProfileService` uses this path for simple core profile
  creation and rename; the control rename verb now supports deferred replies.
  It never mirrors an admitted core rename into the old store. Composite
  Space/import/agent operations and deletion remain held pending their own
  complete command routes. The shipping account owner still does not bind
  `core_store_`/`core_profile_work_`; other families remain unfinished.
- Checkpoint fingerprinting detects WAL creation/removal as well as changes.
  A new fsynced positive checkpoint and five refused unsafe variants are
  retained separately from the earlier evidence.

Verification:

- `profile-work-final-test.log`: portable receipt/view, suffix, stale, duplicate,
  unresolved, remount and callback-lifetime cases passed.
- `profile-ui-commands-gmk.log`: actual production profile service, mocked
  framework/transport: creation and rename reply only after receipt + view,
  correct new profile/name, and **zero legacy reads or writes**.
- `native-mutations-observe-nuc.log`: native create/rename/observe ABI passed on
  nuc; the preceding gmk attempt timed out before taking its lock.
- `client-profile-final-build.log`: full Windows client build passed.
- `native-framework-object-check/verification.json`: exact final native source
  compiled with Chromium's own command, to a separate verification object.
  This is a compile check, not a real native operation result.
- `legacy-rejoin-checkpoint-fsync.log` and
  `rejoin-checkpoint-negative-fsync.log`: export and all **5** refusal cases
  passed without changing the closed source copy.

Older-browser work:

A client source snapshot of `bfa1bebe` was built with **development hooks**
solely to route synthetic auth/sync to the isolated service. The old engine and
store code are unchanged. One test-only auth hook patch, recorded with before/after
hashes in `older-client-source-bfa1bebe/source-provenance.json`, replaces its
512-byte environment buffer with a bounded size-query reader. The synthetic JWT
is 590 bytes; the original hook silently dropped it and reported `no_token`. It is not a release build or proof about a shipping release's
configuration. The first stage mixed the retained r158 executable with current
r160 resources and failed side-by-side activation before opening the data or
network. This failed root and bundle remain intact.

The exact local framework archive was then found and verified against
`framework.lock`: **0.13.0.41, x64, ABI 23**, SHA-256
`aa15cf307840ae852e9163875950960ef6070cdd3137305cd94eed2196f4f86a`.
No owner-supplied package is needed. `older-browser-pinned-bundle` contains its
matching runtime plus the older client and per-file provenance.

`materialize_browser_rejoin_fixture.py` is intentionally a bounded synthetic
witness, not the production rollback installer. It copies the original legacy
fixture to a new tree, maps the active-core Space edit/settings/cursors/mappings
and clock, and retains the original two bookmark roots. It refuses unsupported
row changes; arbitrary Pins/bookmarks/rules, held data, new native profile
folders and full active-core rollback are not yet handed off. Every output
keeps `ONLINE-REJOIN-NOT-AUTHORIZED`. The full retained core remains authoritative
for unsupported data. `older-browser-rejoin-pinned-gmk.log` records the actual
older UI offline/online/restart attempt; inspect its final result before claiming
online success. The offline stage has displayed **3 Spaces and the active-core
edit**. Final online results follow below once collected.

Linux alignment was rechecked read-only at main
`2bd8a2589eda3366eb0174e477cdca7d2aa1438c` (`datacore/README.md`): immutable
family views, one owning sequence, typed completion and explicit lifetime
retirement remain the integration pattern. No Linux files were changed.

No owner-input blocker has been established. The outstanding production routes,
full reverse exporter and end-to-end release validation remain engineering work.

---

## Current continuation — native profile ABI and legacy rejoin engine witnesses

**Cutover remains disabled; nothing committed or pushed.** Existing backups,
partial-sync evidence and failed fixtures are retained. Full production store
routing, automatic shipping activation and older-browser rollback are not done.

### Native profile implementation

The Chromium fork now has `phi_core_profile_operations.{h,cc}` and framework
**ABI 24**, with matching Windows compat header. Its asynchronous create/rename
endpoint binds the intent to account, **binary store UUID encoded as 32 hex
characters**, operation and requested name. It reserves a distinct native path,
keeps a 32-byte physical incarnation in that profile, flushes intent before
mutation, and independently reads/flushes Local State (and creation Preferences)
before writing a durable receipt. Rename collisions use a recorded suffix.
A later lookup never dispatches another mutation. A receipt can still answer a
creation after a subsequent rename; a changed incarnation or damaged receipt is
refused. A crash without enough persisted evidence remains unresolved rather
than inferring success from a display name. Creation/rename interruption before
such evidence is available still needs recovery/UI treatment.

The framework callback reaches `PhiCoordinator` through the dispatcher. The
coordinator binds replies to the original effect, refuses account changes, and
retains the writer fence until the asynchronous native operation finishes.
`NativeProfileRequest/Answer` validates binary IDs, 32-byte incarnations and
reply shape. The shipping core session owner is not yet installed.

`PhiProfileService` now routes a bound core view's profile lists, names,
availability and device-only classification through BrowserStore. Waiting,
stale and retired core views cannot fall back to legacy reads or mutations.
Core add/rename/delete UI command admission remains closed pending the complete
account owner and receipt flow; other store families still need conversion.

Verified so far:

- `profile-operations-gmk.log`: Windows durable intent/receipt primitive,
  forced exit 77 after its simulated native write, operation-bound recovery,
  no duplicate creation/rename, conflict and torn-receipt refusal. This test
  uses a simulated native backend, not Chromium.
- `native-mutations-nuc.log`: native ABI request/reply validation passed.
  A later correction encodes opaque binary store UUIDs as hex rather than
  treating them as text; its separate Windows test is recorded below when run.
- `profile-ui-route-gmk-retry.log`: the production profile UI service passes
  core reads, stale/retired handling and **zero legacy reads/writes** using a
  mock framework. nuc Application Control refused that executable; no policy
  was changed. gmk passed the same executable after a transient SSH outage.
- `client-core-profile-store-id-build.log`: full Windows client build passed.
  Initial framework adapter objects also compiled. A full Chromium rebuild is
  in progress; real-browser `framework_profile_client.cc` creation/rename/
  restart tests are prepared but have **not yet run**. ABI 24 needs its matching
  rebuilt framework; the existing ABI 23 DLL cannot be substituted.
- Pre-rebuild framework/client artifacts were retained under
  `older-abi23-framework`, with hashes and provenance caveat. They have not yet
  been certified as an older-browser rollback package.

### Synthetic older-engine checkpoint/rejoin

`export_rejoin_checkpoint.py` converts only the reviewed synthetic settings/
Space/Profile checkpoint from a disposable closed-core copy. It carries current
mappings, server IDs/versions, birthday, cursor provenance, settings baseline and
control high-water clock. It refuses unknown or pending requests/cursors. A
SupersededByPull batch is treated separately from a server acknowledgement and
independently checked against a newer version of the same server identity.
Unknown Profile payloads remain retained outside the older engine. An explicit
`ONLINE-REJOIN-NOT-AUTHORIZED` hold is written before output files. This is a
**test checkpoint converter, not the production reverse exporter**: full local
rows, native profiles, pending local intent, unreadable/held state and all owned
kinds still need the complete handoff.

`legacy_rejoin_engine_test.cc` runs the actual pre-migration Windows sync engine,
protocol/crypto and Windows marker/state/cursor/sidecar file stores against that
checkpoint. Its native Space surface is synthetic; its edits use the real
atomic file writer. Results:

- `legacy-rejoin-offline-gmk-b.log` / `-c.log`: **3 unchanged Space projections**,
  current mappings, settings, server versions/birthday and HLC floor loaded by
  the old Windows code. The first `-a` fixture failed because the test required
  a profile UUID on Default Space; the protocol deliberately omits that field.
  The assertion now checks this explicit special case; failed evidence remains.
- `legacy-rejoin-read-gmk.log`: authenticated rejoin **1 request, 0 commits**,
  no duplicate Space, no HLC regression.
- `legacy-rejoin-edit-gmk.log`: **4 requests, 1 commit**, acknowledged synthetic
  edit and subsequent replay. Independent encrypted witness verifies **1
  settings + 3 Spaces + 3 Profiles**, unchanged full replay and empty delta.
- `legacy-rejoin-interrupt-gmk.log`: process exit **77 after the service response,
  before engine completion**, with native edit/pending projection durable.
  `legacy-rejoin-recover-gmk.log`: restart of that same fixture, **1 request,
  0 repeat commits**, stable mappings and clock. The independent encrypted
  witness confirms `Legacy interrupted rejoin edit`, exact full replay and
  empty delta (`legacy-rejoin-interrupted-witness.log`).
- `rejoin-checkpoint-negative.log`: **5 unsafe states refused**: uncertain
  dispatch, pending cursor, wrong account, missing settlement receipt and
  unknown envelope fields. Partial outputs remain held.

The service is the supplied isolated commit `3aed344e`; synthetic account and
known test keys only. `legacy-rejoin-before.dump` / `legacy-rejoin-after.dump`
preserve both server states. Every Windows runner used the exclusive machine
lock and removed its temporary bearer file. One overlapping test attempt was
correctly refused by the machine lock; it did not run. No original rollback
hold was released. All paths above are under `out/data-core-migration`.

These results establish a limited engine-level rejoin witness, not a claim that
an older installed browser can safely go online after arbitrary active-core
edits. No owner input is currently needed for the remaining engineering work.

---

## Current continuation — encrypted sync failure resolved; interrupted commit recovered

**Production cutover remains disabled.** No commits or pushes. Existing checkout
changes, all old/active backups, failed fixtures and service data were preserved.
No owner credential, package or permission is needed for the next engineering
steps. Production UI/store routing, shipping upgrade activation and online
older-version rollback are still incomplete.

### Cause and verified fix

The original `UnnamedFailure (8)` was a synthetic native-inventory mismatch,
not a rejected encrypted request. The sealed client journal showed the first
commit had been accepted and processed. A separately pinned diagnostic build
then identified `prepare_sync_next -> StaleSession`. The imported Default
profile is named `Main 主账号`; the test callback incorrectly supplied
`Synthetic`. Core deliberately refuses to seed a Profile from an inconsistent
native snapshot. Correcting that callback, with **the original unmodified
isolated-read package**, completed sync: 13 HTTP requests, zero failed rounds,
problem=None, last_success present. No consistency check was weakened.

The temporary diagnostic edits were restored byte-for-byte. Regenerating the
core source patch still produces SHA-256
`9c3bddce81a60ddce98ac61024a9717d70b211f827c471ec84709c2c53f8cb6a`,
the existing `data-core-windows-isolated-read.lock.json` pin. Diagnostic packages
and logs are retained separately and are not the integration package.

### Verification and preserved evidence

- `enrolled-partial-sync-pre-diagnosis.dump` preserves the original isolated
  PostgreSQL partial-sync evidence (SHA-256
  `bfe07cc370d639bba62f13a7d5af49c4364ee67baa6b696640c2fde718ccb5c8`).
  `enrolled-retained-core-evidence` is a read-only copy of the sealed failed
  Windows generation. SQLite inspection was performed only on a separate copy.
- `enrolled-core-diagnosis-gmk.log` records StaleSession; the earlier failing
  round logs remain. `enrolled-corrected-inventory-gmk.log` records the passing
  original-package run and independent kernel reopen.
- `encrypted-service-witness.log`: authenticated download/decryption with the
  established synthetic domain key verifies **1 settings + 3 spaces + 2
  profiles**, including the acknowledged name edit. Full replay has identical
  IDs, versions, plaintext and cursor; a cursor delta is empty. This fixture
  has no synced bookmark/pin/rule entities, so it does not prove those lanes.
- `sync-interruption-gmk.log`: real Windows process exit **77 after a service
  commit response and before core received it**. Restarting the same account
  reconciled the uncertain attempt and completed sync with zero failures.
  A new `retained-post-sync` / `restored-post-sync` / `inspect-post-sync` set
  preserves this generation separately from the original failure evidence;
  both sealed backups verify and the edited retained generation reopens.
- The first crash probe used a color already present in the source fixture,
  so no commit occurred; its assertion correctly failed. The corrected probe
  uses the distinct name `Interrupted account edit` and a new operation ID.
- A deliberately insufficient fresh peer fixture omitted identities that core
  allocated after the original backup. It produced a distinct local Space and
  registered another Profile; its failed evidence is preserved in
  `peer-failure-core-evidence` and on gmk. This is **not** accepted convergence.
- `make_mapped_replay_fixture.py` constructs a separate test fixture carrying
  the established Profile/Space mappings from a copy of the sealed successful
  core backup. It never modifies either backup or releases a rollback hold.
  `mapped-replay-gmk.log` verifies migration, asynchronous UI replies, receiving
  the interrupted edit in the original local Space, restart, and rollback
  backup/reopen checks for that mapped fixture.
- `encrypted-post-interruption-witness.log` verifies the preserved subsequent
  service state: **1 settings + 3 spaces + 3 profiles**, including the extra
  Profile from the failed peer experiment. Exact full replay and empty delta
  pass again. No test record was deleted to manufacture convergence.

All paths above are under `out/data-core-migration`. Test-only plaintext
witness files contain synthetic data only. Original Windows root:
`C:\phi-cu-enrolled-sync-20261225`; failed unmapped peer:
`C:\phi-cu-enrolled-convergence-20261225`; mapped peer:
`C:\phi-cu-mapped-replay-20261225`.

### Production integration continued

`BrowserHost::CompleteEffect` now queues native/UI replies onto the owning core
worker, including startup before MountReady. Closing refuses late replies and
answers queued callbacks; stale tokens are refused individually. SignedInEffects
can delegate native effects asynchronously without blocking or calling browser
APIs from the core worker. The Windows real-core test exercises a separate UI
thread through this path, including startup, sync, joined retirement and late
reply refusal.

`PhiCoordinator::ReadCoreNativeEffect` now reads the actual framework Profile
inventory on its UI thread, checks the bound account, preserves agent/device-only
classification and refuses malformed inventories. The shared `NativeProfileQuery`
adapter implements observation, name availability/exclusions/reservations and
comparison using Windows ordinal case semantics. It never fabricates completion
of a native rename/create/delete. This is the UI effect endpoint; the coordinator
still needs its production core session owner and message dispatch wiring.

BrowserStore now treats unavailable as terminal for that mount generation and
requires a 16-byte operation ID. A late snapshot cannot revive an ended mount.
The pure route test passes. The full Windows client build passes with the native
query endpoint (`client-native-query-build.log`). Linux's six-family ReadModel
and source pins are unchanged.

The isolated Compose fixture now waits for database health before starting the
service. The observed restart failure was a startup race, not an auth failure.
Diagnostic runners inspect the container's private IP instead of assuming it is
stable after restart.

### Final checks and final retained limitation

`independent-codec-witnesses-gmk.log` passes the native Profile query tests on
Windows and the **actual legacy Windows protocol/crypto code** against both
captured service responses. The legacy codec authenticates/decrypts the settings
and three Spaces, sees each core name edit, and preserves the two/three unknown
Profile entities byte-for-byte. This is format compatibility, not an older
browser startup or a running legacy sync engine.

The latest existing-mapped-root startup probe is **not passing**:
`final-query-witnesses-gmk.log` reaches CompareProfileNames, CheckProfileNames
and then CreateProfile for the extra remote Profile retained from the failed
peer experiment. The implemented queries answer correctly; CreateProfile is
still declined and the test times out. Earlier successful mapped migration,
space convergence and interrupted-commit recovery results remain valid, but
there is no claim that this later, expanded native-profile state fully starts
or converges. Implement durable create/lookup (and rename/lookup) before rerunning
that scenario; do not delete the extra Profile or return invented success.
The prior query probe that declined comparison is retained separately too.

`enrolled-post-verification-20261225.dump` and `enrolled-service-final.log`
preserve the final synthetic server state and logs. Both old and final database
snapshots remain, and the containers were stopped without removing their data.
All Windows runners released their machine lock and removed their temporary
uploaded bearer file. No production account, installed browser, commit or push
was touched. Diagnostic-only pins/patches are in
`out/data-core-migration/diagnostic-packaging`; the production candidate pin is
unchanged. Full client build and `git diff --check` pass.

### Remaining implementation (not an owner-input blocker)

1. Complete coordinator ownership/dispatch and all production UI/store reads
   and mutations; retire LocalStore/SpaceManager/TabStore and legacy sync as a
   single joined account transition. The new UI query endpoint alone is not
   full browser integration.
2. Implement durable native profile mutation/lookup effects and the remaining
   stream/security/cleanup effects. A mapped replay still encountered a rename
   effect that the conservative adapter declined; successful space replay does
   not prove all native profile maintenance converged.
3. Implement a production core-to-legacy handoff of current rows, mappings,
   clocks and sync evidence, including unsynced and uncertain work. Validate
   with the real older browser and its online writer. The mapped test fixture
   proves an identity requirement; it is not a rollback export or permission
   to clear the external `.data-core-rejoin` hold.
4. Validate authenticated bookmarks/pins/rules, install/upgrade dispatch and
   older-version online rejoin end-to-end before changing the shipping gate.
   All rollback holds remain in place; no old browser was allowed online here.

---

## Current continuation — enrolled encrypted-sync failure reproduced

Cutover is still disabled. Existing changes, old backups, service databases and
both interrupted active-core generations were preserved; nothing was committed
or pushed. Production coordinator/UI routing and online rollback rejoin are not
complete. No owner credential or permission is needed to continue diagnosis.

Added a test-only Rust fixture generator in `test/data_core/enrolled_fixture`,
using the unchanged pinned core's HPKE and symmetric envelope functions. It
creates the known synthetic device key, an encrypted ARK and valid encrypted
profile/domain payloads. A seal/open self-check passes. The generator uses its
own target directory and lockfile; it does not modify the pinned core source or
package. A fresh dependency resolution initially refused yanked serde 1.0.229;
using the core's existing locked dependency versions built successfully offline.

A new isolated service/database (`phi-migration-enrolled`, private IP
172.19.0.4 during this run) was created with fresh six-hour JWTs. The earlier
`phi-migration-isolated` database was not changed. The seeder registered the
synthetic device, Default profile and Phi domain with real encrypted envelopes;
all HTTP status assertions passed. Its recovery envelope is deliberately not a
recovery-code fixture and must not be used to claim recovery-flow validation.

The Windows real-core test now supports `enrolled` and `replay` modes and real
bounded GET/POST/PUT/PATCH requests to the fixed SSH loopback destination. The
test transport preserves Date/Retry-After headers, refuses redirects and uses
only synthetic credentials. `replay` reopens the same migrated account without
creating another device key or replaying the original UI edit as a new command.
The sync completion assertion requires a successful-round timestamp, no running
round, no failed rounds, no setup requirement and problem=None. A terminal
failed round now produces a direct failure instead of only a later timeout.

### Concrete findings and blocker

- On gmk, `C:\phi-cu-enrolled-sync-20261225` migrated, loaded its six views,
  retained the acknowledged Space edit and decrypted/resolved its real keys:
  the core reached **Ready (3)**. Service key and sync requests returned 200/204.
- The first run timed out waiting for successful sync completion. Restarting
  that **same** account reproduced **UnnamedFailure (8), 2 failed rounds,
  setup_required=false, no successful-round timestamp**. Preserving HTTP timing
  headers did not resolve it. This is an unresolved sync-round failure; HTTP
  200 and Ready are not evidence of completed encrypted convergence.
- Aggregate service SQL showed **one Phi entity (type 2000, 174 stored bytes)**
  and **one type-47745 entity (4 bytes)**. The account is partially published;
  do not clear its cursors, replace its key, reset its remote state or enable
  older-version sync to get a superficially clean run.
- After the failed rounds, independent kernel verification passed, active
  rollback retained the entire current generation, the original older-version
  tree restored exactly, and the acknowledged edit reopened independently from
  the retained core copy. These remain offline rollback checks, not safe online
  rejoin. The durable rejoin hold remains in place.

Evidence under `out/data-core-migration`: `enrolled-fixture-build.log`,
`enrolled-fixture-selfcheck.log`, `enrolled-seed.log`, `enrolled-gmk.log`,
`enrolled-replay-gmk.log`, `enrolled-dated-replay-gmk.log`,
`enrolled-entity-counts.log`, `enrolled-service.log`, and
`enrolled-rollback-gmk.log`. The rollback's three checks passed; its cleanup
script then exited nonzero because the token had already been removed. Cleanup
was made idempotent and the exact owned machine lock was released separately
(`enrolled-lock-release.log`, exit 0). Both SSH forwards ended. The three new
service containers were stopped, preserving PostgreSQL files and all evidence.

The Windows real-ABI test host and Rust fixture built successfully. Python
syntax checks and `git diff --check` passed. The encrypted-sync acceptance test
**fails**, as intended until the round failure is diagnosed and fixed. Next:
inspect the persisted sync attempt/cursor state and the core's underlying pull/
publish error (currently reduced to UnnamedFailure); then prove a successful
round and restart replay before using this account to validate online rollback.
Production UI/store consumers and older-version online rejoin remain unfinished;
no shipping gate or rollback hold was relaxed.

---

## Previous continuation — real isolated service authentication

The supplied sync-service archive was rehashed locally and matches SHA-256
`8adc01ae992bda25ba8eea70301efbbddad94ac045ca03412e1b9b7492378ca8`.
It was safely extracted into a new `out/data-core-migration/sync-service-isolated-source`
directory, with absolute/traversal/link entries refused. No service source was
modified. The previous source-transfer blocker is resolved.

Built the pinned service commit `3aed344e7bc38fba3c12723f118975a71310c39b`
locally with the Go 1.26 Alpine builder. Image identity is recorded in
`isolated-sync-image-id.txt`; build log: `sync-service-image-build.log`.
Created a separate PostgreSQL 16 database and public-JWKS container on the
`phi-migration-isolated` internal network. Explicit migrations completed to
schema `20261222120000`. Synthetic RS256 tokens have two distinct subjects and
a six-hour expiry; the signing key was never persisted. Existing credentials
were neither read nor used. Sentry, deletion gRPC and external notification
services were not enabled; nothing was published.

Docker's internal network did not publish the requested host port. The failed
loopback readiness attempt is retained in `isolated-sync-probe.log`. The actual
service was then tested at its private container IP, and gmk reached that same
service through a temporary SSH loopback forward. No production transport
configuration was relaxed. The test-only WinHTTP adapter fixes the destination
to loopback, refuses redirects and bounds time/body size.

Verified against the real service (`isolated-sync-probe-direct.log`): readiness
200; missing credentials 401; authenticated empty account 404; synthetic account
creation 200 and exact opaque-envelope readback 200; a second authenticated
subject still sees no account (404); missing device envelope 404. These opaque
service fixtures deliberately cannot unlock a browser account.

The Windows host was built with `--isolated-service` and run under the gmk
machine lock on fresh fixture `C:\phi-cu-service-auth-20261225b`. It migrated,
loaded all six families, acknowledged a Space edit, rejected a stale command,
then made **1 real authenticated GET**, received **200** for the device list,
and correctly entered **NeedsJoin** for the unenrolled synthetic device. Joined
retirement, restart, exact pre-upgrade restoration and independent retained-core
edit reopen all passed. Evidence: `service-auth-gmk-final.log` (exit 0).
The first fixture (`C:\phi-cu-service-auth-20261225`) is retained: its test
incorrectly expected 404 for every GET, whereas the core first lists devices.
That assertion was fixed; no migration/store defect was found in that run.

This proves authenticated service access and correct unenrolled-device handling,
**not successful unlock, encrypted sync convergence or online rollback rejoin**.
The test injects synthetic bearer credentials; the production PhiAuth adapter
and browser UI have not been exercised end-to-end against this environment.
Production coordinator routing, profile/stream/security effects, a properly
registered encrypted account fixture, replay and safe older-version online
rejoin remain implementation/verification work. No new owner input is needed
for those tasks. Cutover flags remain false, and the shipping backend remains
unregistered.

All three task containers were stopped cleanly (exit 0), the SSH forward ended,
the remote temporary token was removed and the machine lock released. The
PostgreSQL bind directory, local image/source, failed fixture and all original/
retained backups remain. No commit or push was performed.

Reproducible helpers added under `test/data_core`: `make_isolated_auth_fixture.py`
(refuses existing output), `isolated-compose.yaml`, `isolated_service_probe.py`,
and the compile-gated `loopback_sync_transport.h`. Copy compose into a fresh
fixture directory; do not point it at the retained database for a fresh-account
probe. JWTs expire and must not be printed or checked in. Build-script syntax
and `git diff --check` passed. Production code was unchanged in this continuation;
the real-ABI Windows host test executable was rebuilt and executed.

---

## Previous continuation — read-model boundary and rollback sync isolation

Work remains on `feature/phi-data-core-migration`, uncommitted. Shipping cutover
is still disabled. The experimental core package and its pin are unchanged.

Implemented in this continuation:

- Imported the 16 Linux `datacore/model` files verbatim. `SOURCE.json` records
  their upstream Git blob hashes; all 16 were independently verified. This is
  the shared six-family read model, not a new Windows interpretation of rows.
- `BrowserHost` owns that model on its worker. Readiness now means all six
  families have loaded. It publishes immutable account/generation/sequence-bound
  snapshots, batches Changed refreshes, keeps stale views, and publishes
  unavailability at retirement. It consumes internal read tickets separately
  from UI commands. No LocalStore is populated as a second persistence writer.
- `BrowserStore` is the UI-thread routing boundary: no legacy fallback while a
  core account is loading or unavailable, no partial account installation, no
  old-account/old-generation/old-store/older-revision event acceptance. Commands
  bind the displayed store and revision and cannot be built from stale views.
  The worker rechecks queued commands rather than silently rebasing them.
- `AccountRuntime::TrySubmit` preserves BUSY distinctly from permanent refusal
  and rejects an invalid successful submission with no ticket.
- `SyncIdentityLease` uses a machine-wide named Windows kernel object, keyed by
  a length-framed SHA-256 of backend and raw account identity. Cooperating
  legacy and core workers now exclude each other even in different user-data
  directories. It survives UI-to-worker ownership transfer and releases on
  last-handle close/process death. The core acquires it after legacy quiescence
  and retains it through joined retirement. Existing path leases remain.
- Active rollback now durably reserves an external `.data-core-rejoin` hold
  **before** constructing the restored copy. Cooperating clients refuse this
  tree, including interrupted preparation. The hold is outside the sealed
  payload; original/retained backups remain byte-for-byte verifiable. There is
  deliberately no automatic release or "sync is safe" boolean override.

This is not a completed production UI migration. The shipping coordinator
still exposes mutable legacy LocalStore/SpaceManager/TabStore and direct agent
writes. The new BrowserStore boundary is compiled and exercised by the real
host tests, but has not replaced these production consumers. The pre-Chrome
backend remains unregistered, and the shipping DLL still does not link the
experimental core package. Wiring those consumers/lifecycle transitions,
profile/stream/security effects, authenticated replay and older-client rejoin
remain work, not validated capabilities.

Older released binaries ignore both the new identity lease and rejoin hold.
The hold prevents cooperating new clients from accidentally syncing a restored
copy; it is **not** an enforced offline launcher for an older binary. Before
online rollback can be supported, the selected older version must be tested
against the service, new/old writers fenced, retained edits preserved, remote
identity/epoch and full replay reconciled, and HLC advancement durably checked.
Simply restoring credentials or clearing cursors is not an approved rejoin.

### Authenticated test environment investigation

An existing two-box harness (`phibrowser-win-build/run-sync-test.sh`) and
credential file exist. The credentials were not read or used: the account has
not been confirmed disposable or authorized for migration/rejoin mutations.
A clarification is pending. Existing real accounts and shared services were
not modified.

A local alternative is feasible in principle: `phibrowser/sync-service` at
`3aed344e7bc38fba3c12723f118975a71310c39b` supports PostgreSQL 16+, explicit
migrations and configurable issuer/audience/JWKS. Its own auth test signs
synthetic RS256 tokens against a local JWKS endpoint. Docker is usable here
(read-only daemon check succeeded); no Go or PostgreSQL executable was on PATH.
No service/container was started and no registry/image was published.

The required PennyTwo GitHub connector truncates text at 48,000 characters.
A concrete check of `proto/syncpb/sync.pb.go` returned 48,088 characters with a
cut notice for an 80,356-character result (file size 80,274 bytes). Other required
generated Go files are larger. The connector exposes no archive/range transfer
operation. Do not treat these truncated files as buildable source. To run the
actual isolated service, obtain a complete source archive at the above commit
(or an authorized disposable service/account), rather than declaring the
scripted 401 transport an authenticated-sync test.

### Verification record

The initial read-model Windows build passed, and the real gmk worker exercised
all four synthetic DPAPI/key states with acknowledged edits, stale-command
refusal, restart, exact old-copy restoration and independent retained-copy
reopen. Evidence: `out/data-core-migration/read-model-gmk.log`. These are ABI
and worker tests, not browser-window UI or successful authenticated cloud sync.

Final verification passed:

- Full x64 client build, including final restore-path guard:
  `out/data-core-migration/rollback-disjoint-client-build.log` (exit 0).
- Real gmk core/worker with the identity lease: **4/4** cases (missing, matching,
  corrupt, mismatched key), each with six-family initial load, acknowledged edit,
  stale UI command rejection, joined close, restart, rollback and independent
  retained-copy reopen. `identity-gmk.log`; matching key made **1** scripted
  request and each other case **0**. These are not authenticated-sync successes.
- Cross-process exclusion, backend/account separation, forced exit **77**, and
  subsequent reacquisition passed: `identity-process-gmk.log` and
  `rollback-disjoint-gmk.log`. Named-object ownership can cross threads; the
  worker retains it until close joins.
- Native Windows filesystem/controller suite passed, including **12** controller
  failure/restart boundaries, reservation-before-copy interruption, resumed
  rollback hold, refused overlapping live/backup/restore paths, original WAL/
  Unicode/inventory checks and corruption/partial-backup refusal. Final evidence:
  `rollback-disjoint-gmk.log`. A mistyped restore target is rejected before it
  can place a hold on the live account. No physical power-loss test was run.
- Portable read-model scheduling/first-load failure tests, UI account/store/
  revision/generation routing tests, runtime BUSY/invalid-ticket/pending-close
  tests, and policy suite passed. Unit logs are beside the Windows logs.
- `git diff --check` and Python build-script syntax checks passed. The native
  builder also verified every file in the unchanged core package manifest.

The final task-owned machine locks were released. New synthetic fixtures are
retained under `C:\phi-cu-identity-20261225-{missing,key,corrupt,mismatch}`,
`C:\phi-core-identity-fs-20261225` and
`C:\phi-core-rollback-disjoint-20261225`; initial read-model fixtures remain too.
No installed browser, real account, existing backup, or prior checkout change
was replaced; nothing was committed or pushed. All earlier rollback archives
and failed fixtures are preserved.

---

## Previous continuation — Windows host ABI, worker and same-account rollback

Work remains on `feature/phi-data-core-migration`; no commit or push. The current
candidate is **`data-core-windows-isolated-read.lock.json`**, package
`out/data-core-migration/windows-preview-isolated-read`, with source patch
`patches/phi-data-core-windows-isolated-read.patch` (SHA-256
`9c3bddce81a60ddce98ac61024a9717d70b211f827c471ec84709c2c53f8cb6a`).
All 10 packaged hashes, source/patch/pin equality and the host header were checked.
Earlier packages and pins remain for reproducibility; they are superseded and
must not be used for cutover. The standard host wire ABI remains 1.70. The private
Windows import extension is separately negotiated as version 1.

### Implemented

- Core C ABI prepares a sealed Windows account export, independently verifies the
  target, activates through the shared kernel transaction, and inspects a bound
  attempt without beginning/rebuilding migration. Inspection verifies the export
  against the backup and the digest/identity recorded in control. Error outputs
  remain zero/unchanged; errors never authorize fallback to legacy.
- `WindowsKernelBridge` implements the concrete UpgradeKernel port. On restart,
  the persisted host attempt and backup are passed back into authority inspection;
  the bridge no longer depends on a previous process's in-memory binding. It
  creates and flushes the control directory only after backup, and re-verifies the
  **complete** rollback envelope after preparation and before activation.
- `BrowserHost` owns the upgrade and mounted runtime on one worker. It waits for
  actual MountReady, forwards typed events/submissions, bounds its admission queue,
  drains terminal events and joins before releasing the writer fence. UI callers
  must post events to their UI thread and retire the worker off that thread.
- `SignedInEffects` reads existing Windows DPAPI keys through the secret ABI,
  distinguishing absent, unreadable and mismatched keys without calling the
  legacy LoadOrCreate method. Secret buffers are wiped. Profile observations and
  HTTP effects are dispatched; unsupported creation/destructive/stream effects
  remain explicitly unavailable.
- `MakeAuthenticatedCoreHttp` binds the existing PhiAuth token provider to one
  subject and tenant. Tokens remain in the host. The bounded WinHTTP adapter sends
  bodies, preserves Date/Retry-After, refuses redirects/implicit credentials,
  bounds responses and rejects incomplete Content-Length bodies. This factory
  builds but has not been exercised with a real authenticated service account.

### Backup-integrity defect found and fixed

The actual older-browser fixture exposed a serious issue missed by the earlier
minimal database tests: SQLite READONLY can modify a source `-shm` file while
reading WAL. The complete-backup hash check blocked continuation. The affected
files were synthetic only; the failed backup and source were preserved.

`windows_legacy::capture` now copies the database, WAL and rollback journal into
an exclusive temporary read workspace and opens only that copy. SQLite rebuilds
its own SHM; the original SHM remains opaque backup evidence. Byte-for-byte
source database/WAL/SHM assertions accompany the row checks. Temporary read
workspaces are never reused, are removed on normal return, and may remain after
process death; they do not grant migration authority. Unix workspace permissions
are 0700; Windows inherits the current user's temporary-directory ACL.

A separate fixture issue was also corrected: snapshot JSON describes values, not
SQL constraints. The initial generated fixture lacked primary keys, so running
an older browser produced duplicate profiles, correctly refused by the importer.
The generator now uses the actual legacy `kSchema` DDL and explicit insert-column
names. Neither failure was bypassed by weakening source/activation checks.

### Verification and limits

The same synthetic account was opened in the installed older Windows browser
**0.12.0.39**, migrated through the real host ABI and automatic dispatcher, edited
through the generated core protocol, and interrupted after the edit was
acknowledged. Restart reopened that edited account. Active rollback retained the
entire new generation and restored the original user-data tree. The older browser
then displayed the original `work` Space, Unicode name and setting values for the
same account. A separate copy of the retained generation was opened through core
and still contained the acknowledged edit; original and retained backups passed
verification afterward. Account authentication was synthetic and deliberately
**reauthentication-required**, so this is offline rollback, not live cloud sync.

Evidence: `signed-browser-rollback-gmk3.log`, `final-host-acceptance-gmk.log`,
`final-core-http-gmk.log`, `isolated-source-linux.log`, and
`client-final-transport-build.log` under `out/data-core-migration`. Windows core
regressions passed **22/22**, including immutable WAL-source capture, plus **4/4**
legacy baselines. The new host suite covers normal migration and process exit
at prepare, activation and acknowledged-edit boundaries, plus typed reread,
backup verification, writer exclusion, and independent retained-copy reopen.
The worker suite distinguishes missing/corrupt/mismatched keys and an HTTP 401
from a synthetic service effect. A real loopback WinHTTP peer checks body upload,
Date/Retry-After, refusal to follow redirects, size caps and truncated responses.
All **4/4** final host scenarios and **4/4** worker key cases passed on gmk,
along with the real WinHTTP transport checks and the existing 12 controller
failure/restart boundaries. These are process interruptions and disk reopen
tests, not physical power loss.

The same-account archive is saved locally as
`out/data-core-migration/signed-account-upgrade-rollback-gmk.zip`. Independent
Python verification of the native sealed manifests found an exact inventory
and SHA-256 match for **209 files / 89 directories / 14,813,292 bytes** in the
old backup and **213 files / 90 directories / 15,485,036 bytes** in the retained
active generation. Audit: `signed-account-backup-audit.json` beside the archive.
The restored working copy was subsequently opened by the older browser; unlike
the two retained backups it is expected to change as that browser runs.

The earlier browser "shutdown timeout" was a background process remaining after
its windows closed. The harness now confirms pending saves are zero, stops only
processes naming its exact synthetic profile and verifies closure before copying.
Installed browser files, other profiles and other sessions were not changed.

**Production cutover remains disabled.** The shipping coordinator still routes
its UI/domain operations through legacy LocalStore, pre-Chrome dispatch has no
registered production core backend, and the standard client build does not link
the experimental Rust package. The new worker, bridge and account-bound effect
adapters are compiled and tested infrastructure, not a completed UI replacement.
Still required: coordinator/store projection and command routing, lifetime-safe
UI/account-switch wiring, real profile/stream/security effect support, full
successful authenticated sync/replay testing, and an enforced offline rollback
launcher with a reviewed sync-rejoin procedure. New core edits are retained
separately, not merged into the old schema. No owner-only blocker has been found;
these remain implementation and validation work. Existing checkout changes,
failed fixtures, old packages and rollback data are retained.

---

## Earlier continuation — Windows kernel preparation and activation

Added `AccountExport::prepare_kernel` in the core repository. It uses the
Windows sealed-export v1 contract, preserving the Mac format-1 guard. Under the
account lock it seals the full captured inventory inside the control directory,
binds the source and export digest to the durable attempt, records the target UUID,
reserves the clock above carried HLC values, builds with Windows timestamp/cursor
semantics, independently verifies the target and its publication gate, durably
marks the build complete, and records the verification scan in control.

The resulting target uses the existing `migration_activate::activate` protocol:
rename and directory flush, digest rescan, sole authority transaction, then retained
state. The Windows sealed export remains on disk. No private target is relabeled
Mac; no false empty-account attestation is used. Re-entry uses recorded target IDs.
Partial/unverified targets are preserved and refused rather than overwritten.
Nonzero prior security generations are currently refused because this Windows
builder only constructs generation zero. This is a private Rust store adapter;
the public Windows host ABI bridge has **not** been implemented or enabled.

Validation: Linux **22/22** Windows tests passed; gmk **22/22** Windows tests and
**4/4** legacy-baseline tests passed under the machine lock. The enrolled synthetic
account fixture now exercises real kernel preparation and activation, followed by
opening the migrated store, both normally and after interruption at target rename,
post-rename scan, and the authority commit. Recovery is also routed through the
Windows preparation adapter before retrying activation. The original sealed
backup is checked after each case. The first run correctly refused activation
because the build-complete marker was missing; the adapter now publishes that
marker durably after verification and before the activation scan. These are
kernel/store tests, not a signed-in browser session or a sync-service test.

A separate package and pin preserve the previous preview unchanged:

- `data-core-windows-kernel.lock.json`
- `patches/phi-data-core-windows-kernel.patch`
- `out/data-core-migration/windows-preview-kernel`
- Patch SHA-256: `93f33e74f74a15d1dc2af41c73c44655331d190fa6086f1bf1408ecdbe081a29`

All **9** package file hashes and the exact working source/patch/pin agreement
were verified. Use the new kernel lock when building this working core; the older
preview lock continues to describe its older immutable package. Logs are
`kernel-adapter-linux3.log`, `kernel-all-windows-linux.log`,
`kernel-adapter-win-build.log`, `kernel-tests-gmk.log`, and
`kernel-package-build.log` under `out/data-core-migration`.

Remaining: expose the Windows adapter through a versioned host ABI, bind the
concrete Windows UpgradeKernel port, implement browser store/UI and signed-in
key/token/effect adapters, and validate automatic upgrade plus older-version
rollback after edits on that same migrated signed-in account. The existing
older-browser rollback proof remains the separate-account preservation test
recorded below. No owner-only input has been established as a blocker.
Production cutover stays disabled. Existing work, packages and rollback backups
are preserved; nothing was committed or pushed.

---

## Earlier continuation — concrete Windows filesystem upgrade host

`WindowsUpgradeHost` now implements the existing upgrade controller's filesystem
operations. It acquires the device-wide lease outside the complete user-data tree,
requires legacy-writer quiescence through its kernel port, creates one durable
attempt journal, verifies the full backup, resumes with the recorded attempt ID,
and transfers shared lease ownership to the mounted worker. Phase advancement
rechecks backup integrity; marking core active also requires kernel authority.
The journal is in `<user-data>.data-core-upgrade`, outside the snapshot, so the
old-version backup contains no new migration markers. Legacy startup and sync
fencing now recognize that sibling reservation even if the user-data tree is
missing. The backup destination is bound by the journal and cannot change on retry.

A sealed backup left before phase advancement can resume only if it exactly
matches the still-quiescent source. Partial backups, missing/torn journals and
empty reservations are preserved and blocked; automatic repair of those ambiguous
artifacts is not implemented. They must not be erased or silently replaced.

The native tests use real Windows files, hashing, journals and leases with a
**mock UpgradeKernel**. They cover failed import/restart with stable attempt,
active-phase reopening without reimport, mounted-worker lease lifetime, immutable
backup, partial-backup refusal, sealed-backup recovery, changed backup destination
and missing-tree reservation. This is filesystem/backend validation, not a real
migrated signed-in account. Test logs: `concrete-host-gmk.log` and
`concrete-host2-gmk.log`; client build: `client-concrete-host-build2.log`, all under
`out/data-core-migration`. Synthetic fixtures remain at
`C:\phi-concrete-host-20261225` and `C:\phi-concrete-host2-20261225` on gmk.

The real `UpgradeKernel` adapter is still absent from startup. Inspection confirms
that `legacy_export::Manifest::check` accepts only Mac format-1 exports, and the
kernel build and activation verifier use Mac normalization/verification. Windows
private staging uses signed Unix timestamps, Windows cursor provenance and extra
asset mapping. Removing the source guard alone would therefore be incorrect.
A versioned Windows export path must connect those semantics to kernel staging,
verification, clock reservation and activation before wiring this host into startup.
Signed-in browser consumers, key/token adapters and same-account upgrade/rollback
validation also remain. These are outstanding engineering work; no owner-supplied
package or owner-only decision has been established as a blocker.

Production cutover remains disabled. Existing changes and all earlier backups
are preserved. No commits or pushes.

---

## Earlier checkpoint — typed runtime, guarded dispatch and active-work retention

Work remains on `feature/phi-data-core-migration`; no commits or pushes. Existing
changes, `wt/`, all earlier packages and all rollback backups are preserved.
**The migration is not release-ready. Automatic production migration and cutover
remain disabled.** This checkpoint supersedes the historical checkpoints below.

### Implemented in this continuation

- Recovered the interrupted runtime work. Fixed its use of exceptions, which the
  client build disables. The full Windows client now compiles the typed lifecycle
  helper, effect refusals and codec.
- Adopted Linux's generator and wire primitives unchanged, with exact upstream
  blob IDs in `datacore/README.md`. Linux's current lock was rechecked through the
  GitHub connector: revision `328a7226694b35c6cac0daa546ce946bc487dbdc`, ABI 1.69.
  Windows generates against **its own ABI 1.70** schema and corpus. The build
  verifies their SHA-256 pins; no generated codec source is checked in.
- `AccountRuntime` negotiates CoreInfo before opening an account; owns and frees
  every ABI buffer; encodes/decodes typed messages; exposes typed effect completion;
  refuses submissions after close begins; and keeps the writer fence through a
  pending join. A terminal join retires the handle before its result is decoded.
  An unrecoverable ABI close failure terminates the broken process on destruction
  rather than releasing a live writer or spinning forever. Retirement must run on
  an owning worker, not the UI thread. Platform effects use Linux's reviewed
  unavailable/unknown responses when unsupported; unread credentials never become
  a claim that the device key is missing.
- Added pre-Chrome upgrade dispatch and explicit package/import/runtime/rollback
  validation gates. With complete validation, dispatch automatically runs the
  upgrade controller on first open and recovery; a failure never selects legacy.
  This build has no concrete account UpgradeHost installed, and its import,
  browser-runtime and active-migration-rollback gates stay **false**. Ordinary
  artifact-free legacy profiles continue; migration/core artifacts block.
- Extended the native test CLI to prepare active rollback while holding a lease
  outside the current tree. It retains and verifies current data before preparing
  an independent old-version tree; retries require identical retained data.

### Checks and limits of the evidence

- Full Windows client build passed after the typed runtime/dispatch changes
  (`client-runtime-final-build.log`; protocol-error hardening is in
  `client-runtime-protocol-build.log`).
- **18/18** Linux generator tests and **564/564** corpus cases passed. Every corpus
  case strictly decodes and re-encodes to the exact reference bytes. The bounded
  pending-close test passes with exceptions disabled, including wrong ABI refusal,
  invalid-event refusal, sticky terminal-decode failure, exact buffer frees and
  unavailable-key semantics.
- On **gmk**, the real static core and generated C++ codec passed: exclusive OS
  lease, fresh-account activation, initialization, Space creation, joined close,
  reopen and typed snapshot read, then backup verification. A separate process
  exited immediately after an acknowledged edit (exit 77); its successor acquired
  the lease, reopened the store and read the edit. This is process interruption,
  not a physical power-loss test (`runtime-host-effects-gmk.log`). The final
  protocol-error-hardened build repeated fresh activation/edit/reopen and recovery
  of that interruption fixture successfully (`runtime-protocol-gmk.log`).
- Actual client DLL startup also passed on gmk: ordinary profile exit **0**;
  reserved profile warning then exit **1306**, before ChromeMain
  (`runtime-startup-gmk.log`).
- Native Windows policy/backup/journal tests passed, including **12** controller
  failure/restart boundaries, automatic-dispatch policy, WAL preservation,
  corruption/partial-output refusal, journal tears and writer exclusion.
- Actual browser **0.12.0.39** created and later reopened a restored synthetic
  guest tree. Original Space, nested bookmark IDs, Unicode title/URL and
  restoreLastSession=true matched. A **separate newly created synthetic core
  account** in the newer tree had an acknowledged edit followed by abrupt exit.
  `PrepareActiveRollback` retained that full newer tree and restored the old tree,
  and an exact retry passed. A separate inspection copy of the retained tree
  reopened the core edit. Both immutable backups still verified after the old
  browser test (`active-core-rollback-gmk-resumed.log`). This does **not** establish
  migration of the old account into core, reverse-mapping core edits into the old
  format, or signed-in old-client sync rejoin. New work is retained for recovery,
  not silently injected into an incompatible old store.
- Collected complete synthetic backups into this workspace:
  `out/data-core-migration/active-core-backup-gmk.zip` (**233** entries,
  **599,593** bytes) and `active-core-retained-gmk.zip` (**237** entries,
  **610,668** bytes). Both ZIP integrity checks passed. Remote original backups
  remain at `C:\phi-cu-active-rollback-20261225-backup` and `-retained`; old,
  active, restored and inspection trees also remain. Task browser processes and
  machine locks were released. Installed binaries and real profiles were untouched.
- gmk initially timed out before lock acquisition. On fallback nuc, the first
  typed probe found a mistaken test assumption about guest platform effects; it
  was corrected. Nuc then refused the rebuilt executable under Code Integrity
  events **3033/3077** (enterprise signing policy). No security policy was changed.
  gmk became reachable and ran the corrected tests successfully. The first older
  browser launcher invocation omitted the repository harness's per-process
  PowerShell option; the resumed run used its documented invocation after checking
  the preserved seed profile had no browser work.
- All **9** original preview package hashes, the exact core working-tree patch,
  vendored ABI header and schema were verified again. The current package remains
  `windows-preview-defaults`, patch SHA-256
  `c26a05b92309117df354cfc9c9b3c119c55f883362700c896bb27e59f02f0533`.
  No core source changed during this continuation.

### Remaining implementation gates

1. Versioned Windows export/import through the kernel's supported ABI. Its public
   format-1 manifest check still rejects Windows sources. The existing private
   sealed export/PREPARED target cannot grant activation authority; it must not
   be relabeled Mac or mounted using a false no-legacy-source attestation.
2. A concrete account UpgradeHost tying verified full-user-data backup, quiescence,
   attempt identity, target verification, HLC reservation and kernel activation
   together. The dispatcher is installed but intentionally has no such backend.
3. Browser worker/event routing, actual store/UI consumers, profile truth and
   account/device key and token adapters. AccountRuntime is a tested ABI lifecycle
   helper, not a complete signed-in Windows browser host. Production does not yet
   link the Rust library. Missing native profile GUID enrichment and other mapping
   limitations from earlier checkpoints also remain.
4. Same-account legacy-to-core-to-old-version testing, including active-core edits,
   durable high-water retention and signed-in sync rejoin with a disposable backend.
   Current evidence covers local guest operations and two-generation retention.

These are engineering gates, not a missing package or an owner-supplied artifact.
No owner-only decision has been established as the reason to enable cutover.

---

## Earlier checkpoint — account export and sync writer fencing

Branch `feature/phi-data-core-migration`; core branch `feature/windows-migration`.
No commits or pushes. Existing `wt/` and prior packages/backups are preserved.
**Automatic migration and production cutover remain disabled.** This checkpoint
supersedes the historical sections below.

`windows_account` captures a fenced, verified backup payload. It seals every
account file and directory, including unknown files and opaque device-key bytes,
plus the selected account's external engine-state file, device settings sidecars,
preferences, known-profile inventory and Chromium Local State. Missing optional
external files are explicit inventory entries. Raw account identity is bound
separately from its sanitized folder name; collisions cannot pass verification.
The source is bounded to 256 MiB / 100,000 account entries and fails closed beyond
that bound. This is private staging, not a replacement for the complete rollback
backup. Chromium profile contents and OS credential stores are not imported.

The Windows sync adapter reads the actual inline `sync/key_state.json` enrollment
and profile/Space mappings and string-backed external engine state. Duplicate
JSON keys, pending registration and unknown fields refuse conversion. Full-width
clocks and opaque baselines retain their exact values. Windows replay coverage
is kept in a source extension. The target resets its marker and requests full
replay for all six core kinds, rather than trusting old replay coverage.

A limited signed-in account can now build and independently verify a private
PREPARED target from that complete seal. Account/attempt/digest/UUID, domain data,
enrollment, replay flags and retained extensions are checked. The planner must
receive a timestamp above the carried HLC maximum. There is **no** control-journal
clock reservation or activation in this private API. Account defaults and reviewed device settings/sidecars now convert as described
below. Private target staging records cursor provenance as Windows (2), and
Settings/Space/Profile runtime admission and replay now recognize that origin. Native profile truth is
sealed, but missing LocalStore profile fields are not yet enriched from it.

The legacy signed-in runtime now obtains a device-wide writer lease and an
account writer lease before constructing its stores or network worker. The
worker owns those leases until its final reference is destroyed, including time
spent draining after UI retirement. A successor retries after a refusal; reserved
migration/core artifacts continue to block it. This prevents cooperating new
clients from running overlapping Phi sync writers. It is not a core runtime host,
and shipped older clients do not honor the new lease. Migration must still stop
and fence all legacy processes and local-store writers. For a complete user-data
backup, hold the device lease (outside that tree), after all sync workers drain;
do not hold an account lease file inside the tree being copied.

`PrepareActiveRollback` now verifies and retains the current generation before
preparing the old generation in a separate tree. Re-entry accepts only an exact
verified archive; newer changes, corrupt archives and partial destinations block
without overwriting evidence. This is offline preparation, not a profile switch,
old-browser launcher or a safe signed-in rejoin. HLC high-water retention in the
live control journal and disabling old-client network writes remain mandatory.

The startup timeout was a probe problem: sending BM_CLICK to the owned dialog's
OK button permits normal dismissal. On gmk, the actual DLL initializer returned
0 for an ordinary profile and displayed its warning then exited 1306 for a
reserved profile. Only the probe's own child dialog/process was controlled.

Validation completed for this continuation:

- Full Windows client build succeeded (`client-sync-fence-build.log`). The
  signed-in service factory/lifetime integration is compiled; a live signed-in
  browser session and network handoff have not been exercised.
- Linux **20/20** Windows-specific tests passed
  (`account-replay-fixed-linux.log`). gmk **20/20** passed
  (`account-tests-gmk2-resumed.log`), including limited enrolled-account staging,
  all-kind replay, source identity/absence checks, stale-clock refusal and
  independent target-corruption detection.
- Native client tests passed: 12 controller interruption boundaries, backup
  integrity, lease lifetime/successor refusal, rollback retention/retry and
  partial-artifact refusal. These are synthetic disk tests, not physical power
  loss or a browser running from an activated migrated store.
- Actual DLL startup passed again: ordinary exit **0**, reserved-profile warning
  followed by exit **1306**; directory flush succeeded. The first final-run
  connection timed out before acquiring its lock; it ran no tests. The resumed
  run completed and released its machine lock.
- Experimental static-CRT package: `out/data-core-migration/windows-preview-account`.
  All **9** file hashes verified and its included patch exactly matches the core
  working tree. Patch SHA-256:
  `74b3670883b94022d0b22d91cb8fd176864f793afc7159c42761687c0427e78a`.
  Earlier packages remain intact; `windows-preview-final` predates this work.
- Whitespace checks and reverse application of the exported patch passed.
- Saved `out/data-core-migration/account-rollback-fixtures-gmk.zip`: **108**
  entries, **29,904** bytes, ZIP integrity checked. Original synthetic backup
  trees remain on gmk at `C:\phi-data-core-account-20261225` and
  `C:\phi-data-core-account2-20261225`,
  their `-drive-backup` siblings, and the two task startup-probe directories.
  No task processes or machine lock remain. Installed binaries and real profiles
  were not changed. Collection log: `account-evidence-collection.log`.


 Earlier evidence remains in `out/data-core-migration/`: the old
browser **0.12.0.39** successfully reopened a verified synthetic guest rollback
with matching Space/bookmark IDs, Unicode content and preferences. That test did
not activate core or sync a signed-in account. The current work must not be
reported as full active-core-to-older-browser rollback validation.

Remaining release gates are concrete engineering work:

- Finish remaining sidecar extras, missing native profile truth and broader
  owned-cursor migration coverage; retain unsupported state rather than defaulting it.
- Add the versioned Windows kernel export/decoder/ABI path. The upstream Windows
  source guard remains in place; private staging cannot grant core authority.
- Implement the Windows core runtime host, codec/effects/key/token adapters and
  store/UI consumers, then automatic upgrade dispatch tied to kernel authority.
- Preserve/reserve HLC high water through activation and rollback, and validate
  active core edits, offline older-version launch and signed-in rejoin against a
  disposable sync backend with process interruption. No real credentials or
  sync service have been used.

Linux's `datacore.lock` was rechecked read-only through PennyTwo's GitHub
connector: revision `328a7226694b35c6cac0daa546ce946bc487dbdc`, ABI 1.69,
Rust 1.96.0 and schema 13 are unchanged. This Windows preview remains pinned to
public core `aa256d5` / ABI 1.70 plus an exact source patch, with its matching
schema. No owner-supplied package is required; no owner decision is currently
established as the blocker.

### Settings mapping continuation

The private account target now imports values for the core's 13-key settings
registry from `PhiPreferences.json`. Decimal-string sidecar stamps become exact
int64 values, and base64 sidecar signatures become validated SettingValue bytes.
The known Windows held theme/layout pair retains its peer value while the local
preference equals the stand-in; a changed local preference takes precedence.
Malformed, duplicated or unreviewed sidecar fields fail closed. Device-only
preferences remain byte-exact in the account-wide seal; moving their live
consumers into the new host is still required.

The synthetic enrolled-account test now includes nonempty preferences and an
adopted unpublished Boolean edit. Independent target verification passes, and a
separate SQL assertion confirms value=true, stamp=50 and adoption=3; the edit is
not silently reset or restamped. The Windows client serializer was compiled and
executed separately to check that its Boolean signature is the expected protobuf
bytes (`test/data_core/settings_signature_test.cc`).

Linux and gmk each passed **21/21** Windows-specific tests (`settings-linux2.log`,
`settings-gmk.log`). gmk used its exclusive machine lock and released it. Existing
native rollback fixtures and local ZIP evidence remain intact. No live accounts,
credentials or sync service were used. This is staging validation, not end-to-end
activation or full active-core rollback. The new x64 preview output is
`out/data-core-migration/windows-preview-settings`; prior packages are retained.
All nine package files and the exact working-source patch were hash-verified.
The initial release build exposed base64 as a test-only dependency; it is now a
regular phi-store dependency, using the already locked version.

No commit or push. The core ABI still rejects Windows manifests, the client is
still using its legacy storage/runtime, and automatic migration remains disabled.
These remaining engineering gates are not an owner-supplied package requirement.

### Account defaults and Windows cursor continuation

Account defaults now convert inline JSON into checked typed records, including
nested Space themes/overlay opacities and the default Space. Palettes use the
shared planner's JSON-data representation. Windows-only values remain in the
complete sealed inventory; they are not falsely interpreted as Mac theme
saturation. Unknown sync keys refuse conversion. JSON duplicates, null values,
out-of-range integers and excessive nesting fail closed. The typed encoding is
round-trip checked through the core's independent plist reader.

The synthetic account fixture now verifies `Default`'s global profile UUID,
`work`'s theme, and a settings server baseline alongside unpublished settings
work. Existing schema-13 LocalStore profile IDs, GUIDs, names and roots are
preserved; a missing GUID is still refused, not synthesized from a folder name.

The core's lower-level comparison layer already knew Windows provenance (2),
but Settings/Space/Profile mount validation admitted only Mac (1) and core (3).
Admission, equal-version replay and imported-server association handling now
include Windows. Unknown provenance is still rejected. The private Windows
builder converts cursor provenance in a transaction before independently
verifying the target. An interruption before that conversion leaves an
unverified candidate, never activation authority. The verifier checks the raw
Windows label and supported comparison encoding before using shared column
expectations; deliberately changing it to Mac causes verification failure.

A new synthetic core-store/service test closes and reopens imported Windows
Settings/Space/Profile baselines, replays, makes active core edits, publishes a
Space-name change and reopens again. It also exercises unknown server-field
retention. This uses the real core Store and a disposable in-process service;
it is **not** the Windows browser host, installed upgrade dispatch or an older
binary opening a rollback after these edits. Those remain incomplete.

Linux verification passed **22 Windows-related tests** and **4 legacy-baseline
regression tests** (`defaults-profile-linux.log`, `legacy-baselines-linux.log`).
The latter include existing Mac mount/replay behavior. The static-CRT x64
package built successfully at `out/data-core-migration/windows-preview-defaults`;
all nine files and the exact working-source patch were verified. Patch SHA-256:
`c26a05b92309117df354cfc9c9b3c119c55f883362700c896bb27e59f02f0533`.
The client DLL is unchanged in this continuation; its earlier build/startup
results do not establish a Windows core runtime host.

The gmk connection timed out before lock acquisition or any test/upload
(`defaults-gmk.log`). Native fallback on nuc passed **22/22 Windows-related tests** and **4/4 baseline
regression tests** (`defaults-nuc.log`), including the strengthened unknown-field
retention check. The machine lock was released; rollback fixtures on gmk were
not touched. No native test process remains running.
 Previous snapshots, rollback ZIP and native test trees remain
untouched. No commit, push, real account or live sync service access. Production
cutover remains disabled and no owner-only decision is established as a blocker.

# Windows phi-data-core migration: implementation checkpoint

2026-12-25. Branch `feature/phi-data-core-migration`, based on
`bfa1bebe126b86c96c22af472cb589590c4c1614`. No commits or pushes.
Existing untracked `wt/` retained. All task output is in this repository.

**Not release-ready. Automatic post-upgrade migration is not enabled.**
This change starts the migration safety layer; it does not replace LocalStore
or the legacy sync engine. Browser startup and installer behavior are unchanged.


### Final validation addendum

- Full client build passed (`client-durability-build.log`).
- Native gmk: directory-flush test **1/1**, activation **7/7**, Windows-specific
  migration **17/17**, and shared migration **55 passed, 0 failed, 1 ignored**.
  Logs: `migration-durable-gmk.log` and `migration-fixtures-gmk.log`.
- The first broad native run had 38 fixture-path failures, not passing tests.
  Test fixtures were then embedded instead of referencing the Linux build path;
  the rerun above passed. The ignored approximately ten-minute normalization
  exhaustive test remains unrun.
- Native client tests passed the 12 controller failure/restart boundaries,
  verified backup/rollback cases, torn/corrupt journal cases, drive-root paths,
  source lease exclusion, and startup reservation/core-artifact predicates.
- Actual DLL initialization of an ordinary profile passed. **The reserved-profile
  dialog probe timed out**, including on the interactive desktop; it did not
  establish dialog dismissal followed by exit. The automated probe kills only
  its own child after its deadline. Treat the complete blocked-startup UX as
  unverified; do not infer that it passed from the predicate tests. Evidence:
  `collected-evidence-gmk.log` and `startup-evidence-gmk.log`.
- The older-browser guest rollback and unactivated core staging test passed as
  described above. Its synthetic LocalStore/export/target fixture was copied to
  `out/data-core-migration/older-browser-synthetic-fixture.zip` (16,811 bytes).
- `windows-preview-final` includes the exact final core patch. All **9** package
  file hashes verified; the patch reverse-check and both whitespace checks passed.
- Physical power-loss tests, arbitrary Windows filesystems/ACLs, signed-in sync
  cutover and active-core rollback/rejoin remain unverified. Cutover stays disabled.

## Current Linux reference

Inspected GitHub default tree `2f879dcf849d48ce5bc1e53ed0039b616ee7b89c`
(the workspace's Linux checkout is older):

- [mount_request.cc](https://github.com/phibrowser/phibrowser-linux/blob/2f879dcf849d48ce5bc1e53ed0039b616ee7b89c/client/store/data_core/mount_request.cc)
  sets `no_legacy_source = true`, expressly permitting empty-account activation
  only. Do not use this for Windows accounts with existing data.
- [mount_request.h](https://github.com/phibrowser/phibrowser-linux/blob/2f879dcf849d48ce5bc1e53ed0039b616ee7b89c/client/store/data_core/mount_request.h):
  `<account>/dataCore`, `data.sqlite`, raw account storage ID, backend identity
  `guest` for guests, owner Profile `Default`.
- `data_core_mount.cc`: runtime event pump, readiness/unavailable events,
  kernel-reported migration authority/stages, per-account close completion,
  no guest sync, asynchronous profile/space effects answered by the host.
  Migration capability UUIDs must not be logged.
- `core_abi.h`: linked C ABI function table; buffer/secret-buffer ownership,
  explicit begin-close/join-close. `account_sync.cc` is the core sync adapter.

Alignment: keep the same account/mount lifecycle and kernel authority. Windows
must add a legacy migration path; Linux's empty initialization is insufficient.
The [public core README](https://github.com/phibrowser/phi-data-core/blob/main/README.md)
currently documents Linux/macOS/iOS packaging, not a Windows package. Windows
build viability is not established by that omission. No core binary has been
built or imported by this change. Public/internal interface similarity does
not establish implementation equivalence; do not silently substitute them.

## Implemented

`client/phi_data_core_migration.{h,cc}` is compiled into the client by the existing
source discovery. No changes to the shared submodule or build flags.

- Host migration controller: legacy -> verified backup -> importing -> core
  active. Stops on any failure; unknown states block. Restart repeats validation
  and resumes import through the host contract. A local journal cannot confer
  core authority. Core mount is gated on verified backup and kernel authority.
  No path starts or resumes a legacy writer on failure.
- Native account writer lease: exclusive Windows file handle, retained for the
  mount lifetime by the host; automatic handle release on process death. A
  second cooperating process cannot acquire it. Lock files are never deleted.
- Offline tree backup: new destination only, complete regular-file inventory
  and empty directories, source files held without write/delete sharing,
  streamed copy, FlushFileBuffers, SHA-256 source/copy verification, canonical
  UTF-16 inventory and hash seal, flushed then renamed with write-through.
- Verification rebuilds the exact payload inventory and digests. It never
  interprets file paths from an untrusted manifest. Incomplete destinations,
  changed/missing/extra files, nested destinations, and detected reparse points
  are rejected. Failure leaves source and partial backup in place.

The host interface is deliberately not a mock importer: there is no concrete
UpgradeHost yet. The controller's journal methods, migration attempt/operation
IDs, transport shutdown, and kernel calls still need that implementation.

## Integration work required before activation

1. Pin the chosen Windows core distribution (library, header, codec, runtime,
   protobuf and compatibility manifest together). Build/link a mount probe on
   Windows. Verify its actual importer accepts Windows LocalStore, not only
   SwiftData or an empty account. Preserve IDs, ordering, tombstones, unknown
   fields, sync cursors, settings and unsynced local work.
2. Add a concrete UpgradeHost and durable versioned journal containing account,
   source generation, backup destination and kernel attempt/receipt references.
   Handle missing vs unreadable journal distinctly. Preserve ambiguous outcomes;
   query original receipts rather than minting a new operation ID. Restart must
   detect old-version writes after rollback; never silently remount stale core
   data or overwrite either generation.
3. Run automatically on first account open after installing the upgrade (also
   account switches and Guest), before `PhiCoordinator::OpenDataAccount` opens
   LocalStore, archive/defaults or restore. Guest-migration recovery currently
   precedes that call and itself writes data: coordinate it under the same
   fence. Do not migrate from the elevated installer or before user context is
   known. Provide progress, disk-space and recovery errors without creating a
   blank/default account on failure.
4. Stop and join legacy native sync plus invalidation/HTTP callbacks; flush and
   close every legacy store. Acquire the shared writer lease. Existing released
   binaries do not honor this new lease, so prove legacy-process exclusion
   (including processes using another profile/account path) before snapshot or
   activation. File sharing checks alone do not stop a process creating new
   files or sending an already prepared network request.
5. Capture an explicit complete backup set. Account data includes `localDB`
   (SQLite WAL/journal included), `defaults`, `sync`, restore and archives.
   Device-level `Phi/syncstate/<account>.json`, `PhiSyncSidecars.json`, relevant
   preferences/profile mappings and credentials are outside it. Do not guess
   the set from this primitive's single directory argument. Record absent
   optional files. Retain HLC maxima outside rollback; never rewind logical time.
   Keep backups private, outside the source tree and outside the writer lock's
   directory. The caller must fence the source tree for the whole operation.
6. Bind UI/storage sources to core and port Linux host effects/network/token/
   secret-store adapters to Windows. Start only core native sync after verified
   activation and journal persistence. Drain and join a previous account mount
   before switching. Keep Chromium account/profile sync as a separate concern.
7. Provide an offline rollback command/UI: stop all writers, verify the backup,
   retain post-migration data separately, restore the legacy set transactionally,
   and launch the older app with native sync disabled until a safe rejoin. Do
   not overwrite newer work or replay stale cursors. A pre-upgrade snapshot
   cannot contain later edits. Never automatically delete the retained snapshot.

## Verification performed

- Full standalone x64 client build: 461 sources compiled and DLL linked; rebuilt
  after the lease addition (210 affected sources), exit 0.
- Built the native test executable and ran it on gmk under an atomically created
  `C:\phi-agent-lock.txt`. All 12 simulated failure/restart boundaries and the
  backup/lease cases listed in `test/data_core/README.md` passed. Removed only
  this task's synthetic fixtures, executable and lock afterward. nuc not needed.
- Linux policy tests compiled with `-Wall -Wextra -Werror` and passed.
- `git diff --check` passed. New source files remain untracked/uncommitted.
- DLL: `out/data-core-migration/phi_client.dll`, SHA-256
  `2f012b482817dadb5581416d3ad8667954c49f11e19948ebec6c6a478bceac3f`.
- Windows test: `out/data-core-migration/migration-test.exe`, SHA-256
  `39307a871aa46f1b990d1ec36079ba30c2d10a16d6743d2947474bf64ca66e31`.

Not verified: installed-upgrade launch, real core mount/import, actual SQLite
recovery, process-kill/power-loss during copy or activation, disk full/ACL failure,
network cutover, older-version rollback, ARM64, reparse-point race attacks or
remote filesystems. The backup copies regular-file bytes and directories, not
NTFS ACLs, alternate streams or timestamps. It is an offline app-data snapshot,
not a full Windows/Chromium profile backup. SHA-256 detects accidental changes,
not malicious edits to both payload and seal. The DLL was built, but not loaded
in a browser; phi-dev and installed Phi were not changed because startup is not
wired and this would not exercise migration.

Acceptance status: branch/implementation start and native build/tests complete;
automatic upgrade, full verified rollback set, concrete interruption recovery
and end-to-end sync cutover remain incomplete. The next dependency is a pinned,
Windows-tested core/importer contract, followed by the concrete host integration
and disposable-profile upgrade/rollback tests above.

## Autonomous core investigation (continued 2026-12-25)

The earlier request for an owner-supplied package was premature. Source and a
usable Windows cross-toolchain are available here. A read-only clone was made
under `out/data-core-migration/core-source`; no core files were changed.

Candidate source: public `aa256d5fc0035c90c9a58905b87323b8d4d1c708`, version
0.7.0 / ABI 1.70. Current Linux `datacore.lock` instead pins
`328a7226694b35c6cac0daa546ce946bc487dbdc`, version 0.6.2 / ABI 1.69, Rust 1.96.0,
data schema 13. These are adjacent revisions; the newer one changes migration
normalization and verification. **Do not use Linux's 1.69 generated codec with
this 1.70 candidate.** The candidate is an investigation artifact, not the
production dependency selection. The core schema rejects unknown fields.

`tools/build-data-core-candidate.py` and `data-core-candidate.lock.json` now pin
and build an experimental Windows static library plus matching C header, host
schema, module map, Cargo lock, baseline and notices. A separate candidate
manifest hashes every packaged file. Source revision, tracked cleanliness and
compiler version are checked. The tool intentionally does not produce an
upstream-approved manifest or enable integration. Uses the available Rust
1.97.1, not upstream's 1.96.0: exact upstream toolchain validation remains open.

The initial offline build lacked cached crates. An online locked dependency
fetch succeeded. The initial default C build then failed looking for lib.exe;
setting target-specific clang-cl, llvm-lib and the existing Windows SDK fixed
that. The x64 release static library built successfully. Reproduction:

```sh
python3 tools/build-data-core-candidate.py \
  --source out/data-core-migration/core-source \
  --clang-dir /home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin \
  --winsysroot /home/jx/Phi/chromuim/src/third_party/depot_tools/win_toolchain/vs_files/phi-vs18-sdk28000 \
  --llvm-lib /usr/bin/llvm-lib --out out/data-core-migration/windows-candidate
```

The output directory must not already exist. Dependencies must already be
cached; the actual build is offline and locked. Build log:
`out/data-core-migration/core-build.log`.

### Established importer contract and blocker

The migration protocol is usable for inspecting/resuming attempts, but **the
current exporter contract cannot carry Windows sources**:

- `OpenRequest.migration=true`, `no_legacy_source=false`; core takes the account
  lock and opens no live store. Poll MigrationSession before requests.
- Begin with nonzero 16-byte attempt ID and source identity (nonzero 32-byte
  digest, kind, schema version). Read status after lost replies.
- Submit canonical LegacyExportManifest; upload only missing chunks by their
  recorded index/hash. Limits: 65,536 chunks, 4,096 records/8 MiB per chunk.
- BuildTarget uses the export digest; VerifyTarget independently compares the
  staged target; ActivateTarget takes the returned verification digest. Only
  activation grants core authority; retained evidence survives. Do not conflate
  host journal phases with kernel authority or use an empty-account attestation.
- `crates/phi-core/src/legacy_export.rs:936` checks source kind is Mac, and
  rejects Windows with `Invalid::UnsupportedSource`. The regression test
  `legacy_export::tests::the_manifest_refuses_what_format_one_does_not_carry`
  includes Windows; executed successfully on Linux (1 passed, 98 filtered out
  in the unit test target). The initial exact filter matched zero tests and was
  corrected; only the corrected run is evidence. Log: `import-contract-test.log`.
- The internal repo's same file (blob `2299b7bbff39b90b00e0dcfb02b2338a6ef399f1`)
  was inspected read-only through the connector and contains the same rejection.
- The Windows schema inventory exists (`compatibility/store/windows-v13.json`)
  but does not provide importer support. LegacyExportRecord carries Mac profile,
  space, tab, rule and settings bodies; opaque sync files are a Mac allowlist.
  Windows uses integer dates, different JSON/default storage, native profile
  IDs and external HLC/sidecars. Relabeling Windows data as Mac is not valid.

Required core work is concrete: a versioned Windows export representation and
source acceptance, lossless Windows field/default/sync-state mapping, independent
verification and interruption fixtures. Merely removing the source-kind check
would bypass the contract and is not an acceptable fix.

Portability concern found separately: migration export/import/activation use
`std::fs::File::open(directory)?.sync_all()?` without Windows directory-handle
options. A successful archive build does not validate these filesystem paths.
The offline `test/data_core/core_probe.cc` links the actual candidate and tests
info/open/poll/close with a freshly created synthetic account; it also probes
the plain directory-open shape. No live data, network sync or credentials.

### Windows execution result

The first candidate used Cargo's dynamic CRT, and linking it into a `/MT`
probe failed on imported UCRT symbols. `/MD` linked, but is not the client's
configuration. The builder was corrected to use target-scoped
`-C target-feature=+crt-static`. That build and the `/MT` ABI probe link both
succeeded. The usable *investigation* package is now
`out/data-core-migration/windows-candidate-mt/`; the earlier dynamic candidate
is retained separately. The package is not approved for migration.

The static-CRT probe was run on gmk under an exclusive machine lock, against
only `C:\phi-core-probe-20261225` created for this task:

```
directory plain open: failed error=5
core info status=0 bytes=20
open status=0
poll status=0 event=1a020806
ready=0 unavailable=1 close=0
```

`1a020806` decodes under the pinned schema to MountUnavailable with failure
6, MOUNT_FAILURE_ACTIVATION. This is an actual failed empty-account mount,
not a compile-only concern. The plain directory open separately returns
ERROR_ACCESS_DENIED (5). `activation.rs:369`, plus migration export/import/
activation, use `File::open(directory).sync_all()`; this is a strong candidate
cause, not a proven stack-level diagnosis. Do not replace these flushes with
no-ops: Windows rename/flush/retention durability needs a platform implementation
and crash/restart tests before claiming successful activation.

ABI info, accepted open and joined close worked. The probe deliberately fails
when readiness is not reached; the harness reported failure and still removed
its own synthetic directory, uploaded executable and machine lock. No installed
browser, phi-dev, real profile or sync service was touched. Raw diagnostic log:
`out/data-core-migration/core-probe-gmk.log`. Static build log:
`out/data-core-migration/core-build-mt.log`.

**Current conclusion:** an owner-provided package is not required to make build
progress. We built and pinned an experimental Windows x64 package ourselves.
Release migration is blocked by (1) core rejecting Windows export sources and
(2) failed Windows empty-account activation. The next work is a Windows durable
filesystem implementation in the core and a Windows export/import/verifier
contract, followed by generated codec integration and the startup/rollback
work listed above. Both public and inspected internal export implementations
reject Windows. Cutover remains disabled. No commit or push.

## Core implementation continuation

Core checkout remains at `out/data-core-migration/core-source`, now on local
branch `feature/windows-migration` from `aa256d5`; no commit/push. Reviewable
source changes are also exported to `patches/phi-data-core-windows.patch` so
this work is not solely under ignored build output. The old candidate packages
remain unchanged and do NOT include these patches. The candidate builder still
rejects a dirty checkout; do not mislabel a local patched build as the upstream
revision.

Implemented in the core:

- Activation and migration target flushing now reopen the existing target with
  read/write access, without CREATE or TRUNCATE. Windows FlushFileBuffers needs
  write access. This preserves the flush instead of skipping it.
- Account-path validation skips metadata lookup on a bare Windows drive prefix
  until RootDir follows. Canonical `\\?\C:\...` paths previously failed before
  locking. Network/device prefixes are refused; path-component symlink checks
  remain. A first native activation-suite run exposed this additional problem
  (7/7 failed at AccountLock acquisition), leading to this fix.
- `phi-store::windows_legacy::capture`: a read-only transactional source reader
  for Windows LocalStore format 13. It checks SQLite integrity and required
  tables, reads committed WAL content, keeps actual SQLite storage classes and
  all table columns, and preserves unknown tables rather than silently omitting
  them. It does not create a missing source, checkpoint, repair, modify schema,
  or translate Windows dates/defaults into the Mac export format. The caller
  must hold the writer fence and have a verified rollback snapshot.

The source reader is **not yet a target importer**. The core Windows-source
rejection remains. A Windows typed export/planner, canonical chunk codec,
independent verifier, sync-state/default mapping, and host journal integration
are still required before a synthetic legacy account can complete cutover.
No live Windows account takes this path.

Correction to the earlier activation diagnosis: `activation.rs` and `control.rs`
already gate directory fsync to Unix. Their directory open was not the cause
of the observed empty-account failure. The read-only target-file flush is a
separate Windows error. Migration export/import/activation still have ungated
directory flush calls, and Windows directory durability remains unresolved.
We have not replaced those calls with no-ops or relaxed source acceptance.

Validation of these core patches:

- Cross-compiled the actual phi-store Rust unit-test binary for Windows x64,
  static CRT, using clang-cl/llvm-lib and the Windows SDK; linked via lld-link.
- gmk rerun: **7 activation tests passed**, including mount/close, refusal of
  unexplained artifacts, replay of an interrupted first mount, and interruption
  recovery at six boundaries (Control, BuildingFile, Schema, Header, Rename,
  Scan). These are injected failures followed by real disk reopen/recovery,
  not physical power-loss tests. Tests verify legacy authority before cutover
  and a single surviving target afterward.
- gmk: **2 Windows source-capture tests passed**, including real SQLite WAL,
  integer timestamps, blobs/nulls, Unicode, extra pane/unknown fields, unknown
  tables, repeated reads and missing-source rejection. Same 2 tests passed
  on Linux. The test schemas are synthetic; a real-user upgrade is not tested.
- gmk lock and this task's executable/fixtures were removed. Installed Phi and
  phi-dev unchanged. No sync credentials or service calls were used.
- The patch reverse-check and both repository whitespace checks passed.
  Logs: `core-test-build2.log`, `core-native-tests-gmk2.log`,
  `windows-source-test.log` under `out/data-core-migration`.

Remaining release blockers are implementation work, not a package the owner
must supply: Windows canonical export/target planner/verifier and sync-state
mapping, Windows durability for migration staging/activation/retention,
concrete host migration journal and startup wiring, and a full synthetic legacy
upgrade -> interruption -> recovery -> offline older-version rollback suite.
The capture module preserves values but does not establish the required domain
mapping. Therefore the Windows source guard is retained and cutover is disabled.
Existing rollback-backup code and retained experimental packages are unchanged.

## Sealed staging and rollback-copy continuation

Added `phi-store::windows_export`, an explicitly private staging format
(`phi-windows-source-v1`), **not** the core's existing Mac-only
LegacyExportManifest and not authorization to activate a store. It takes the
lossless Windows source capture and binds it to an account and 16-byte attempt.
A new SQLite staging database stores typed table chunks, per-chunk SHA-256 and
an inventory digest. Rows are canonicalized without discarding duplicates;
integers are decimal strings, real numbers retain IEEE bits, blobs remain bytes,
and Unicode/nulls are preserved. The seal is the final write of one FULL SQLite
transaction. The file is closed and flushed with write access on Windows.

Verification opens staging read-only, checks integrity and exact inventory,
checks identity/digests, and independently compares decoded values against the
captured source. It does not merely serialize the source again with the same
writer. Wrong accounts/attempts, missing or extra data and changed values block.
Existing sealed files are accepted only when this independent check passes.
Unsealed/partial artifacts are retained and refused; the caller must journal a
new staging path rather than overwrite evidence. No migration authority is
changed. Physical power-loss behavior has not been established.

This stage currently covers the SQLite LocalStore snapshot, not external
account defaults, preferences, cursor JSON, key storage or HLC sidecars. Its
verification is of the source export, **not yet an independent target-domain
verifier**. It is not wired to the ABI or startup and does not bypass the core's
Windows-source refusal. Large-table chunking and resource bounds remain before
this internal format can be used for arbitrary production accounts; the current
value comparison is quadratic within a table.

The source reader now excludes SQLite's exact `sqlite_` reserved prefix rather
than using LIKE's wildcard underscore, so similarly named user tables are not
silently omitted.

Added `PrepareRollbackCopy` to the Windows client safety layer. It verifies the
retained backup, copies its payload into a new independently verified envelope,
and compares the full original/restored inventories. It rejects existing
output directories and corrupt snapshots. The restored tree is
`<destination>/payload`; original backup and live/new-version data stay intact.
This is offline rollback preparation, not active-profile replacement, an older
binary launcher, or sync rejoin. The account fence, complete backup set and HLC
policy must be handled before activation of an older version.

Validation for sealed staging / rollback-copy changes:

- Full Windows client rebuilt and linked successfully (`client-rollback-build.log`).
- gmk under its exclusive lock: 7 activation/recovery tests and all 6 Windows
  source/export tests passed (`core-export-tests-gmk.log`). This includes a
  deliberately incorrect export with recomputed chunk/root hashes: independent
  typed comparison still rejected it.
- Export interruption injection covers Created, Schema, Chunk, BeforeSeal and
  Committed. Reopen accepts only the committed sealed artifact; pre-commit
  artifacts remain present and blocked, including retry through the seal API.
  No process-kill or physical power-loss guarantee is inferred from this test.
- Initial Linux capture/export run passed 5 tests; the subsequently added
  self-consistent-wrong-export test was validated on Windows in the 6-test run.
- Client safety/rollback tests passed on gmk (`rollback-copy-gmk.log`): 12
  controller failure/restart boundaries plus the backup cases and restoration
  to a new verified copy, refusal of an occupied destination, and refusal of
  a corrupt retained snapshot. Source and newer live data are never replaced.
- Own test files and machine locks removed; installed Phi and phi-dev unchanged.
- Core patch reverse-check and repository whitespace checks passed. The saved
  patch includes both new Rust modules and the earlier activation/path fixes.

Still incomplete: kernel-compatible Windows sealed-export ABI/chunking,
Windows target-domain planner and independent target verifier, external sync
state/default conversion, durable migration activation/retention on Windows,
startup host/journal integration and active-profile offline rollback/rejoin.
No full legacy upgrade or older-binary launch has been validated. Production
cutover is disabled, and no changes were committed or pushed.
