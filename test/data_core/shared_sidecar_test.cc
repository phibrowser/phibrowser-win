// Offline only. Exercise the same lease-time routing and legacy JSON stores
// on an extracted synthetic witness, never on a browser's profile.
#include "client/phi_rollback_sidecars.h"
#include "client/phi_sync_store_win.h"
#include <cstdio>
#include <cstdlib>

using namespace phi_client;
#define REQUIRE(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d\n",__LINE__); std::exit(1); } } while (0)

int wmain(int argc, wchar_t** argv) {
  REQUIRE(argc == 2);
  const std::wstring root = argv[1];
  REQUIRE(root.starts_with(L"C:\\phi-cu-general-rejoin-") &&
          root.find(L"..") == std::wstring::npos);
  const auto user = root + L"\\user";
  const auto dir = user + L"\\Phi\\syncstate\\";
  const auto state_a = dir + L"synthetic_user.json";
  const auto state_b = dir + L"synthetic_second.json";
  auto resolve = [&](bool first) {
    return PhiRollbackSidecarPath(user, first ? state_a : state_b,
                                 first ? "synthetic|user" : "synthetic|second");
  };
  const auto a = resolve(true), b = resolve(false);
  REQUIRE(a && b && a != b);
  REQUIRE(!PhiRollbackSidecarPath(user, state_b, "synthetic|user"));
  REQUIRE(!PhiRollbackSidecarPath(user, state_a, "unregistered"));
  REQUIRE(PhiRollbackSidecarPath(root, root + L"\\unused.json", "other") ==
          root + L"\\PhiSyncSidecars.json");
  std::string original_a, original_b;
  REQUIRE(PhiReadFileBytes(*a, &original_a) && PhiReadFileBytes(*b, &original_b));
  REQUIRE(PhiWriteFileAtomic(*a, original_b) && !resolve(true));
  REQUIRE(PhiWriteFileAtomic(*a, "{") && !resolve(true));
  REQUIRE(PhiRemoveFileIfPresent(*a) && !resolve(true) && resolve(false));
  REQUIRE(PhiWriteFileAtomic(*a, original_a));
  const auto index = dir + L"sidecars-v1.json";
  std::string binding;
  REQUIRE(PhiReadFileBytes(index, &binding));
  REQUIRE(PhiRemoveFileIfPresent(index) && !resolve(true) && !resolve(false));
  const auto scoped = dir + L"sidecars-v1";
  const auto saved = dir + L"saved";
  REQUIRE(::MoveFileW(scoped.c_str(), saved.c_str()));
  REQUIRE(!resolve(true) && !resolve(false));
  REQUIRE(PhiWriteFileAtomic(index, binding));
  REQUIRE(!resolve(true) && !resolve(false));
  REQUIRE(::MoveFileW(saved.c_str(), scoped.c_str()));
  // A retired writer completing after B mounts must never touch B.
  PhiSyncSidecarFile retired(*a);
  PhiSyncSidecarFile active(*b);
  REQUIRE(active.Set("fixture", 22, "B"));
  REQUIRE(retired.Set("fixture", 11, "A"));
  for (bool first : {true,false,true,false}) {
    auto path = resolve(first);
    REQUIRE(path);
    PhiSyncSidecarFile reopened(*path);
    REQUIRE(reopened.Timestamp("fixture") == (first ? 11 : 22));
    REQUIRE(reopened.Value("fixture") == (first ? "A" : "B"));
  }
  REQUIRE(retired.ClearSidecars() && resolve(true));
  REQUIRE(!PhiSyncSidecarFile(*a).Timestamp("fixture"));
  REQUIRE(PhiSyncSidecarFile(*b).Timestamp("fixture") == 22);
  REQUIRE(PhiWriteFileAtomic(*a, original_a) && PhiWriteFileAtomic(*b, original_b));
  std::puts("PASS A-B-A-B, late writes, clear isolation, partial, corrupt and swapped metadata");
}
