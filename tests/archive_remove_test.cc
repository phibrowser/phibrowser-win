// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_tab_archive_store.h"

#include <cassert>
#include <cstring>
#include <filesystem>

#include "third_party/sqlite/sqlite3.h"

namespace {
sqlite3* connection = nullptr;

int Capture(sqlite3* db, char**, const sqlite3_api_routines*) {
  connection = db;
  return SQLITE_OK;
}

int DenyCommit(void*, int op, const char* verb, const char*, const char*,
               const char*) {
  return op == SQLITE_TRANSACTION && std::strcmp(verb, "COMMIT") == 0
             ? SQLITE_DENY
             : SQLITE_OK;
}
}  // namespace

int main() {
  // Run standalone with assertions enabled. Only touch a fresh directory.
  const char* dir = "archive-remove-test";
  if (!std::filesystem::create_directory(dir)) {
    return 1;
  }
  assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(Capture)) ==
         SQLITE_OK);
  phi_client::PhiTabArchiveStore store;
  assert(store.Open(dir));
  sqlite3_reset_auto_extension();
  assert(sqlite3_exec(connection,
                      "INSERT INTO tabArchive VALUES "
                      "('a','p','s',1,'autoArchived','{}',0);",
                      nullptr, nullptr, nullptr) == SQLITE_OK);

  // Fail after DELETE has executed, leaving SQLite in a transaction.
  assert(sqlite3_set_authorizer(connection, DenyCommit, nullptr) == SQLITE_OK);
  assert(!store.Remove({"a"}));
  assert(sqlite3_set_authorizer(connection, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_get_autocommit(connection));
  assert(store.Remove({"a"}));
  assert(sqlite3_changes(connection) == 1);
  store.Close();
  std::filesystem::remove_all(dir);
}
