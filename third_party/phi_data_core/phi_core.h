#ifndef PHI_DATA_CORE_H
#define PHI_DATA_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ABI 1.70. Two groups of calls share the buffer and status conventions below.
//
// Stateless helpers (merge, reset operation): an experimental group.
// It does not open a store or authorize publication.
// Account runtime (phi_core_info_v1 and the calls after it): mounts one account
// per handle and carries the messages of phi_host.proto, schema version 1.
//
// Calls are thread-safe when their output buffers and lifetimes are independent.
// Unwinding panics become INTERNAL_ERROR; allocation aborts are process-fatal.
typedef struct PhiBuffer {
  uint8_t* data;
  size_t len;
} PhiBuffer;

// A secret that the core hands to the host. It is its own type: free it with
// phi_core_secret_buffer_free_v1 only, which wipes it first.
typedef struct PhiSecretBuffer {
  uint8_t* data;
  size_t len;
} PhiSecretBuffer;

static const uint32_t PHI_CORE_OK = 0;
static const uint32_t PHI_CORE_INVALID_ARGUMENT = 1;
static const uint32_t PHI_CORE_INVALID_PAYLOAD = 2;
static const uint32_t PHI_CORE_INCOMPATIBLE_ENTITY = 3;
static const uint32_t PHI_CORE_INTERNAL_ERROR = 4;
static const uint32_t PHI_CORE_TOO_LARGE = 5;
// Account runtime only.
static const uint32_t PHI_CORE_INVALID_HANDLE = 6;
static const uint32_t PHI_CORE_NOT_MOUNTED = 7;
static const uint32_t PHI_CORE_BUSY = 8;
static const uint32_t PHI_CORE_RETIRED = 9;
static const uint32_t PHI_CORE_POISONED = 10;
static const uint32_t PHI_CORE_EXHAUSTED = 11;
// The token names no effect that waits for an answer.
static const uint32_t PHI_CORE_UNKNOWN_EFFECT = 12;

uint32_t phi_core_abi_version(void);

// Inputs remain readable and immutable until return. NULL is allowed only at zero
// length. Each payload is limited to 16 MiB. `out` must be aligned, writable,
// initialized to {NULL, 0}, exclusive, and not overlap either input.
// On error it remains unchanged. On success, copy/read the result before freeing.
// Do not copy a nonempty PhiBuffer descriptor: it owns one allocation.
uint32_t phi_core_merge_v1(const uint8_t* local, size_t local_len,
                           const uint8_t* remote, size_t remote_len, PhiBuffer* out);

// Last-device account reset, PUT /keys/v1/reset-operations/{operation_uuid}.
// Stateless helpers only: they open no store and grant no cleanup authority.
// `operation` points to 16 readable bytes. `out` has the merge contract above.
static const uint32_t PHI_CORE_RESET_OUTCOME_RESET = 1;
static const uint32_t PHI_CORE_RESET_OUTCOME_NOT_LAST_DEVICE = 2;
static const uint32_t PHI_CORE_RESET_OUTCOME_DEVICE_NOT_FOUND = 3;
static const uint32_t PHI_CORE_RESET_OUTCOME_UNAUTHORIZED = 4;
static const uint32_t PHI_CORE_RESET_OUTCOME_UNKNOWN = 5;

// Writes the canonical lowercase path.
uint32_t phi_core_reset_operation_path_v1(const uint8_t* operation, PhiBuffer* out);

// Writes {"device_key_id":"..."} for a UTF-8 device key ID of 8-64 bytes from
// [A-Za-z0-9_-]; any other ID is INVALID_ARGUMENT and writes nothing.
uint32_t phi_core_reset_operation_body_v1(const uint8_t* device, size_t device_len,
                                          PhiBuffer* out);

