#include "client/phi_url_router.h"
#include "client/phi_data_core_ui_session.h"
#include "mock_framework.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client;
#undef CHECK
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
struct Framework:phi_framework::MockFramework {
 std::string routing;
 void SetSpaceRoutingTable(const char* value)override{routing=value;++calls;}
};
struct Host:PhiUrlRouter::Host {
 data_core::UiSession ui;int side_effects=0;
 data_core::UiSession* CoreRules()override{return &ui;}
 void RequestSpaceBrowser(const std::string&,PendingCreation)override{++side_effects;}
 std::string ResolveIncognitoRouteSpace()override{++side_effects;return {};}
 void SchedulePushRoutingTable()override{++side_effects;}
 void SchedulePushSpaceMenu()override{++side_effects;}
 void PostAskSpace()override{++side_effects;}
};
int main(){
 Host host;Framework framework;PhiWindowRegistry registry;model::PhiSpacesModel legacy;
 legacy.url_rules.push_back({"default-space","legacy.invalid","",false,"legacy"});int dirty=0;
 PhiUrlRouter router(legacy,registry,framework,host,[&]{++dirty;});
 data_core::host::Submission sent;data_core::ProfileWork::Admission admit;int submitted=0;
 CHECK(host.ui.Bind("synthetic",1,[&](auto s,auto a){sent=std::move(s);admit=std::move(a);++submitted;return true;}));
 CHECK(router.rules().empty() && router.RulesVersion().empty());
 auto s=std::make_shared<data_core::StoreSnapshot>();s->account="synthetic";s->store="core";s->generation=1;s->sequence=1;s->revision=4;s->available=true;
 s->profiles=std::make_shared<data_core::model::ProfilesView>();auto spaces=std::make_shared<data_core::model::SpacesView>();spaces->default_space="work";spaces->spaces.push_back({"work","Default","Work","#ffffff","icon",true,"pure"});spaces->spaces.push_back({"missing","Gone","Missing","#ffffff","icon",false,""});s->spaces=spaces;
 auto rules=std::make_shared<data_core::model::RulesView>();using Target=data_core::model::RuleView::Target;
 rules->rules.push_back({"role","role.invalid",std::nullopt,Target::kDefaultSpace,"",false,0});
 rules->rules.push_back({"root","root.invalid","/",Target::kSpace,"work",true,0});
 rules->rules.push_back({"unavailable","unavailable.invalid",std::nullopt,Target::kSpace,"missing",false,0});
 s->rules=rules;s->pins=std::make_shared<data_core::model::PinsView>();s->bookmarks=std::make_shared<data_core::model::BookmarksView>();s->settings=std::make_shared<data_core::model::SettingsView>();CHECK(host.ui.Install(s));
 const auto version=router.RulesVersion();CHECK(router.rules().size()==3 && router.rules().front().space_id=="work");
 CHECK(router.RulesWithIds().front().id=="role");size_t index=99;CHECK(router.ResolveRuleIndex("root",&index) && index==1);CHECK(!router.ResolveRuleIndex("g1-0",&index));
 router.PushRoutingTableNow();CHECK(framework.routing.find("role.invalid")!=std::string::npos && framework.routing.find("\"spaceId\":\"work\"")!=std::string::npos);
 CHECK(framework.routing.find("\"pathPrefix\":\"/\"")!=std::string::npos && framework.routing.find("unavailable.invalid")==std::string::npos);
 auto draft=router.rules();draft.pop_back();draft[0].host="edited.invalid";
 int replies=0;bool saved=false;
 auto finish=[&](bool ok){++replies;saved=ok;};
 CHECK(!router.ReplaceRulesWithReply(draft,"stale",finish));CHECK(!submitted && !replies);
 auto duplicate=draft;duplicate.push_back(draft.front());CHECK(!router.ReplaceRulesWithReply(duplicate,version,finish));
 CHECK(router.ReplaceRulesWithReply(draft,version,finish));CHECK(submitted==1 && !replies && router.rules()[0].host=="role.invalid");
 const auto& execute=std::get<data_core::host::ExecuteCommand>(sent.work);CHECK(execute.expected_revision==4);
 const auto& edits=std::get<data_core::host::EditRules>(execute.command->kind);
 CHECK(edits.edits.size()==2 && edits.deletes==std::vector<std::string>{"unavailable"});
 CHECK(edits.edits[0].id=="role" && edits.edits[0].target->kind.index()==data_core::host::RuleTarget::kDefaultSpace);
 CHECK(!edits.edits[0].content->path_prefix && edits.edits[1].content->path_prefix=="/");
 admit(true,1);data_core::host::Outcome outcome;outcome.revision=5;outcome.kind.emplace<data_core::host::Outcome::kChanged>();data_core::host::Completed completion;completion.ticket=1;completion.result=outcome;host.ui.Completed("synthetic",1,"core",completion);CHECK(!replies);
 auto changed=std::make_shared<data_core::StoreSnapshot>(*s);changed->sequence=2;changed->revision=5;
 auto fresh=std::make_shared<data_core::model::RulesView>(*rules);fresh->rules.pop_back();fresh->rules.front().host="edited.invalid";changed->rules=fresh;CHECK(host.ui.Install(changed));CHECK(replies==1 && saved);
 CHECK(!router.ReplaceRulesWithReply(draft,version,finish));
 CHECK(router.ReplaceRulesWithReply(draft,router.RulesVersion(),finish));admit(true,2);
 host.ui.Retire();CHECK(replies==2 && !saved);CHECK(router.rules().empty());router.PushRoutingTableNow();CHECK(framework.routing.find("edited.invalid")==std::string::npos);
 router.AddRule("work","no.invalid","",false);router.RemoveRule(0);router.ReplaceRules(draft);router.DropRulesForSpace("work");
 CHECK(legacy.url_rules.size()==1 && legacy.url_rules.front().host=="legacy.invalid" && dirty==0 && host.side_effects==0);
 std::puts("PASS production URL router: core rules/navigation table, stable IDs/default role, exact-root path, revision-checked editor save, receipt/view completion, conflict retention, unavailable targets and retirement");
}
