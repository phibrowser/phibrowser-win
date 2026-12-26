#include "client/phi_data_core_profile_work.h"
#include <cassert>
#include <iostream>
using namespace phi_client::data_core;
std::shared_ptr<StoreSnapshot> Snapshot(uint64_t sequence) {
  auto s=std::make_shared<StoreSnapshot>();
  s->account="synthetic";s->store=std::string(16,'s');s->generation=1;s->sequence=sequence;s->available=true;
  s->profiles=std::make_shared<model::ProfilesView>();s->spaces=std::make_shared<model::SpacesView>();
  s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();
  s->rules=std::make_shared<model::RulesView>();s->settings=std::make_shared<model::SettingsView>();
  return s;
}
int main() {
  BrowserStore store;assert(store.Bind("synthetic",1));auto s=Snapshot(1);assert(store.Install(s));
  std::vector<host::Submission> submissions;
  std::vector<ProfileWork::Admission> admissions;
  std::vector<ProfileWork::Result> results;
  ProfileWork work(store,[&](host::Submission sub,ProfileWork::Admission admit) {
    submissions.push_back(std::move(sub));admissions.push_back(std::move(admit));return true;
  });
  auto done=[&](ProfileWork::Result result){results.push_back(std::move(result));};
  const std::string create(16,'c'),rename(16,'r');
  assert(work.Add(create,"Synthetic",done));assert(results.empty());
  assert(!work.Add(create,"Different",done));
  assert(std::get<host::Submission::kAddProfile>(submissions.back().work).store==s->store);
  admissions.back()(true,71);
  host::Completed conflict;conflict.ticket=71;conflict.result=host::StoreError{host::StoreErrorCode::kStaleSession};
  const auto first=submissions.back();work.Completed(conflict);
  assert(results.empty() && submissions.size()==2 && submissions.back()==first);
  admissions.back()(true,81);
  work.Completed(conflict);assert(submissions.size()==2); // Old ticket cannot retry again.
  host::Completed receipt;receipt.ticket=81;receipt.result=host::ProfileAddition{host::ProfileAdditionOutcome::kAdded,"Profile Core c","Synthetic"};
  host::Completed foreign=receipt;foreign.ticket=72;work.Completed(foreign);assert(results.empty());
  work.Completed(receipt);assert(results.empty()); // Receipt alone cannot update UI.
  auto profiles=std::make_shared<model::ProfilesView>();profiles->profiles={{"Profile Core c","Synthetic",true,false}};
  s=Snapshot(2);s->profiles=profiles;s->stale.Add(host::Family::kProfiles);assert(store.Install(s));work.ViewChanged();assert(results.empty());
  s=Snapshot(3);s->profiles=profiles;assert(store.Install(s));work.ViewChanged();
  assert(results.size()==1 && results.back().status==ProfileWork::Status::kApplied && results.back().profile=="Profile Core c");
  work.Completed(receipt);assert(results.size()==1);assert(!work.Add(create,"Synthetic",done));
  assert(work.Rename(rename,"Profile Core c","Renamed",done));admissions.back()(true,73);
  receipt.ticket=73;receipt.result=host::LocalProfileRename{host::LocalProfileRenameOutcome::kRenamed,"Renamed (2)"};
  work.Completed(receipt);assert(results.size()==1);
  profiles=std::make_shared<model::ProfilesView>(*profiles);profiles->profiles[0].display_name="Renamed (2)";
  s=Snapshot(4);s->profiles=profiles;assert(store.Install(s));work.ViewChanged();
  assert(results.size()==2 && results.back().name=="Renamed (2)");
  assert(work.Add(std::string(16,'u'),"Unresolved",done));admissions.back()(true,74);
  receipt.ticket=74;receipt.result=host::ProfileAddition{host::ProfileAdditionOutcome::kUnresolved,{},{}};
  work.Completed(receipt);assert(results.back().status==ProfileWork::Status::kUnresolved);
  assert(work.Add(std::string(16,'x'),"Switching",done));
  store.Retire();assert(store.Bind("synthetic",2));s=Snapshot(1);s->generation=2;assert(store.Install(s));
  work.ViewChanged();assert(results.back().status==ProfileWork::Status::kRetired);
  auto count=results.size();admissions.back()(true,75);work.Completed(receipt);assert(results.size()==count);
  assert(!work.Add(std::string(16,'z'),"Late",done));
  // Deferred transport callbacks cannot use a destroyed owner.
  auto other=std::make_unique<ProfileWork>(store,[&](host::Submission,ProfileWork::Admission admit){admissions.push_back(std::move(admit));return true;});
  assert(other->Add(std::string(16,'q'),"Destroyed",done));other.reset();admissions.back()(true,76);assert(results.size()==count);
  std::cout<<"PASS profile work: receipt plus view, suffix, opaque IDs, stale views, wrong tickets, duplicate IDs, unresolved, remount and late callbacks\n";
}