// Classifies one answer to the exact (operation, device) request into a
// PHI_CORE_RESET_OUTCOME_* value written to `outcome` only on OK. Refusals come
// from the error body's code alone; a success echoing another request is
// UNKNOWN. Pass status 0 for a transport failure. `body` is at most 64 KiB
// (TOO_LARGE otherwise); `device` is UTF-8 of at most 64 bytes.
uint32_t phi_core_reset_operation_classify_v1(uint32_t status, const uint8_t* body,
                                              size_t body_len, const uint8_t* operation,
                                              const uint8_t* device, size_t device_len,
                                              uint32_t* outcome);

// ---- Account runtime -------------------------------------------------------
//
// One worker thread per mounted account owns that account's lock and store. A
// handle names one mount; it is never zero and is dead for every call once
// phi_core_join_close_v1 has answered. Messages are phi_host.proto version 1:
// the core refuses an unknown field, an unknown enum value and an unset oneof
// (INVALID_PAYLOAD for bytes that are not the message, INVALID_ARGUMENT for a
// message whose content is missing or out of range). Inputs are copied before
// the call returns and are limited to 16 MiB (TOO_LARGE). Every `out` follows
// the merge contract above and is freed with phi_core_buffer_free_v1.
//
// All calls return at once except phi_core_poll_v1 and phi_core_join_close_v1,
// which wait at most the given time: call them on a background thread, never on
// a UI thread. Schema version 1 has one sync status, the SyncStatus of the
// unlock: whether the device and its keys are unlocked, wait for a retry, or
// need the user. Since ABI 1.40 a reduced report stands beside it (SyncReport:
// the time of the last round that published everything, whether a round runs,
// the category of a problem, the failed rounds in a row, whether a new setup
// is required). It has no count per kind and no held-input message: nothing
// says what waits for publication or what arrived and is held. Its Pin listing,
// the Pins snapshot, shows materialized Pins of the actual
// scope only: a dormant Pin, a backup of another scope and held sync input are
// never listed. Events are mount status, scan progress, changes, command
// results, receipts, snapshots, effects, the status of the unlock and the
// reduced report.
//
// Secrets: five cross this boundary, each through a call of its own and
// never in a message, an event or a PhiBuffer. The device private key enters
// the core through phi_core_complete_effect_secret_v1. The recovery code of
// new account keys leaves the core once, through phi_core_take_secret_v1, so
// that the host can show it. The recovery code that the user typed enters the
// core through phi_core_submit_secret_v1. Since ABI 1.39 the Chromium sync
// passphrase of a Profile leaves the core through phi_core_take_secret_v1,
// once per ReadChromiumPassphrase that answers READY: the key of that
// Profile's Profile of the account as 64 lowercase hexadecimal characters,
// for a mapped, available Profile whose key the core opened in a ready
// unlock. The host keeps it in memory only and hands it to Chromium, whose
// own sync of that Profile it unlocks; the core uses that key for nothing
// else. Since ABI 1.43 the new device private key of a removal of this
// device or of a reset of the account's sync data leaves the core through
// phi_core_take_secret_v1, once, under the handover_ticket of the
// DeviceKeyRotation effect that stages it, as 64 lowercase hexadecimal
// characters of its 32 bytes: the core generates it only after the host
// proved that no candidate is staged, and the host keeps it in its own
// secret storage as the staged candidate, as it keeps the device key it
// hands in. A key that the host never took is wiped with that effect's
// answer; the old key stays the device's key until the host proved the
// candidate and its activation. Since ABI 1.50 the deletion of an
// account's data asks the host to remove that account's device-key items
// by reference and to prove their absence; no secret crosses for it.
// Since ABI 1.68 a device private key also enters
// phi_core_device_public_key_v1, which writes only its public key and keeps
// nothing: the core's copy is wiped before the call returns.
// No key of the account or of the Phi data, no other form of a
// Profile key and no token crosses at all. The host sends the requests of the
// HttpRequest effect itself and adds the account's bearer token there. Since
// ABI 1.5 these include the commands of a sync round. A pull sends the core's
// cursor and brings the account's entities as the service holds them; a
// commit sends the entities that this device changed. Every entity is sealed
// with a key that never leaves the core.

