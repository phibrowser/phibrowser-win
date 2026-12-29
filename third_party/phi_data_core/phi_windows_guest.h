// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_WINDOWS_GUEST_BOOKMARKS_V1_H
#define PHI_WINDOWS_GUEST_BOOKMARKS_V1_H
#include "phi_windows_import.h"
#ifdef __cplusplus
extern "C" {
#endif
// Experimental extension, independent of the pinned shipping import ABI.
// Requires two stopped, already activated core accounts and verified backups.
// Maps unique native profile GUIDs and converts active Pin scopes. Never retire the guest
// or enable production switching based on this partial transfer.
typedef struct PhiGuestPlanV1 {
  uint8_t source[32], destination[32], target_store[16], folder[32];
  int64_t initial_revision;
  uint32_t count;
} PhiGuestPlanV1;
typedef struct PhiGuestRequestV1 {
  uint32_t action;
  PhiWindowsTextV1 backend, account, guest_dir, target_dir, title;
  PhiGuestPlanV1 plan;
} PhiGuestRequestV1;
typedef struct PhiGuestResultV1 {
  PhiGuestPlanV1 plan;
  uint32_t committed;
} PhiGuestResultV1;
uint32_t phi_windows_guest_merge_abi_version_v1(void);
// Hold the device writer fence. Use absolute UTF-8 control directories.
// 1 inspects with zero plan. Persist the result and exact inputs before
// 2 commits. On error use 3 with the original plan to resolve the receipts.
// Never infer failure from a lost response. Inputs are immutable and valid
// until return. Output is exclusive, disjoint and zeroed on entry.
uint32_t phi_windows_guest_merge_v1(const PhiGuestRequestV1*, PhiGuestResultV1*);
// Only successful action 3 visits mappings. Copy borrowed strings synchronously.
typedef uint32_t (*PhiGuestVisitV1)(void*, PhiWindowsTextV1, PhiWindowsTextV1);
uint32_t phi_windows_guest_visit_v1(const PhiGuestRequestV1*, PhiGuestResultV1*, PhiGuestVisitV1, void*);
#ifdef __cplusplus
}
#endif
#endif
