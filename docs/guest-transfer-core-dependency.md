# Guest transfer: required core operation

Status: blocked on phi-data-core. The Windows candidate pins core revision
`aa256d5fc0035c90c9a58905b87323b8d4d1c708`, ABI 1.70
(`data-core-candidate.lock.json`). This note describes the dependency; it does
not enable guest transfer or cutover. Linux integration's immutable views,
serialized host callbacks, typed receipts and retirement remain the host
alignment; they do not supply an atomic cross-store merge.

## Existing host mapping evidence

The shared legacy client implementation at
`phi-client-core/core/client/phi_guest_migration.cc` supplies a starting
point for visible-data semantics, not a complete core-store transfer contract.
It retains profile IDs, maps the default Space to the default Space, derives
operation-bound replacements for colliding non-default Space and bookmark IDs,
places default-Space bookmarks under an imported folder, and plans Pin copies
against destination scope. URL rules with an existing normalized destination
signature are skipped. It strips guest bookmark sync identity and update
stamps so the destination can mint its own. It captures only active Pins and
live URL rules and therefore cannot be used as a complete snapshot of a core
store containing dormant, deleted or held state. The actual frozen-source
protocol and fidelity-preserving handling of those states remain unimplemented.

## Evidence in the pinned source

- `include/phi_host.proto` defines `ReadSnapshot` as a family of presentation
  state (lines 879–893). Its Pin snapshot explicitly excludes dormant Pins,
  backups of another scope and held sync input (around line 5631). It cannot
  prove a complete frozen guest state.
- The `Command` oneof (around lines 906–956) has separate `ImportBookmarks`
  and `ImportPins` commands, but no whole-store guest merge. Each import has a
  1000-row bound and can skip a URL or drop a second pane; bookmark imports
  also omit local images (around lines 1340–1362 and 1536–1558). Executing
  these commands sequentially makes partial changes visible and does not
  preserve all state. Per-command `ReceiptQuery` cannot turn those transactions
  into one atomic merge.
- `crates/phi-store/src/migration_activate.rs` describes a verified legacy
  build renamed to the account data path and a control transaction switching
  authority from Legacy to Core. It activates a replacement target, not a
  merge into a mounted existing account. Setup/rejoin merge tests concern a
  device rejoining an account and do not establish a cross-store guest import.
- `client/phi_data_core_guest_transfer.h` defines a backend contract and
  `phi_data_core_guest_transfer.cc` conservatively holds unknown outcomes.
  The Windows journal is host evidence, not proof that the destination core
  committed an import. No production backend implements this contract.

## Required upstream contract

1. A versioned, complete, immutable guest snapshot/export, with a durable
   identity and integrity witness, covering all persisted state and the
   relationships necessary to restore it, including non-presented and held
   state. Define incompatible versions and explicit refusal for unsupported or
   unrepresentable data; no silent skips or transformations.
2. A core-owned destination operation bound to one operation ID, source store
   and snapshot identity, destination account and store, and the complete
   mapping/conflict policy. It must validate the entire input and commit all
   destination changes, mappings, and durable operation-bound outcome in one
   atomic transaction, or commit none. Specify collision, identity, ordering,
   sync and local-only data semantics and reject anything the contract cannot
   faithfully handle.
3. Durable, read-only operation lookup after process restart/remount, binding
   the outcome to the same inputs and destination; a reused operation ID with
   different inputs must be refused. A missing/uncertain outcome must not
   authorize another dispatch unless the core contract proves it safe. The
   host receipt must be checked against that core evidence.
4. Defined source freeze and exclusive writer/identity lease rules across
   snapshot, destination commit and recovery, including conflicting mounts,
   lock ordering and source retention. Source cleanup and account remount need
   separately validated ownership and must not precede proven success.

## Minimal implementation sequence

1. Introduce a core-owned transfer session that takes both account writer
   leases in a stable order, blocks new guest writes and waits for in-flight
   work to retire. Make the guest source a durable, immutable copy with a
   full-schema verification digest and source identity. Retain it on every
   error and across restart; do not infer freeze from a presentation snapshot.
2. In core, enumerate each persisted family and its references. Use the legacy
   profile, Space, bookmark, Pin and rule mapping described above where it is
   lossless; extend the plan to dormant and held records. Refuse unsupported
   state before changing the target. Account-scoped sync claims and keys must
   not be copied as if they belonged to the destination account.
3. Bind the source digest, destination identity and complete deterministic
   mapping to one operation. Under the destination writer, validate against
   its current revision, then write every family, mappings and the receipt in
   the existing immediate SQLite transaction. Check revision and operation-ID
   conflicts inside the transaction. Any planner or write failure rolls back.
4. Expose typed dispatch and request-bound receipt lookup through the host ABI.
   The existing `receipt_for_request` demonstrates digest-bound lookup for a
   single core command; it does not implement this multi-family operation.
   On restart, query first and keep the source held whenever the outcome is
   unknown. Only after verified commit and sidecar drain may the host remount.

The missing invariants are complete source quiescence across browser sidecars,
lossless mapping of every persisted family and its references, destination sync
ownership and replay semantics, and one recoverable transaction. No current
host-only journal or sequence of existing import commands proves these.

Before connecting the backend, exercise full-fidelity mixed-state fixtures,
identity and conflict mappings, unsupported-state refusal, duplicate and
mismatched operation IDs, concurrent writers and lease loss, and injected
interruptions before/during/after commit and before host receipt persistence.
After reopening, verify either the unchanged destination or the complete merge
with its matching durable receipt, never a partial merge; verify lookup and
repeated recovery do not duplicate rows, and the guest source is retained on
all uncertain or failed outcomes. Include real Windows filesystem/process
restarts; those tests alone are not physical power-loss proof.