// Writes a CoreInfo message.
uint32_t phi_core_info_v1(PhiBuffer* out);

// Writes the PlannedIds of an execute Submission: the local IDs that its command
// creates when the Store accepts it. The answer of the accepted command names
// exactly these IDs. The call is stateless: it names no handle, opens no store
// and reads no row. A receipt query or a read is INVALID_ARGUMENT.
// Since ABI 1.33, for CreateSpace only: the planned IDs are a function of the
// submission's store and operation alone, whatever the command's other members
// and the expected revision, so a host may plan them before it knows the
// content and send the creation under that operation later. For every command,
// a repeat of an operation with other content fails (OPERATION_ID_CONFLICT), so
// one operation creates at most one Space.
uint32_t phi_core_planned_ids_v1(const uint8_t* submission, size_t submission_len,
                                 PhiBuffer* out);

// Since ABI 1.68: writes the public key of a device private key, the 32 bytes
// of its X25519 public key (RFC 7748), in the form of the public-key fields of
// DeviceKeyRotation and DeviceKeyRotationState. `private_key` is the 32 bytes
// that read_device_key is answered with (the 64 hexadecimal characters that a
// STAGE hands over decode to them); a scalar that is not clamped gives the
// public key of its clamped form. The call is stateless: it names no handle,
// needs no mount and keeps nothing; the core's copy of the key is wiped before
// it returns, and the host wipes its own. INVALID_ARGUMENT for a null key or a
// key that is not 32 bytes. A host calls it only when CoreInfo.abi_minor is 68
// or more (and, when it loads the library at run time, the symbol exists); a
// host may go on deriving the public key itself, which stays valid.
uint32_t phi_core_device_public_key_v1(const uint8_t* private_key,
                                       size_t private_key_len, PhiBuffer* out);

// Starts mounting the account of an OpenRequest and writes its handle. The mount
// status arrives through phi_core_poll_v1. A mount that fails still needs
// phi_core_join_close_v1. EXHAUSTED when no thread or slot is available.
uint32_t phi_core_open_v1(const uint8_t* request, size_t request_len, uint64_t* handle);

// Accepts a Submission into the bounded mailbox and writes its ticket. Acceptance
// is not a result: the result is exactly one Completed event. NOT_MOUNTED before
// the mount is ready, BUSY when the mailbox is full (nothing is accepted),
// RETIRED after close was requested, POISONED after a panic on the worker.
uint32_t phi_core_submit_v1(uint64_t handle, const uint8_t* submission,
                            size_t submission_len, uint64_t* ticket);

// Accepts a Submission that travels with a secret: confirm_recovery or
// join_with_recovery, with the recovery code that the user typed as UTF-8 text
// in `secret`. The core copies the secret into memory that it wipes when the
// work ends; the host wipes its own copy after the call. The statuses are
// those of phi_core_submit_v1. INVALID_ARGUMENT also for a submission of
// another kind and for a secret that is no UTF-8 text; nothing is accepted
// then. Either of the two through phi_core_submit_v1 is INVALID_ARGUMENT.
uint32_t phi_core_submit_secret_v1(uint64_t handle, const uint8_t* submission,
                                   size_t submission_len, const uint8_t* secret,
                                   size_t secret_len, uint64_t* ticket);

