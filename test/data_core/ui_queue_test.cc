#include "client/phi_data_core_ui_session.h"
#include <cassert>
#include <deque>
#include <cstdio>
using namespace phi_client::data_core;
int main(){
 std::deque<std::function<void()>> queue;
 auto dispatch=[&](std::function<void()> f){queue.push_back(std::move(f));};
 auto drain=[&]{while(!queue.empty()){auto f=std::move(queue.front());queue.pop_front();f();}};
 ProfileWork::Admission accept;
 auto worker=[&](host::Submission,ProfileWork::Admission a){accept=std::move(a);return true;};
 auto ui=std::make_unique<UiSession>();auto callbacks=ui->BindQueued("synthetic",1,worker,dispatch);assert(callbacks);
 auto s=std::make_shared<StoreSnapshot>();s->account="synthetic";s->store="store";s->generation=1;s->sequence=1;s->available=true;
 s->profiles=std::make_shared<model::ProfilesView>();s->spaces=std::make_shared<model::SpacesView>();s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();s->rules=std::make_shared<model::RulesView>();s->settings=std::make_shared<model::SettingsView>();
 callbacks->view(s);assert(ui->store().route()==BrowserStore::Route::kWaiting);drain();assert(ui->profiles());
 int applied=0,retired=0;
 assert(ui->profiles()->Add(std::string(16,'a'),"Added",[&](auto r){assert(r.status==ProfileWork::Status::kApplied);++applied;}));
 accept(true,17);host::Completed c;c.ticket=17;c.result=host::ProfileAddition{host::ProfileAdditionOutcome::kAdded,"new","Added"};host::Event e;e.kind=c;callbacks->event(e);
 auto next=std::make_shared<StoreSnapshot>(*s);next->sequence=2;auto profiles=std::make_shared<model::ProfilesView>();profiles->profiles.push_back({"new","Added",true,false});next->profiles=profiles;callbacks->view(next);
 assert(!applied);drain();assert(applied==1);
 assert(ui->profiles()->Add(std::string(16,'b'),"Later",[&](auto r){assert(r.status==ProfileWork::Status::kRetired);++retired;}));
 accept(true,18);c.ticket=18;c.result=host::ProfileAddition{host::ProfileAdditionOutcome::kAdded,"later","Later"};e.kind=c;callbacks->event(e);
 auto old_view=std::make_shared<StoreSnapshot>(*s);old_view->sequence=3;auto old_profiles=std::make_shared<model::ProfilesView>();old_profiles->profiles.push_back({"later","Later",true,false});old_view->profiles=old_profiles;callbacks->view(old_view);
 auto old_queue=std::move(queue);queue.clear();
 ui->Retire();assert(retired==1);assert(!ui->BindQueued("synthetic",1,worker,dispatch));
 auto rebound=ui->BindQueued("synthetic",2,worker,dispatch);assert(rebound);
 auto fresh=std::make_shared<StoreSnapshot>(*s);fresh->generation=2;rebound->view(fresh);drain();assert(ui->profiles());int new_applied=0,new_retired=0;
 assert(ui->profiles()->Add(std::string(16,'c'),"Later",[&](auto r){if(r.status==ProfileWork::Status::kApplied)++new_applied;else if(r.status==ProfileWork::Status::kRetired)++new_retired;else assert(false);}));accept(true,18);drain();
 queue=std::move(old_queue);drain();assert(ui->store().snapshot()->sequence==1 && new_applied==0 && new_retired==0);
 ui->Retire();assert(new_retired==1);
 callbacks->view(s);callbacks->event(e);ui->Retire();ui.reset();drain();assert(applied==1 && retired==1);
 std::puts("PASS queued host/UI bridge: FIFO admission, reused-generation refusal, rebind isolation and destroyed owner rejection");
}
