// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_GUEST_TRANSFER_POLICY_H_
#define PHI_GUEST_TRANSFER_POLICY_H_
namespace phi_client {
// The path-based transfer operates only on the legacy store. Core transfer
// and account remount have not yet been implemented.
constexpr bool GuestTransferBlocked(bool from_guest, bool legacy_store) {
  return from_guest && !legacy_store;
}
}
#endif
