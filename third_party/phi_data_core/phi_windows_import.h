// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_WINDOWS_IMPORT_V1_H
#define PHI_WINDOWS_IMPORT_V1_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Experimental, separately negotiated extension. The main wire ABI stays 1.70.
// Not enabled by CoreInfo or by a host journal. Link only the exact pinned core.
typedef struct PhiWindowsTextV1 { const uint8_t* data; size_t len; } PhiWindowsTextV1;
typedef struct PhiWindowsImportRequestV1 {
  uint32_t action; // 1 prepare; 2 activate; 3 inspect bound attempt without migration writes.
  PhiWindowsTextV1 backend, account, backup_payload, control_directory;
  uint8_t attempt[16], target[16], verification[32];
  int64_t wall_ms;
} PhiWindowsImportRequestV1;
typedef struct PhiWindowsImportResultV1 {
  uint32_t authority; // 1 legacy, 2 core.
  uint32_t stage; // 4 verified, 6 core-active, 7 retained.
  uint8_t target[16], verification[32];
} PhiWindowsImportResultV1;
uint32_t phi_windows_import_abi_version_v1(void);
// Blocking worker-only call. Host must hold the full-user-data writer fence,
// join all legacy writers, and verify the immutable rollback backup first.
// Paths are absolute UTF-8, each input is nonempty and at most 32768 bytes.
// Control directory must already exist. Data filename is always data.sqlite.
// Input/output must be aligned, initialized, nonoverlapping and valid until
// return. Output must be zeroed. Uses PHI_CORE_* status codes; errors leave out
// unchanged but may leave durable progress. Resume with the same identity,
// backup and attempt; never fall back to legacy. The kernel owns its account
// lock for the entire call. No mounted runtime, network or secret calls here.
uint32_t phi_windows_import_v1(const PhiWindowsImportRequestV1*, PhiWindowsImportResultV1*);
#ifdef __cplusplus
}
#endif
#endif
