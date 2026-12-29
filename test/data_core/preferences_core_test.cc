#include "client/phi_preferences.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
using namespace phi_client;
namespace dc=phi_client::data_core;
#undef CHECK
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
struct Observer:PhiPreferences::Observer {int changes=0;void OnPreferencesChanged(PhiPreferences::PreferenceChange)override{++changes;}};
int main(){
 int dirty=0;PhiPreferences prefs([&]{++dirty;});dc::UiSession ui;Observer observer;
 const auto path=std::filesystem::current_path()/"preferences-data";CHECK(std::filesystem::create_directory(path));prefs.Load(path.wstring());
 prefs.SetAlwaysShowFullUrl(false);prefs.Save();const auto legacy=prefs.settings();dirty=0;
 prefs.AddObserver(&observer);prefs.BindCore(&ui);ui.SetViewChanged([&]{prefs.CoreViewChanged();});
 std::vector<dc::host::Submission> sent;std::vector<dc::ProfileWork::Admission> accept;
 CHECK(ui.Bind("synthetic",1,[&](auto s,auto a){sent.push_back(std::move(s));accept.push_back(std::move(a));return true;}));
 prefs.SetAlwaysShowFullUrl(true);CHECK(sent.empty() && dirty==0);
 auto s=std::make_shared<dc::StoreSnapshot>();s->account="synthetic";s->generation=1;s->store="core";s->sequence=1;s->revision=5;s->available=true;
 s->profiles=std::make_shared<dc::model::ProfilesView>();s->spaces=std::make_shared<dc::model::SpacesView>();s->pins=std::make_shared<dc::model::PinsView>();s->bookmarks=std::make_shared<dc::model::BookmarksView>();s->rules=std::make_shared<dc::model::RulesView>();
 using K=dc::host::SettingKey;auto settings=std::make_shared<dc::model::SettingsView>();
 settings->settings={{K::kAlwaysShowUrlPath,true},{K::kOpenNewTabPageOnCmdT,false},{K::kAppearance,int64_t(2)},{K::kLayoutMode,std::string("comfortable")},{K::kAutoPictureInPictureMode,std::string("parked")},{K::kSelectionTint,false},{K::kNewTabsAtTop,true},{K::kAlwaysShowBookmarkBar,true},{K::kShowBookmarkBarOnNewTabPage,false},{K::kSuppressCloseIncognitoSpaceWarning,true},{K::kTheme,std::string("default")}};s->settings=settings;
 CHECK(ui.Install(s));CHECK(prefs.AlwaysShowFullUrl() && prefs.NewTabOpensOmnibox());CHECK(prefs.Appearance()==PhiAppearance::kDark && prefs.LayoutMode()==PhiLayoutMode::kComfortable);CHECK(prefs.AutoPictureInPictureMode()=="parked" && !prefs.SelectionTintEnabled() && prefs.NewTabsAtTop());CHECK(prefs.AlwaysShowBookmarkBar() && !prefs.BookmarkBarOnNewTab() && prefs.SuppressCloseIncognitoSpaceWarning());CHECK(prefs.ThemeId()=="pure" && observer.changes>0 && dirty==0);
 prefs.SetAlwaysShowFullUrl(false);prefs.SetNewTabBehavior(model::NewTabBehavior::kNewTabPage);prefs.SetAppearance(PhiAppearance::kLight);prefs.RequestLayoutMode(PhiLayoutMode::kBalanced);prefs.SetAutoPictureInPictureMode("normal");prefs.SetSelectionTintEnabled(true);prefs.SetNewTabsAtTop(false);prefs.SetAlwaysShowBookmarkBar(false);prefs.SetBookmarkBarOnNewTab(true);prefs.SetSuppressCloseIncognitoSpaceWarning(false);prefs.SetThemeId("pure");CHECK(sent.size()==11 && dirty==0);
 CHECK(prefs.AlwaysShowFullUrl() && prefs.Appearance()==PhiAppearance::kDark); // No optimistic state.
 CHECK(std::get<dc::host::EditSetting>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind).value==decltype(dc::host::EditSetting::value)(std::string("default")));
 prefs.SetAutoPictureInPictureMode("invalid");prefs.SetAppearance(static_cast<PhiAppearance>(9));CHECK(sent.size()==11);
 dc::host::EditSetting special;special.key=K::kPinScope;special.value=std::string("space");CHECK(!ui.EditSetting("special",special,[](auto){}));
 // Unknown peer values retain the last accepted display without rewriting.
 auto next=std::make_shared<dc::StoreSnapshot>(*s);next->sequence=2;next->revision=6;auto unknown=std::make_shared<dc::model::SettingsView>();unknown->settings={{K::kAppearance,std::monostate{}},{K::kTheme,std::string("future")},{K::kLayoutMode,std::string("future")}};next->settings=unknown;CHECK(ui.Install(next));CHECK(prefs.Appearance()==PhiAppearance::kDark && prefs.LayoutMode()==PhiLayoutMode::kComfortable && prefs.ThemeId()=="pure");
 // Local-only values remain local and do not pick up any core values.
 prefs.SetShowTabPreviews(!legacy.show_tab_previews);CHECK(dirty==1);CHECK(prefs.settings().show_tab_previews!=legacy.show_tab_previews);
 prefs.Save();PhiPreferences disk([]{});disk.Load(path.wstring());CHECK(disk.AlwaysShowFullUrl()==legacy.always_show_full_url && disk.Appearance()==static_cast<PhiAppearance>(legacy.appearance) && disk.ShowTabPreviews()!=legacy.show_tab_previews);
 auto stale=std::make_shared<dc::StoreSnapshot>(*next);stale->sequence=3;stale->stale.Add(dc::host::Family::kSettings);CHECK(ui.Install(stale));prefs.SetAlwaysShowFullUrl(false);CHECK(sent.size()==11 && prefs.AlwaysShowFullUrl());
 for(size_t i=0;i<accept.size();++i)accept[i](true,i+1);
 ui.Retire();prefs.SetAlwaysShowFullUrl(false);CHECK(sent.size()==11 && dirty==1);
 // Explicit unbind in the test exposes the untouched legacy model. Production
 // retirement keeps the route fenced until a new validated account bind.
 prefs.BindCore(nullptr);CHECK(prefs.AlwaysShowFullUrl()==legacy.always_show_full_url && prefs.Appearance()==static_cast<PhiAppearance>(legacy.appearance));
 prefs.BindCore(&ui);CHECK(ui.Bind("other",2,[&](auto,auto){return true;}));s->account="other";s->generation=2;s->sequence=1;s->settings=unknown;CHECK(ui.Install(s));CHECK(prefs.Appearance()==PhiAppearance::kSystem && prefs.LayoutMode()==model::PhiSettings{}.layout_mode);
 prefs.RemoveObserver(&observer);ui.SetViewChanged({});
 std::puts("PASS production preferences: 11 core settings, typed validation, publication-only display, local-store separation, unknown values, stale/retired fencing and account reset");
}
