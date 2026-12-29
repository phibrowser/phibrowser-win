#include "client/phi_data_core_ui_session.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
std::shared_ptr<StoreSnapshot> Snapshot(uint64_t generation,uint64_t sequence){
 auto s=std::make_shared<StoreSnapshot>();s->account="synthetic";s->store="store";s->generation=generation;s->sequence=sequence;s->revision=1;s->available=true;
 s->profiles=std::make_shared<model::ProfilesView>();s->spaces=std::make_shared<model::SpacesView>();s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();s->rules=std::make_shared<model::RulesView>();s->settings=std::make_shared<model::SettingsView>();return s;
}
int main(){
 std::vector<ProfileWork::Admission> admissions;
 auto post=[&](host::Submission,ProfileWork::Admission a){admissions.push_back(std::move(a));return true;};
 UiSession ui;assert(ui.Bind("synthetic",1,post));assert(!ui.profiles());auto s=Snapshot(1,1);assert(ui.Install(s));assert(ui.profiles() && ui.commands());
 int replies=0;assert(ui.profiles()->Add(std::string(16,'a'),"New",[&](auto r){assert(r.status==ProfileWork::Status::kApplied);++replies;}));admissions.back()(true,1);
 host::Completed done;done.ticket=1;done.result=host::ProfileAddition{host::ProfileAdditionOutcome::kAdded,"new","New"};
 ui.Completed("other",1,"store",done);ui.Completed("synthetic",2,"store",done);ui.Completed("synthetic",1,"other",done);
 auto profiles=std::make_shared<model::ProfilesView>();profiles->profiles.push_back({"new","New",true,false});s=Snapshot(1,2);s->profiles=profiles;assert(ui.Install(s));assert(replies==0);
 ui.Completed("synthetic",1,"store",done);assert(replies==1);
 host::Command command;host::EditSpace edit;edit.space="work";edit.name="New";command.kind=edit;
 assert(ui.commands()->Submit(std::string(16,'b'),command,[&](auto r){assert(r.status==CommandWork::Status::kRetired);++replies;}));auto late=admissions.back();
 ui.Retire();assert(replies==2 && !ui.profiles() && !ui.commands());assert(ui.store().route()==BrowserStore::Route::kUnavailable);late(true,2);assert(replies==2);
 assert(ui.Bind("synthetic",2,post));s=Snapshot(2,1);assert(ui.Install(s));ui.Completed("synthetic",1,"store",done);assert(replies==2);
 // Receipt callback remounts while the old event is being delivered. Even a
 // reused ticket in the new mount must not see the remainder of the old event.
 profiles=std::make_shared<model::ProfilesView>();profiles->profiles.push_back({"new","New",true,false});s=Snapshot(2,2);s->profiles=profiles;assert(ui.Install(s));
 int new_replies=0;
 assert(ui.profiles()->Add(std::string(16,'c'),"New",[&](auto r){assert(r.status==ProfileWork::Status::kApplied);ui.Retire();assert(ui.Bind("synthetic",3,post));assert(ui.Install(Snapshot(3,1)));assert(ui.commands()->Submit(std::string(16,'d'),command,[&](auto r){assert(r.status==CommandWork::Status::kRetired);++new_replies;}));admissions.back()(true,1);}));admissions.back()(true,1);
 ui.Completed("synthetic",2,"store",done);assert(new_replies==0);ui.Retire();assert(new_replies==1);
 std::puts("PASS UI session: account/generation/store-bound publication, automatic profile receipt delivery, retirement, late callbacks and reentrant remount");
}
