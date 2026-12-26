#include "client/phi_data_core_command_work.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client::data_core;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
 BrowserStore store;CHECK(store.Bind("account",1));
 auto s=std::make_shared<StoreSnapshot>();s->account="account";s->store="store";s->generation=1;s->sequence=1;s->revision=10;s->available=true;
 s->profiles=std::make_shared<model::ProfilesView>();s->spaces=std::make_shared<model::SpacesView>();s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();s->rules=std::make_shared<model::RulesView>();s->settings=std::make_shared<model::SettingsView>();CHECK(store.Install(s));
 std::vector<host::Submission> sent;std::vector<ProfileWork::Admission> admitted;std::vector<CommandWork::Result> results;
 auto post=[&](host::Submission v,ProfileWork::Admission cb){sent.push_back(std::move(v));admitted.push_back(std::move(cb));return true;};
 auto done=[&](CommandWork::Result r){results.push_back(std::move(r));};
 host::Command command;host::EditSpace edit;edit.space="work";edit.name="New";command.kind=edit;
 CommandWork work(store,post);const std::string a(16,'a'),b(16,'b'),c(16,'c');
 CHECK(!work.Submit("short",command,done));CHECK(work.Submit(a,command,done));CHECK(!work.Submit(a,command,done));
 const auto& execute=std::get<host::ExecuteCommand>(sent.back().work);CHECK(execute.expected_revision==10 && execute.store=="store");
 admitted.back()(true,71);host::Completed receipt;receipt.ticket=999;host::Outcome outcome;outcome.revision=11;outcome.kind.emplace<host::Outcome::kChanged>();receipt.result=outcome;work.Completed(receipt);CHECK(results.empty());
 receipt.ticket=71;work.Completed(receipt);CHECK(results.empty());
 s=std::make_shared<StoreSnapshot>(*s);s->sequence++;s->revision=11;s->stale.Add(host::Family::kSpaces);CHECK(store.Install(s));work.ViewChanged();CHECK(results.empty());CHECK(!work.Submit(b,command,done));
 s=std::make_shared<StoreSnapshot>(*s);s->sequence++;s->stale={};CHECK(store.Install(s));work.ViewChanged();CHECK(results.size()==1 && results.back().status==CommandWork::Status::kCompleted);work.Completed(receipt);CHECK(results.size()==1);
 CHECK(work.Submit(b,command,done));admitted.back()(true,72);receipt.ticket=72;outcome.revision=10;receipt.result=outcome;work.Completed(receipt);CHECK(results.back().status==CommandWork::Status::kUnresolved);
 CHECK(work.Submit(c,command,done));admitted.back()(true,73);receipt.ticket=73;outcome.revision=11;outcome.kind=host::Rejection{};receipt.result=outcome;work.Completed(receipt);CHECK(results.back().status==CommandWork::Status::kRefused);
 CHECK(work.Submit(std::string(16,'d'),command,done));auto late=admitted.back();store.Retire();CHECK(store.Bind("account",2));work.ViewChanged();CHECK(results.back().status==CommandWork::Status::kRetired);auto count=results.size();late(true,74);CHECK(results.size()==count);
 s=std::make_shared<StoreSnapshot>(*s);s->generation=2;s->sequence=1;CHECK(store.Install(s));
 {CommandWork temp(store,post);CHECK(temp.Submit(std::string(16,'z'),command,done));late=admitted.back();temp.Retire();}count=results.size();late(true,75);CHECK(results.size()==count);
 std::puts("PASS revision-bound command outcomes, stale views, duplicate IDs/tickets, refusal, remount and late callbacks");
}
