#include "client/phi_data_core_tab_reader.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client;
namespace dc=phi_client::data_core;
#undef CHECK
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
 int local_commits=0;
 store::LocalStore legacy;PhiTabStore tabs(legacy);dc::UiSession ui;dc::TabReader reader(ui);tabs.BindReader(&reader);ui.SetLocalCommitted([&]{++local_commits;});
 std::vector<dc::host::Submission> sent;std::vector<dc::ProfileWork::Admission> accepted;
 CHECK(!reader.Routed());CHECK(ui.Bind("synthetic",1,[&](auto s,auto a){sent.push_back(std::move(s));accepted.push_back(std::move(a));return true;}));CHECK(reader.Routed() && tabs.PinnedFor("Default","work").empty());
 auto s=std::make_shared<dc::StoreSnapshot>();s->account="synthetic";s->generation=1;s->store="core";s->sequence=1;s->revision=5;s->available=true;
 auto profiles=std::make_shared<dc::model::ProfilesView>();profiles->profiles={{"Default",{},true,false},{"Profile 1",{},true,false},{"Unavailable",{},false,false}};s->profiles=profiles;
 auto spaces=std::make_shared<dc::model::SpacesView>();spaces->default_space="work";spaces->spaces={{"work","Default","Work","","",true},{"other","Profile 1","Other","","",true}};s->spaces=spaces;
 const auto owner=dc::model::OwnerKey::Space("Default","work");
 dc::host::PinsSnapshot pins;pins.scope=dc::host::PinScope::kSpace;pins.scope_generation=2;
 for(const auto& id:{"a","b","c"}){dc::host::PinRow pin;pin.id=id;pin.title=std::string("Pin ")+id;pin.url=std::string("https://example.test/")+id;pin.owner=dc::model::PinOwnerOf(owner);pin.panes={"c","a","b"};pin.layout="grid";pins.pins.push_back(pin);}
 s->pins=std::make_shared<dc::model::PinsView>(dc::model::FromSnapshot(pins));
 dc::host::BookmarksSnapshot wire;dc::host::BookmarkRow root;root.id="root";root.owner=dc::model::SpaceOwnerFor(owner);root.folder=true;root.title="Root";wire.bookmarks.push_back(root);
 auto folder=root;folder.id="folder";folder.parent="root";folder.title="Folder";folder.icon="star";wire.bookmarks.push_back(folder);
 auto leaf=folder;leaf.id="leaf";leaf.parent="folder";leaf.folder=false;leaf.title="Fetched";leaf.override_title="My title";leaf.url="https://example.test/one";leaf.secondary_url="https://example.test/two";leaf.secondary_title="Two";leaf.extra_panes={{"https://example.test/three",std::string("Three")}};wire.bookmarks.push_back(leaf);
 auto historical=root;historical.id="historical-root";historical.owner=dc::model::SpaceOwnerFor(dc::model::OwnerKey::DefaultSpace("Profile 1"));wire.bookmarks.push_back(historical);
 historical.id="historical-leaf";historical.parent="historical-root";historical.folder=false;historical.url="https://example.test/historical";wire.bookmarks.push_back(historical);
 s->bookmarks=std::make_shared<dc::model::BookmarksView>(dc::model::FromSnapshot(wire));s->rules=std::make_shared<dc::model::RulesView>();s->settings=std::make_shared<dc::model::SettingsView>();CHECK(ui.Install(s));CHECK(s->bookmarks->trees.at(owner).nodes.back().override_title=="My title");
 const auto cells=tabs.PinnedFor("Default","work");CHECK(cells.size()==1 && cells[0].guid=="c" && cells[0].partner_guid=="a" && cells[0].more.size()==1 && cells[0].more[0].title=="Pin b");CHECK(tabs.Find("b")->guid=="c");CHECK(tabs.PinnedFor("Profile 1","work").empty());
 CHECK(tabs.BookmarksFor("Default","work","").size()==1);CHECK(tabs.BookmarkTree("Default","work").size()==2);CHECK(!tabs.Contains("root"));const auto row=tabs.Find("leaf");CHECK(row && row->title=="Fetched" && row->more.size()==1 && row->parent_guid=="folder");CHECK(tabs.Find("folder")->icon=="star");CHECK(tabs.BookmarkTree("Profile 1",store::kDefaultSpaceId).size()==1);CHECK(tabs.BookmarkTree("Unavailable",store::kDefaultSpaceId).empty());
 // The shared synchronous writer never touches legacy storage once routed.
 CHECK(!tabs.SetPinScope(PhiPinScope::kApp) && !tabs.Remove("leaf") && !tabs.RenameRow("leaf","wrong") && !tabs.Move("leaf","",0) && !tabs.Reorder("leaf",0));CHECK(tabs.AddPinned("Default","work","wrong","https://example.test/","",0,0).empty());CHECK(!tabs.SetRowUrl("leaf","https://example.test/wrong") && !tabs.SetRowIcon("folder","wrong") && !tabs.SetRowLayout("c","wrong") && !tabs.RemoveForSpace("work") && !tabs.RehomeSpace("work","Profile 1"));
 dc::UiSession::TabEdit edit;edit.title="Core changed";edit.url="https://example.test/changed";int completions=0;
 CHECK(ui.EditTab(std::string(16,'e'),"leaf",edit,[&](auto r){CHECK(r.status==dc::CommandWork::Status::kCompleted);++completions;}));
 const auto& command=std::get<dc::host::EditBookmark>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);CHECK(command.id=="leaf" && command.owner==dc::model::SpaceOwnerFor(owner) && command.title==edit.title && command.url);
 CHECK(tabs.Find("leaf")->title=="Fetched");
 CHECK(ui.EditTab(std::string(16,'p'),"c",edit,[](auto){}));const auto& pin=std::get<dc::host::EditPin>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);CHECK(pin.scope_generation==2 && pin.owner==dc::model::PinOwnerOf(owner));
 CHECK(ui.DeleteTab(std::string(16,'d'),"c",[](auto){}));CHECK(!std::get<dc::host::DeletePin>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind).only_this_pane);
 CHECK(!ui.EditTab(std::string(16,'f'),"folder",edit,[](auto){}));CHECK(!ui.DeleteTab(std::string(16,'r'),"root",[](auto){}));
 CHECK(ui.CreateBookmark(std::string(16,'n'),owner,"folder","New","https://example.test/new",false,2,[](auto){}));
 const auto& created=std::get<dc::host::CreateBookmark>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(created.destination->owner==dc::model::SpaceOwnerFor(owner) && created.index==2 && std::get<dc::host::BookmarkDestination::kFolder>(created.destination->parent)=="folder");
 CHECK(ui.CreateBookmark(std::string(16,'o'),owner,"","New folder","",true,std::nullopt,[](auto){}));
 CHECK(std::get<dc::host::CreateFolder>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind).destination->parent.index()==dc::host::BookmarkDestination::kUseRoot);
 CHECK(!ui.CreateBookmark(std::string(16,'q'),owner,"leaf","New","https://example.test/new",false,0,[](auto){}));
 CHECK(!ui.CreateBookmark(std::string(16,'q'),owner,"historical-leaf","New","https://example.test/new",false,0,[](auto){}));
 CHECK(!ui.CreateBookmark(std::string(16,'q'),dc::model::OwnerKey::App(),"","New","https://example.test/new",false,0,[](auto){}));
 CHECK(!ui.CreateBookmark(std::string(16,'q'),owner,"","New","https://example.test/new",false,-1,[](auto){}));
 CHECK(ui.MoveBookmark(std::string(16,'m'),"leaf",dc::model::OwnerKey::DefaultSpace("Profile 1"),"",std::nullopt,[](auto){}));
 const auto& moved=std::get<dc::host::MoveBookmarks>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(moved.ids==std::vector<std::string>{"leaf"} && moved.source==dc::model::SpaceOwnerFor(owner) && moved.destination->owner==historical.owner);
 CHECK(!ui.MoveBookmark(std::string(16,'x'),"folder",owner,"folder",0,[](auto){}));
 CHECK(!ui.MoveBookmark(std::string(16,'x'),"root",owner,"",0,[](auto){}));
 CHECK(!ui.MoveBookmark(std::string(16,'x'),"leaf",owner,"historical-leaf",0,[](auto){}));
 CHECK(ui.CloneBookmark(std::string(16,'c'),"folder",dc::model::OwnerKey::DefaultSpace("Profile 1"),"",0,[](auto){}));
 const auto& cloned=std::get<dc::host::CloneBookmarks>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(cloned.rows.size()==2 && cloned.rows[0].id=="folder" && cloned.rows[0].whole && cloned.rows[1].id=="leaf" && !cloned.rows[1].whole);
 CHECK(cloned.source==dc::model::SpaceOwnerFor(owner) && cloned.destination->owner==historical.owner && cloned.index==0);
 CHECK(!ui.CloneBookmark(std::string(16,'j'),"root",owner,"",0,[](auto){}));
 CHECK(!ui.CloneBookmark(std::string(16,'j'),"folder",owner,"leaf",0,[](auto){}));
 CHECK(!ui.CloneBookmark(std::string(16,'j'),"folder",dc::model::OwnerKey::DefaultSpace("Unavailable"),"",0,[](auto){}));
 CHECK(!ui.CloneBookmark(std::string(16,'j'),"folder",owner,"",-1,[](auto){}));
 CHECK(ui.EditBookmarkPanes(std::string(16,'s'),"leaf",{{"https://example.test/one","Fetched"},{"https://example.test/new-two","Two"},{"https://example.test/three","Three"}},[](auto){}));
 const auto& pane_edit=std::get<dc::host::EditBookmark>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(!pane_edit.url && !pane_edit.asset && pane_edit.secondary_url && pane_edit.secondary_asset && pane_edit.extra_panes);
 CHECK(std::get<dc::host::ExtraPanesPatch::kSet>(pane_edit.extra_panes->kind).panes.size()==1);
 CHECK(!ui.EditBookmarkPanes(std::string(16,'s'),"folder",{{"https://example.test/one","Folder"}},[](auto){}));
 CHECK(!ui.EditBookmarkPanes(std::string(16,'s'),"leaf",{{"","Empty"}},[](auto){}));
 CHECK(ui.SetPinSplit(std::string(16,'t'),"a",{"c","a","b"},"horizontal",[](auto){}));
 const auto& split=std::get<dc::host::SetPinSplit>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(split.scope_generation==2 && split.owner==dc::model::PinOwnerOf(owner) && std::get<dc::host::SetPinSplit::kPanes>(split.split).ids==std::vector<std::string>({"c","a","b"}));
 CHECK(!ui.SetPinSplit(std::string(16,'t'),"a",{"a","a"},"horizontal",[](auto){}));
 CHECK(!ui.SetPinSplit(std::string(16,'t'),"a",{"b","c"},"horizontal",[](auto){}));
 CHECK(!ui.SetPinSplit(std::string(16,'t'),"a",{"a","missing"},"horizontal",[](auto){}));
 const std::vector<dc::model::PaneView> three={{"https://example.test/one","One"},{"https://example.test/two","Two"},{"https://example.test/three","Three"}};
 CHECK(ui.CreateTabCell(std::string(16,'u'),"Default","work","folder",three,true,"horizontal",1,[](auto){}));
 const auto& split_bookmark=std::get<dc::host::CreateBookmark>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(split_bookmark.secondary && split_bookmark.extra_panes.size()==1 && split_bookmark.secondary->layout=="horizontal" && split_bookmark.index==1);
 CHECK(ui.CreateTabCell(std::string(16,'v'),"Default","work","",three,false,"vertical",0,[](auto){}));
 const auto& split_pins=std::get<dc::host::CreatePins>(std::get<dc::host::ExecuteCommand>(sent.back().work).command->kind);
 CHECK(split_pins.entries.size()==3 && split_pins.scope_generation==2);
 for(const auto& pin:split_pins.entries)CHECK(!pin.partner && pin.panes==std::vector<uint32_t>({0,1,2}) && pin.layout=="vertical");
 CHECK(!ui.CreateTabCell(std::string(16,'w'),"Default","work","leaf",three,true,"horizontal",0,[](auto){}));
 CHECK(!ui.CreateTabCell(std::string(16,'w'),"Default","work","folder",three,false,"horizontal",0,[](auto){}));
 CHECK(!ui.CreateTabCell(std::string(16,'w'),"Unavailable","work","",three,true,"horizontal",0,[](auto){}));
 CHECK(!ui.CreateTabCell(std::string(16,'w'),"Default","work","",three,true,"grid",0,[](auto){}));
 CHECK(tabs.Find("leaf")->parent_guid=="folder" && !tabs.Find("New"));
 for(size_t i=0;i<accepted.size();++i)accepted[i](true,i+1);
 dc::host::Completed complete;complete.ticket=1;auto& outcome=complete.result.emplace<dc::host::Completed::kOutcome>();outcome.revision=6;outcome.kind.emplace<dc::host::Outcome::kChanged>();ui.Completed("synthetic",1,"core",complete);CHECK(completions==0 && local_commits==0);
 auto published=std::make_shared<dc::StoreSnapshot>(*s);published->revision=6;published->sequence=2;auto fresh=std::make_shared<dc::model::BookmarksView>(*s->bookmarks);fresh->trees.at(owner).nodes.back().title="Core changed";published->bookmarks=fresh;CHECK(ui.Install(published));CHECK(completions==1 && local_commits==1 && tabs.Find("leaf")->title=="Core changed");
 auto stale=std::make_shared<dc::StoreSnapshot>(*published);stale->sequence=3;stale->stale.Add(dc::host::Family::kPins);CHECK(ui.Install(stale));CHECK(!tabs.PinnedFor("Default","work").empty() && tabs.Find("a") && tabs.Find("leaf"));CHECK(!ui.EditTab(std::string(16,'s'),"leaf",edit,[](auto){}));CHECK(local_commits==1);
 for(const auto scope:{dc::host::PinScope::kProfile,dc::host::PinScope::kApp}){
  dc::host::PinsSnapshot scoped;scoped.scope=scope;scoped.scope_generation=3;
  dc::host::PinRow single;single.id="scope-pin";single.url="https://example.test/scope";single.owner=dc::model::PinOwnerOf(scope==dc::host::PinScope::kProfile?dc::model::OwnerKey::Profile("Default"):dc::model::OwnerKey::App());scoped.pins.push_back(single);
  published=std::make_shared<dc::StoreSnapshot>(*published);published->sequence=scope==dc::host::PinScope::kProfile?4:5;published->pins=std::make_shared<dc::model::PinsView>(dc::model::FromSnapshot(scoped));CHECK(ui.Install(published));
  CHECK(tabs.PinnedFor("Default","").size()==1 && tabs.PinnedFor("Default","other").size()==1 && tabs.PinnedFor("Unavailable","").empty());
 }
 ui.Retire();CHECK(local_commits==1);CHECK(tabs.BookmarkTree("Default","work").empty() && !tabs.Find("leaf") && !legacy.is_open());
 {
  dc::UiSession duplicate;dc::host::Submission request;dc::ProfileWork::Admission admission;
  CHECK(duplicate.Bind("synthetic",1,[&](auto r,auto a){request=std::move(r);admission=std::move(a);return true;}));
  auto view=std::make_shared<dc::StoreSnapshot>(*s);CHECK(duplicate.Install(view));
  auto history=std::make_shared<dc::UiSession::CloneHistory>();int answers=0;
  auto answer=[&](auto result){CHECK(result.status==dc::CommandWork::Status::kCompleted);++answers;};
  CHECK(duplicate.DuplicateBookmark(std::string(16,'1'),"folder",history,answer));
  CHECK(history->pending && !history->applied);
  const auto& clone=std::get<dc::host::CloneBookmarks>(std::get<dc::host::ExecuteCommand>(request.work).command->kind);
  CHECK(clone.index==1 && clone.rows.size()==2);
  CHECK(!duplicate.ReplayBookmarkClone(std::string(16,'2'),history,false,answer));
  admission(true,1);dc::host::Completed receipt;receipt.ticket=1;
  auto& receipt_out=receipt.result.emplace<dc::host::Completed::kOutcome>();receipt_out.revision=6;
  receipt_out.kind.emplace<dc::host::Outcome::kCreated>().ids={"copy-folder","copy-leaf"};
  duplicate.Completed("synthetic",1,"core",receipt);CHECK(answers==0);
  auto cloned_view=std::make_shared<dc::model::BookmarksView>(*s->bookmarks);
  auto& nodes=cloned_view->trees.at(owner).nodes;auto copy_folder=nodes[0],copy_leaf=nodes[1];
  copy_folder.id="copy-folder";copy_leaf.id="copy-leaf";copy_leaf.parent="copy-folder";
  nodes.push_back(copy_folder);nodes.push_back(copy_leaf);
  view=std::make_shared<dc::StoreSnapshot>(*view);view->revision=6;view->sequence=2;view->bookmarks=cloned_view;
  CHECK(duplicate.Install(view));CHECK(answers==1 && history->applied && history->ready && history->copy=="copy-folder");
  auto changed=std::make_shared<dc::model::BookmarksView>(*cloned_view);changed->trees.at(owner).nodes.back().title="Other device's work";
  auto edited=std::make_shared<dc::StoreSnapshot>(*view);edited->bookmarks=changed;edited->sequence=3;
  CHECK(duplicate.Install(edited));CHECK(!duplicate.ReplayBookmarkClone(std::string(16,'3'),history,false,answer));
  view=std::make_shared<dc::StoreSnapshot>(*view);view->sequence=4;CHECK(duplicate.Install(view));
  CHECK(duplicate.ReplayBookmarkClone(std::string(16,'4'),history,false,answer));
  CHECK(std::get<dc::host::DeleteBookmarks>(std::get<dc::host::ExecuteCommand>(request.work).command->kind).ids==std::vector<std::string>{"copy-folder"});
  admission(true,2);receipt.ticket=2;receipt_out.revision=7;receipt_out.kind.emplace<dc::host::Outcome::kChanged>();
  duplicate.Completed("synthetic",1,"core",receipt);CHECK(answers==1 && history->applied);
  view=std::make_shared<dc::StoreSnapshot>(*view);view->revision=7;view->sequence=5;view->bookmarks=s->bookmarks;
  CHECK(duplicate.Install(view));CHECK(answers==2 && history->ready && !history->applied);
  CHECK(duplicate.ReplayBookmarkClone(std::string(16,'5'),history,true,answer));
  CHECK(std::get<dc::host::CloneBookmarks>(std::get<dc::host::ExecuteCommand>(request.work).command->kind).rows[0].id=="folder");
  admission(true,3);receipt.ticket=3;receipt_out.revision=8;receipt_out.kind.emplace<dc::host::Outcome::kCreated>().ids={"copy2","copy2-leaf"};
  duplicate.Completed("synthetic",1,"core",receipt);CHECK(answers==2);
  // A publication newer than the receipt cannot authorize deleting edits
  // that might already have landed in the new subtree.
  view=std::make_shared<dc::StoreSnapshot>(*view);view->revision=9;view->sequence=6;view->bookmarks=cloned_view;
  CHECK(duplicate.Install(view));CHECK(answers==3 && !history->ready);
  CHECK(!duplicate.ReplayBookmarkClone(std::string(16,'6'),history,false,answer));
  duplicate.Retire();
 }
 std::puts("PASS production tab facade: core owner/scope routing, ordered split cells, bookmark trees/title/icons, default-profile roots, unavailable/stale/retired refusal, legacy writer fencing");
 std::puts("PASS atomic bookmark clone routing: complete subtree pre-order, whole-folder guards, target owner and index, roots/invalid targets refused");
 std::puts("PASS duplicate undo/redo: receipt plus fresh view, atomic deletion and re-clone, intervening work and newer-publication refusal");
 std::puts("PASS atomic split cells: bookmark secondary/extra panes, Pin reciprocal membership and scope, invalid owner/parent/layout refusal");
}
