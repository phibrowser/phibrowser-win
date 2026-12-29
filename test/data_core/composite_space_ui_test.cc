#include "client/phi_data_core_ui_session.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
int main(){
 UiSession ui;ProfileWork::Admission accept;host::Submission sent;int calls=0,replies=0;
 std::function<void()> timer;unsigned delay=0;
 ui.SetRetryScheduler([&](unsigned ms,std::function<void()> task){assert(!timer);delay=ms;timer=std::move(task);return true;});
 auto tick=[&]{assert(timer);auto task=std::move(timer);task();};
 assert(ui.Bind("synthetic",1,[&](host::Submission s,ProfileWork::Admission a){sent=std::move(s);accept=std::move(a);++calls;return true;}));
 auto s=std::make_shared<StoreSnapshot>();s->account="synthetic";s->store="store";s->generation=1;s->sequence=1;s->revision=4;s->available=true;
 auto profiles=std::make_shared<model::ProfilesView>();model::ProfileView profile;profile.id="Default";profile.available=true;profiles->profiles.push_back(profile);s->profiles=profiles;
 auto spaces=std::make_shared<model::SpacesView>();spaces->spaces.push_back({"work","Default","Before","#ffffff","icon",true,"pure"});s->spaces=spaces;
 s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();s->rules=std::make_shared<model::RulesView>();s->settings=std::make_shared<model::SettingsView>();assert(ui.Install(s));
 UiSession::SpacePlan plan;host::CreateSpace create;create.profile="Default";create.name="Composite";create.root_title="Bookmarks";create.after="work";plan.create=create;host::SetSpaceTheme theme;theme.pinned=host::PinnedTheme{"pure","#112233"};plan.theme=theme;
 UiSession::SpaceResult result;
 auto done=[&](auto r){result=std::move(r);++replies;};
 auto invalid=plan;invalid.create->profile="Gone";assert(!ui.ApplySpacePlan(std::string(16,'a'),invalid,done));assert(calls==0);
 assert(ui.ApplySpacePlan(std::string(16,'b'),plan,done));assert(calls==1);auto first=std::get<host::ExecuteCommand>(sent.work);assert(first.expected_revision==4);accept(true,10);
 host::Outcome outcome;outcome.revision=5;outcome.kind=host::SpaceCreated{"new-space","new-root"};host::Completed c;c.ticket=10;c.result=outcome;ui.Completed("synthetic",1,"store",c);assert(calls==1 && replies==0);
 auto next=std::make_shared<StoreSnapshot>(*s);next->sequence=2;next->revision=5;auto newspaces=std::make_shared<model::SpacesView>(*spaces);newspaces->spaces.push_back({"new-space","Default","Composite","","",true,""});next->spaces=newspaces;assert(ui.Install(next));assert(calls==2 && replies==0);
 auto second=std::get<host::ExecuteCommand>(sent.work);assert(second.expected_revision==5 && first.operation!=second.operation);assert(std::get<host::SetSpaceTheme>(second.command->kind).space=="new-space");
 // Explicit stale rejection waits for a fresh view, then retries only this
 // step with a new receipt identity. An intervening target edit stops it.
 accept(true,11);outcome.revision=6;outcome.kind=host::Rejection{host::RejectionCode::kStaleRevision};c.ticket=11;c.result=outcome;ui.Completed("synthetic",1,"store",c);assert(replies==0 && calls==2);
 next=std::make_shared<StoreSnapshot>(*next);next->sequence=3;next->revision=6;assert(ui.Install(next));assert(calls==2 && replies==0 && delay==250);tick();assert(calls==3);
 auto retry=std::get<host::ExecuteCommand>(sent.work);assert(retry.operation!=second.operation && retry.expected_revision==6);accept(true,13);
 outcome.revision=7;c.ticket=13;c.result=outcome;ui.Completed("synthetic",1,"store",c);assert(replies==0 && calls==3);
 next=std::make_shared<StoreSnapshot>(*next);next->sequence=4;next->revision=7;newspaces=std::make_shared<model::SpacesView>(*newspaces);newspaces->spaces.back().name="Another writer";next->spaces=newspaces;assert(ui.Install(next));
 assert(calls==3 && replies==0 && delay==500);tick();
 assert(replies==1 && !result.ok && result.space=="new-space" && result.completed==1 && result.total==2 && result.error=="core_write_conflict");assert(calls==3);
 // Retirement must not continue an admitted chain in another account.
 plan.create.reset();host::EditSpace edit;edit.space="work";edit.name="Changed";plan.edit=edit;plan.theme->space="work";
 assert(ui.ApplySpacePlan(std::string(16,'c'),plan,done));accept(true,12);ui.Retire();assert(replies==2 && !result.ok && result.completed==0 && result.error=="core_account_retired" && calls==4);
 // A delayed retry must be canceled once, even if its timer fires after a
 // new binding. Repeated unrelated revisions have a finite retry budget.
 assert(ui.Bind("synthetic",2,[&](host::Submission value,ProfileWork::Admission a){sent=std::move(value);accept=std::move(a);++calls;return true;}));
 next=std::make_shared<StoreSnapshot>(*next);next->generation=2;next->sequence=1;assert(ui.Install(next));
 assert(ui.ApplySpacePlan(std::string(16,'d'),plan,done));accept(true,20);
 outcome.revision=8;c.ticket=20;c.result=outcome;ui.Completed("synthetic",2,"store",c);assert(timer && replies==2);
 ui.Retire();assert(replies==3 && result.error=="core_account_retired");int before=calls;tick();assert(calls==before && replies==3);
 assert(ui.Bind("synthetic",3,[&](host::Submission value,ProfileWork::Admission a){sent=std::move(value);accept=std::move(a);++calls;return true;}));
 next=std::make_shared<StoreSnapshot>(*next);next->generation=3;next->sequence=1;assert(ui.Install(next));
 assert(ui.ApplySpacePlan(std::string(16,'e'),plan,done));std::vector<std::string> operations;
 for(int n=0;n<7;++n){
   operations.push_back(std::get<host::ExecuteCommand>(sent.work).operation);
   for(size_t i=0;i+1<operations.size();++i)assert(operations[i]!=operations.back());
   accept(true,30+n);outcome.revision=8+n;c.ticket=30+n;c.result=outcome;ui.Completed("synthetic",3,"store",c);
   if(n<6){assert(timer && delay==(250u<<std::min(n,3)));before=calls;
     // Timer alone cannot bypass the required snapshot revision.
     tick();assert(calls==before);
     next=std::make_shared<StoreSnapshot>(*next);++next->sequence;next->revision=8+n;assert(ui.Install(next));assert(calls==before+1);
   }
 }
 assert(!timer && replies==4 && result.error=="core_write_conflict" && result.completed==0);ui.Retire();
 // Pin creation and placement share one receipt and the current scope fence.
 assert(ui.Bind("synthetic",4,[&](host::Submission value,ProfileWork::Admission a){sent=std::move(value);accept=std::move(a);++calls;return true;}));
 next=std::make_shared<StoreSnapshot>(*next);next->generation=4;next->sequence=1;
 auto pins=std::make_shared<model::PinsView>();pins->scope=host::PinScope::kProfile;pins->scope_generation=8;next->pins=pins;assert(ui.Install(next));
 int pin_replies=0;auto pin_done=[&](CommandWork::Result r){assert(r.status==CommandWork::Status::kCompleted);++pin_replies;};
 assert(!ui.CreatePin(std::string(16,'p'),"Missing","work","Pin","https://example.invalid",0,pin_done));
 assert(!ui.CreatePin(std::string(16,'p'),"Default","work","Pin","https://example.invalid",-1,pin_done));
 assert(ui.CreatePin(std::string(16,'p'),"Default","work","Pin","https://example.invalid",0,pin_done));
 auto pin_work=std::get<host::ExecuteCommand>(sent.work);auto pin=std::get<host::CreatePins>(pin_work.command->kind);
 assert(pin.scope_generation==8 && pin.index==0 && pin.entries.size()==1 && model::OwnerOf(*pin.owner)==model::OwnerKey::Profile("Default"));
 accept(true,50);outcome.revision=15;outcome.kind.emplace<host::Outcome::kCreated>().ids={"pin"};c.ticket=50;c.result=outcome;ui.Completed("synthetic",4,"store",c);assert(pin_replies==0);
 next=std::make_shared<StoreSnapshot>(*next);++next->sequence;next->revision=15;assert(ui.Install(next));assert(pin_replies==1);
 pins=std::make_shared<model::PinsView>(*pins);pins->pending.emplace();next=std::make_shared<StoreSnapshot>(*next);++next->sequence;next->pins=pins;assert(ui.Install(next));
 assert(!ui.CreatePin(std::string(16,'q'),"Default","work","Pin","https://example.invalid",0,pin_done));ui.Retire();
 std::puts("PASS composite Space UI: durable creation, delayed fresh-view retries, unique operations, bounded contention, concurrent target conflict, account retirement and no unknown-outcome replay");
 std::puts("PASS Pin creation: one scope-fenced command with placement, missing owner/pending scope refusal, durable receipt plus fresh view");
}
