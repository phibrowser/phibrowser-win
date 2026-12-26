// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_STORE_H_
#define PHI_DATA_CORE_STORE_H_
#include "datacore/model/read_model.h"

namespace phi_client::data_core {
namespace model = phi_datacore::model;
namespace host = phi_datacore::host_v1;
// Immutable publication to the UI. Never expose the worker-owned ReadModel or
// copy core rows into LocalStore (that would start a second persistence writer).
struct StoreSnapshot {
  std::string account, store;
  uint64_t generation = 0, sequence = 0;
  int64_t revision = 0;
  bool available = false;
  model::Families stale;
  std::shared_ptr<const model::ProfilesView> profiles;
  std::shared_ptr<const model::SpacesView> spaces;
  std::shared_ptr<const model::PinsView> pins;
  std::shared_ptr<const model::BookmarksView> bookmarks;
  std::shared_ptr<const model::RulesView> rules;
  std::shared_ptr<const model::SettingsView> settings;
};
// UI-thread route. Binding a core account is sticky until explicit retirement;
// loading, failed reads and late posts must never fall through to legacy.
// Generation is assigned by the UI account owner, not the store UUID: mounting
// the same store again must invalidate messages and commands from its old host.
class BrowserStore {
 public:
  enum class Route { kLegacy, kWaiting, kCore, kUnavailable };
  bool Bind(std::string account, uint64_t generation);
  bool Install(std::shared_ptr<const StoreSnapshot> snapshot);
  // Detaches UI work but does NOT authorize legacy access. The worker may
  // still be retiring under its writer fence. A later core mount must use a
  // greater generation; returning to legacy requires a separately verified
  // rollback/startup handoff and a new owner, never a read fallback here.
  void Retire();
  Route route() const { return route_; }
  const std::string& account() const { return account_; }
  std::shared_ptr<const StoreSnapshot> snapshot() const { return snapshot_; }
  // Last complete immutable publication for display while a refresh is in
  // flight. Never use this older revision to admit writes or infer deletions.
  // Failed/retired mounts expose nothing, even if a prior view is retained.
  std::shared_ptr<const StoreSnapshot> display_snapshot() const {
    return route_ == Route::kCore ? display_snapshot_ : nullptr;
  }
  // Constructs a store/revision-bound command; admission is not persistence.
  // The UI must wait for the Completed receipt and subsequent snapshot, with no
  // optimistic change to these views. operation is a stable caller-owned ID.
  std::optional<host::Submission> Command(std::string operation,
                                        host::Command command) const;
 private:
  Route route_ = Route::kLegacy;
  std::string account_;
  uint64_t generation_ = 0, sequence_ = 0;
  std::shared_ptr<const StoreSnapshot> snapshot_, display_snapshot_;
  bool retired_ = false;
};
}
#endif
