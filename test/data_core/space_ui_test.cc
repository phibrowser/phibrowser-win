#include "client/phi_data_core_ui_session.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
int main(){
 UiSession ui;ProfileWork::Admission accept;host::Submission sent;int calls=0,replies=0;
 assert(ui.Bind("synthetic",1,[&](host::Submission s,ProfileWork::Admission a){sent=std::move(s);accept=std::move(a);++calls;return true;}));
 assert(!ui.Spaces());
 auto s=std::make_shared<StoreSnapshot>();s->account="synthetic";s->store="store";s->generation=1;s->sequence=1;s->revision=4;s->available=true;
 s->profiles=std::make_shared<model::ProfilesView>();auto spaces=std::make_shared<model::SpacesView>();spaces->default_space="work";spaces->spaces.push_back({"work","Default","Before","#ffffff","icon",true,"pure"});spaces->spaces.push_back({"missing","Gone","Unavailable","#ffffff","icon",false,""});s->spaces=spaces;
 s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();s->rules=std::make_shared<model::RulesView>();s->settings=std::make_shared<model::SettingsView>();assert(ui.Install(s));assert(ui.Spaces()->default_space=="work");
 auto done=[&](auto r){assert(r.status==CommandWork::Status::kCompleted);++replies;};
 assert(!ui.RenameSpace(std::string(16,'m'),"missing","After",done));assert(!ui.RenameSpace(std::string(16,'e'),"work","",done));assert(!calls);
 assert(ui.RenameSpace(std::string(16,'a'),"work","After",done));assert(calls==1);const auto& execute=std::get<host::ExecuteCommand>(sent.work);assert(execute.expected_revision==4);assert(std::get<host::EditSpace>(execute.command->kind).space=="work");assert(ui.Spaces()->spaces.front().name=="Before");
 accept(true,77);host::Outcome outcome;outcome.revision=5;outcome.kind.emplace<host::Outcome::kChanged>();host::Completed c;c.ticket=77;c.result=outcome;ui.Completed("synthetic",1,"store",c);assert(!replies);
 auto next=std::make_shared<StoreSnapshot>(*s);next->sequence=2;next->revision=5;next->stale.Add(host::Family::kSpaces);assert(ui.Install(next));assert(!ui.Spaces() && !replies);
 auto refreshed=std::make_shared<model::SpacesView>(*spaces);refreshed->spaces.front().name="After";next=std::make_shared<StoreSnapshot>(*next);next->sequence=3;next->stale={};next->spaces=refreshed;assert(ui.Install(next));assert(replies==1 && ui.Spaces()->spaces.front().name=="After");
 ui.Retire();assert(!ui.Spaces());assert(!ui.RenameSpace(std::string(16,'z'),"work","Late",done));assert(calls==1);
 std::puts("PASS Space UI: immutable reads/default role, unavailable-profile refusal, revision-bound rename, deferred receipt/view and retirement");
}
