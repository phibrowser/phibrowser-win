#include "client/phi_space_manager.h"
#include "client/phi_data_core_ui_session.h"
#include "client/phi_account_storage.h"
#include "client/phi_preferences.h"
#include "client/phi_local_store.h"
#include "mock_framework.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client;
#undef CHECK
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
struct Host:PhiSpaceManager::Host {
 data_core::UiSession ui;int side_effects=0;
 data_core::UiSession* CoreSpaces()override{return &ui;}
 void SurfaceSpaceInSlot(SlotId,const std::string&,const std::vector<std::string>*)override{++side_effects;}
 void ForgetSpaceData(const std::string&)override{++side_effects;}
 void RehomeSpaceData(const std::string&,const std::string&)override{++side_effects;}
};
int main(){
 Host host;phi_framework::MockFramework framework;PhiWindowRegistry registry;PhiWindowModel windows;
 int dirty=0;PhiPreferences prefs([&]{++dirty;});store::LocalStore legacy;PhiAccountDefaults defaults;
 PhiSpaceManager manager(registry,windows,prefs,framework,host,legacy,defaults,[&]{++dirty;});
 manager.mutable_model().spaces.front().name="Legacy untouched";
 std::vector<data_core::host::Submission> sent;std::vector<data_core::ProfileWork::Admission> accepted;
 CHECK(host.ui.Bind("synthetic",1,[&](auto s,auto a){sent.push_back(std::move(s));accepted.push_back(std::move(a));return true;}));
 CHECK(manager.Spaces().empty() && manager.Summaries().empty() && manager.DefaultSpaceId().empty());
 manager.Load();manager.Save();CHECK(manager.mutable_model().spaces.front().name=="Legacy untouched");
 auto s=std::make_shared<data_core::StoreSnapshot>();s->account="synthetic";s->store="core";s->generation=1;s->sequence=1;s->revision=4;s->available=true;
 s->profiles=std::make_shared<data_core::model::ProfilesView>();
 data_core::host::SpacesSnapshot wire;wire.default_space="work";
 data_core::host::SpaceRow row;row.id="work";row.name="Core name";row.profile="Default";row.icon_name="phi:phi-icon-view-grid-add";row.color_hex="#ffffff";row.profile_available=true;
 row.appearance.emplace();row.appearance->theme="pure";row.appearance->pure_theme_slider=73;
 row.appearance->palette=data_core::host::ThemePalette{0.2,0.6,1,data_core::host::PaletteHarmony::kSingle,R"({"version":7,"hue":0.2,"saturation":0.6,"brightness":1,"opacity":0.7,"colorSaturation":0.8,"noise":0.3,"harmony":"single"})"};
 wire.spaces.push_back(row);row.id="other";row.name="Other";row.appearance.reset();wire.spaces.push_back(row);
 s->spaces=std::make_shared<data_core::model::SpacesView>(data_core::model::FromSnapshot(wire));
 s->pins=std::make_shared<data_core::model::PinsView>();s->bookmarks=std::make_shared<data_core::model::BookmarksView>();s->rules=std::make_shared<data_core::model::RulesView>();s->settings=std::make_shared<data_core::model::SettingsView>();
 int published=0;host.ui.SetViewChanged([&]{++published;});CHECK(host.ui.Install(s));CHECK(published==1);
 CHECK(manager.Spaces().size()==2 && manager.Summaries().size()==2);CHECK(manager.DefaultSpaceId()=="work");
 const auto* stable=manager.Find("work");CHECK(stable && stable->name=="Core name");CHECK(manager.Find("work")==stable);
 CHECK(manager.SpaceThemeId("work")=="pure" && manager.SpaceSaturation("work")==60);
 CHECK(manager.SpacePalette("work")->noise==0.3 && manager.SpacePalette("work")->opacity==0.7);
 CHECK(manager.RenameSpace("work","After"));CHECK(sent.size()==1 && manager.Find("work")->name=="Core name");
 manager.ReorderSpace("work",9);CHECK(sent.size()==2);
 const auto& order=std::get<data_core::host::ReorderSpaces>(std::get<data_core::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(order.spaces==std::vector<std::string>({"other","work"}));
 manager.SetSpaceIcon("work","phi:phi-icon-view-grid-add");CHECK(sent.size()==3);
 manager.SetSpaceTheme("work","");CHECK(sent.size()==4);
 const auto& theme=std::get<data_core::host::SetSpaceTheme>(std::get<data_core::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(!theme.pinned && !theme.keep_palette);
 manager.SetSpaceSaturation("work",75);CHECK(sent.size()==5);
 const auto& presentation=std::get<data_core::host::SetSpacePresentation>(std::get<data_core::host::ExecuteCommand>(sent.back().work).command->kind);
 const auto& palette=std::get<data_core::host::ThemePalette>(presentation.value);
 CHECK(palette.saturation==0.75 && palette.mac_json && palette.mac_json->find("noise")!=std::string::npos);
 CHECK(manager.SpaceSaturation("work")==60); // No optimistic mutation.
 manager.SetSpaceSaturation("other",-1);CHECK(sent.size()==5); // ABI clear gap, no legacy write.
 manager.SetSpaceSaturation("other",120);CHECK(sent.size()==6);
 CHECK(std::get<data_core::host::SetSpacePresentation::kPureThemeSlider>(std::get<data_core::host::SetSpacePresentation>(std::get<data_core::host::ExecuteCommand>(sent.back().work).command->kind).value)==100);
 CHECK(manager.SyncRows().empty());CHECK(!manager.SyncCreate({}));CHECK(!manager.SyncOrder({"work"}));
 CHECK(!manager.DeleteSpace("work") && !manager.SetSpaceProfile("work","Other"));
 manager.ApplyAccountDefaultSpace("other");manager.Save();manager.Load();
 CHECK(manager.DefaultSpaceId()=="work" && manager.mutable_model().spaces.front().name=="Legacy untouched");
 for(size_t i=0;i<accepted.size();++i)accepted[i](true,i+1);
 auto stale=std::make_shared<data_core::StoreSnapshot>(*s);stale->sequence=2;stale->stale.Add(data_core::host::Family::kSpaces);CHECK(host.ui.Install(stale));
 CHECK(manager.Spaces().size()==2 && manager.Find("work") && manager.DefaultSpaceId()=="work");
 CHECK(!manager.RenameSpace("work","No fallback"));manager.SetSpaceTheme("work","pure");CHECK(sent.size()==6);
 host.ui.Retire();manager.Load();manager.Save();CHECK(manager.Spaces().empty());
 CHECK(manager.mutable_model().spaces.front().name=="Legacy untouched");CHECK(dirty==0 && framework.calls==0 && host.side_effects==0 && !legacy.is_open());
 std::puts("PASS production Space manager: immutable lists/default/presentation, pointer stability, typed rename/order/icon/theme, no optimistic writes, stale/retirement and legacy sync fences");
}