// Takes the secret that the Completed event of `ticket` announced: with
// AccountKeys and RECOVERY_CODE, the recovery code of the new keys as UTF-8
// text; with ChromiumPassphrase and READY (ABI 1.39), the passphrase as 64
// lowercase hexadecimal characters; with the handover_ticket of a
// DeviceKeyRotation effect that stages a key (ABI 1.43), that new device
// private key as 64 lowercase hexadecimal characters. It is handed over
// once; the host uses it and frees it with phi_core_secret_buffer_free_v1.
// `out` must be aligned, writable, exclusive and initialized to {NULL, 0}. OK with `out` still
// {NULL, 0} means that the ticket names no secret that waits: it was taken
// already, a later one replaced it, or the worker has ended. A mount holds
// one recovery code at most (a later one replaces it), one device key at
// most, which waits only while its effect waits (the effect's answer or the
// end of the mount wipes it), and four secrets in all (a later one replaces
// the oldest that is no device key); a replaced secret is wiped. The host
// takes each secret right after the answer or the effect that announced it.
uint32_t phi_core_take_secret_v1(uint64_t handle, uint64_t ticket,
                                 PhiSecretBuffer* out);

// Answers one effect of a mount with an EffectCompletion. An Effect event names
// work that only the host can do; the host answers each effect exactly once with
// the token of the effect. UNKNOWN_EFFECT when the token names no effect that
// waits (answered already, of another mount, or after the mount closed);
// INVALID_ARGUMENT when the answer is of another kind than the effect asks for,
// and the effect then still waits. Neither reaches the store.
uint32_t phi_core_complete_effect_v1(uint64_t handle, const uint8_t* completion,
                                     size_t completion_len);

// Answers the read_device_key or create_device_key effect of a mount with the
// device private key, 32 bytes, from the platform's secret store. `mount` and
// `serial` are the token of the effect. The core copies the key into memory
// that it wipes when the unlock or the step of the setup ends; the host wipes
// its own copy after the call. A host that has
// no key answers with phi_core_complete_effect_v1 and device_key_missing
// instead. UNKNOWN_EFFECT when the token names no effect that waits;
// INVALID_ARGUMENT for a key that is not 32 bytes, a token without a mount or a
// serial, or an effect that asks for something else, which then still waits.
uint32_t phi_core_complete_effect_secret_v1(uint64_t handle, uint64_t mount,
                                            uint64_t serial, const uint8_t* key,
                                            size_t key_len);

// Takes the next Event in order, waiting at most wait_ms. OK with `out` still
// {NULL, 0} means that nothing arrived, or that the worker has ended and every
// event was taken. Completed events are never dropped; progress is replaceable.
uint32_t phi_core_poll_v1(uint64_t handle, uint32_t wait_ms, PhiBuffer* out);

// Removes accepted work that has not started. Writes 1 when it will never run
// (its Completed event says cancelled); 0 when it started or finished already,
// or when the ticket names nothing.
uint32_t phi_core_cancel_v1(uint64_t handle, uint64_t ticket, uint32_t* cancelled);

// Cancels a mount that is not ready yet. It is never retried automatically.
uint32_t phi_core_cancel_mount_v1(uint64_t handle);

// Requests retirement and returns at once. New submissions fail from now on.
// Accepted work still runs, then the close checkpoint is taken within
// deadline_ms, or within the default 120 seconds when deadline_ms is 0.
uint32_t phi_core_begin_close_v1(uint64_t handle, uint32_t deadline_ms);

// Waits at most wait_ms for the worker to end. When it has ended, writes a
// JoinResult with every event that was not taken and retires the handle. OK with
// `out` still {NULL, 0} means that the worker is still running and the handle
// stays valid. A mount must be joined even when it failed or was poisoned.
uint32_t phi_core_join_close_v1(uint64_t handle, uint32_t wait_ms, PhiBuffer* out);

// ---- Buffers ---------------------------------------------------------------

// Pass the exact unmodified descriptor from this library, with no readers left.
// Releases through the allocating library and zeroes the descriptor. NULL and an
// already zero descriptor are no-ops. A copied descriptor is NOT safe to free twice.
void phi_core_buffer_free_v1(PhiBuffer* buffer);

// Wipes and frees a secret from phi_core_take_secret_v1 and zeroes the
// descriptor, under the rules of phi_core_buffer_free_v1.
void phi_core_secret_buffer_free_v1(PhiSecretBuffer* buffer);

#ifdef __cplusplus
}
#endif
#endif
