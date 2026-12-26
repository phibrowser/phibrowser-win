#include "client/phi_account_storage.h"
#include <cassert>
#include <cstdio>
#include <filesystem>

int main() {
  namespace fs = std::filesystem;
  const fs::path root = fs::current_path() / L"account-defaults-retry";
  assert(!fs::exists(root));
  assert(fs::create_directory(root));
  phi_client::PhiAccountDefaults defaults;
  defaults.Load(root.wstring());
  defaults.SetInt("test-value", 42);  // The defaults directory is missing.
  assert(!defaults.Flush());
  assert(fs::create_directory(root / L"defaults"));
  assert(defaults.Flush());
  phi_client::PhiAccountDefaults reopened;
  reopened.Load(root.wstring());
  assert(reopened.GetInt("test-value", 0) == 42);
  assert(reopened.Flush());
  std::puts("PASS account defaults retry after failed write and reopen");
}
