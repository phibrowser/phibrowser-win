#include "client/phi_data_core_ui_session.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
int main(){
 UiSession ui;host::Submission sent;ProfileWork::Admission accept;int calls=0,done=0;
 assert(ui.Bind("synthetic",1,[&](host::Submission s,ProfileWork::Admission a){sent=std::move(s);accept=std::move(a);++calls;return true;}));
 auto s=std::make_shared<StoreSnapshot>();s->account="synthetic";s->store="store";s->generation=1;s->sequence=1;s->revision=3;s->available=true;
 s->profiles=std::make_shared<model::ProfilesView>();s->spaces=std::make_shared<model::SpacesView>();s->pins=std::make_shared<model::PinsView>();s->bookmarks=std::make_shared<model::BookmarksView>();s->settings=std::make_shared<model::SettingsView>();
 auto rules=std::make_shared<model::RulesView>();rules->rules.push_back({"stable-id","example.test",std::nullopt,model::RuleView::Target::kDefaultSpace,"",true,0});s->rules=rules;assert(ui.Install(s));assert(ui.Rules()->rules.front().id=="stable-id");
 auto callback=[&](auto r){assert(r.status==CommandWork::Status::kCompleted);++done;};
 host::EditRules edits;edits.deletes={"unknown"};assert(!ui.EditRules(std::string(16,'x'),edits,callback));assert(calls==0);
 edits={};host::RuleEdit edit;edit.id="stable-id";edit.content=host::RuleContent{"new.test",std::string("/"),false};edits.edits.push_back(edit);
 assert(ui.EditRules(std::string(16,'a'),edits,callback));assert(ui.Rules()->rules.front().host=="example.test");
 const auto& execute=std::get<host::ExecuteCommand>(sent.work);assert(execute.expected_revision==3);
 const auto& command=std::get<host::EditRules>(execute.command->kind);assert(command.edits.front().id=="stable-id" && !command.edits.front().target);assert(command.edits.front().content->path_prefix==std::optional<std::string>("/"));
 accept(true,17);host::Completed receipt;receipt.ticket=17;host::Outcome outcome;outcome.revision=4;outcome.kind.emplace<host::Outcome::kChanged>();receipt.result=outcome;ui.Completed("synthetic",1,"store",receipt);assert(!done);
 auto next=std::make_shared<StoreSnapshot>(*s);next->sequence=2;next->revision=4;next->stale.Add(host::Family::kRules);assert(ui.Install(next));assert(!ui.Rules());
 next=std::make_shared<StoreSnapshot>(*next);next->sequence=3;next->stale={};auto updated=std::make_shared<model::RulesView>(*rules);updated->rules.front().host="new.test";next->rules=updated;assert(ui.Install(next));assert(done==1);
 next=std::make_shared<StoreSnapshot>(*next);next->sequence=4;auto dropped=std::make_shared<model::RulesView>(*updated);dropped->dropped=1;next->rules=dropped;assert(ui.Install(next));assert(!ui.Rules());assert(!ui.EditRules(std::string(16,'b'),edits,callback));
 ui.Retire();assert(!ui.Rules());assert(!ui.EditRules(std::string(16,'z'),edits,callback));
 std::puts("PASS rule adapter: stable IDs, omitted target preserved, exact path prefix, unknown/dropped row refusal, receipt/revision/stale/retirement gates");
}
