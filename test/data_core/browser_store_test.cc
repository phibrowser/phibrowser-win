// The UI route must not turn mount failure or delayed events into legacy writes.
#include "client/phi_data_core_store.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
int main() {
  BrowserStore ui;
  assert(ui.route()==BrowserStore::Route::kLegacy);
  assert(ui.Bind("synthetic|user",1));
  host::Command edit;auto& space=edit.kind.emplace<host::Command::kEditSpace>();
  space.space="work";space.name="new name";
  assert(!ui.Command(std::string(16,'x'),edit));
  auto snapshot=std::make_shared<StoreSnapshot>();
  snapshot->account="synthetic|user";snapshot->store=std::string(16,'s');
  snapshot->generation=1;snapshot->sequence=1;snapshot->revision=7;
  snapshot->available=true;
  assert(!ui.Install(snapshot)); // No partially loaded account.
  snapshot->profiles=std::make_shared<model::ProfilesView>();
  snapshot->spaces=std::make_shared<model::SpacesView>();
  snapshot->pins=std::make_shared<model::PinsView>();
  snapshot->bookmarks=std::make_shared<model::BookmarksView>();
  snapshot->rules=std::make_shared<model::RulesView>();
  snapshot->settings=std::make_shared<model::SettingsView>();
  assert(ui.Install(snapshot));
  assert(ui.display_snapshot()==snapshot);
  const auto command=ui.Command(std::string(16,'x'),edit);
  assert(command);
  assert(!ui.Command("short",edit));
  const auto& execute=std::get<host::Submission::kExecute>(command->work);
  assert(execute.store==snapshot->store && execute.expected_revision==7);
  assert(!ui.Install(snapshot)); // Reordered/duplicated UI delivery.
  auto bad=std::make_shared<StoreSnapshot>(*snapshot);bad->sequence=2;
  bad->account="another-account";assert(!ui.Install(bad));
  bad->account=snapshot->account;bad->store="another-store";assert(!ui.Install(bad));
  bad->store=snapshot->store;bad->revision=6;assert(!ui.Install(bad));
  bad->revision=8;bad->stale.Add(host::Family::kSpaces);assert(ui.Install(bad));
  assert(!ui.Command(std::string(16,'x'),edit)); // Await authoritative refresh.
  assert(ui.snapshot()==bad && ui.display_snapshot()==snapshot);
  auto ended=std::make_shared<StoreSnapshot>(*bad);ended->sequence=3;ended->available=false;
  assert(ui.Install(ended));assert(ui.route()==BrowserStore::Route::kUnavailable);
  assert(!ui.display_snapshot());
  assert(!ui.Command(std::string(16,'x'),edit));
  auto revived=std::make_shared<StoreSnapshot>(*snapshot);revived->sequence=4;revived->revision=9;
  assert(!ui.Install(revived)); // Terminal publication stays terminal for this generation.
  assert(!ui.Bind("another-account",2)); // Explicit retirement required.
  ui.Retire();assert(ui.route()==BrowserStore::Route::kUnavailable);
  assert(!ui.Command(std::string(16,'x'),edit));assert(!ui.Install(revived));
  assert(!ui.Bind("synthetic|user",1));
  assert(ui.Bind("synthetic|user",2));assert(!ui.Install(snapshot));
  assert(!ui.display_snapshot());
  auto next=std::make_shared<StoreSnapshot>(*snapshot);next->generation=2;
  assert(ui.Install(next));
  assert(ui.snapshot()->spaces==snapshot->spaces); // Immutable retained view.
  std::puts("PASS UI routing: six-family readiness, stale/account/store/revision/generation rejection, no legacy fallback");
}
