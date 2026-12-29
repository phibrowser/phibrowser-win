// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_GUEST_TRANSFER_H_
#define PHI_DATA_CORE_GUEST_TRANSFER_H_
#include <optional>
#include <string>

namespace phi_client::data_core {
// Immutable identity and source snapshot of one transfer. The snapshot token
// must identify a durable, frozen guest snapshot, not a mutable live view.
struct GuestTransferIntent {
  std::string operation, source_store, source_snapshot, destination_account, destination_store;
  bool operator==(const GuestTransferIntent&) const = default;
};
struct GuestTransferReceipt {
  GuestTransferIntent intent;
  // Opaque backend evidence of a verified, durable whole-snapshot import.
  std::string import_token;
  bool operator==(const GuestTransferReceipt&) const = default;
};
// Caller must hold exclusive source and destination writer leases across the
// call. Implementations must durably flush successful writes before returning.
// Read failures must be distinguished from absent records.
class GuestTransferJournal {
 public:
  enum class State { kAbsent, kPresent, kError };
  virtual ~GuestTransferJournal() = default;
  virtual State ReadIntent(GuestTransferIntent*) = 0;
  virtual State ReadReceipt(GuestTransferReceipt*) = 0;
  // Create-only: failure, including an existing record, is not success.
  virtual bool CreateIntent(const GuestTransferIntent&) = 0;
  virtual bool CreateReceipt(const GuestTransferReceipt&) = 0;
};
class GuestTransferBackend {
 public:
  virtual ~GuestTransferBackend() = default;
  // Lookup is strictly operation-bound. Missing or unknown never permits a
  // second dispatch, and Lookup must be read-only. Dispatch/lookup must independently validate that the
  // complete frozen snapshot reached this exact destination durably and return
  // only verified, operation-bound evidence. A nonempty token alone is not
  // proof; this interface has no concrete production backend yet.
  virtual std::optional<GuestTransferReceipt> Dispatch(const GuestTransferIntent&) = 0;
  virtual std::optional<GuestTransferReceipt> Lookup(const GuestTransferIntent&) = 0;
};
// A receipt is returned only after durable recording. Any uncertainty remains
// held; this function never deletes guest data or remounts the account.
std::optional<GuestTransferReceipt> RunGuestTransfer(
    const GuestTransferIntent&, GuestTransferJournal&, GuestTransferBackend&);
}
#endif
