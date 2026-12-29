#include "client/phi_profile_service.h"
#include "client/phi_data_core_ui_session.h"
#include "mock_framework.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
struct Host:PhiProfileService::Host {
 data_core::BrowserStore store;int failed=0,changed=0;std::vector<std::string> replies;
 std::unique_ptr<data_core::ProfileWork> work;
 std::unique_ptr<data_core::UiSession> session;
 data_core::ProfileWork* CoreProfileWork()override{return session?session->profiles():work.get();}
 const data_core::BrowserStore* CoreProfileStore()const override{return session?&session->store():&store;}
 void CompleteProfileReply(int,std::string json)override{++failed;replies.push_back(std::move(json));}
 void FillSpaceFormProfile(SlotId,const std::string&)override{CHECK(false);}
 void OpenSpaceOnNewProfile(SlotId,const std::string&)override{CHECK(false);}
 void OpenAgentWindowOnProfile(PhiProfileService::PendingProfile,const std::string&)override{CHECK(false);}
 bool IsAgentProfile(const std::string&,const std::string&)const override{CHECK(false);return false;}
 void MarkAgentOnlyProfile(const std::string&,bool)override{CHECK(false);}
 void SyncPairingProfileCreated(const std::string&,const std::string&)override{}
 void ArcMigrationProfileCreated(const std::string&,const std::string&)override{}
 void NoteProfilesChanged()override{++changed;}
 bool AnySpaceUsesProfile(const std::string&)const override{CHECK(false);return true;}
 void UpdateSweepTimer()override{CHECK(false);}
 void CaptureAnalytics(const char*,const char*,base::DictValue)override{CHECK(false);}
};
int main(){
 Host h;phi_framework::MockFramework f;PhiProfileService service(f,h);
 CHECK(h.store.Bind("synthetic",1));CHECK(service.Profiles().empty());CHECK(service.NameTaken("New",{},false));
 auto s=std::make_shared<data_core::StoreSnapshot>();s->account="synthetic";s->generation=1;s->sequence=1;s->store="core";s->available=true;
 auto profiles=std::make_shared<data_core::model::ProfilesView>();profiles->profiles={{"Default","Core name",true,false},{"agent","Core agent",true,true},{"missing","Unavailable",false,false}};
 s->profiles=profiles;s->spaces=std::make_shared<data_core::model::SpacesView>();s->pins=std::make_shared<data_core::model::PinsView>();s->bookmarks=std::make_shared<data_core::model::BookmarksView>();s->rules=std::make_shared<data_core::model::RulesView>();s->settings=std::make_shared<data_core::model::SettingsView>();
 CHECK(h.store.Install(s));CHECK(service.Profiles().size()==1 && service.AgentProfiles().size()==1 && service.AllProfiles().size()==2);
 CHECK(service.ProfileDisplayName("Default")=="Core name");CHECK(service.KnowsProfile("Default") && !service.KnowsProfile("missing"));CHECK(service.NameTaken("CORE NAME",{},false));
 service.CreateProfileNamed("No legacy create");CHECK(!service.RenameProfileById("Default","No legacy rename"));CHECK(!service.DeleteProfileById("Default"));
 PhiProfileService::PendingProfile p;p.display_name="No legacy request";p.pending_reply_id=1;service.RequestProfile(p);CHECK(h.failed==1 && !service.HasPending());
 service.OnProfileCreated("foreign-legacy-callback");
 std::vector<data_core::host::Submission> sent;std::vector<data_core::ProfileWork::Admission> accepted;
 h.work=std::make_unique<data_core::ProfileWork>(h.store,[&](data_core::host::Submission sub,data_core::ProfileWork::Admission admit){sent.push_back(std::move(sub));accepted.push_back(std::move(admit));return true;});
 p.display_name="Added from production UI";service.RequestProfile(p);CHECK(sent.size()==1 && h.failed==1);accepted.back()(true,101);
 data_core::host::Completed receipt;receipt.ticket=101;receipt.result=data_core::host::ProfileAddition{data_core::host::ProfileAdditionOutcome::kAdded,"Created","Added from production UI"};h.work->Completed(receipt);CHECK(h.failed==1);
 auto updated=std::make_shared<data_core::StoreSnapshot>(*s);updated->sequence=2;
 auto created=std::make_shared<data_core::model::ProfilesView>(*profiles);created->profiles.push_back({"Created","Added from production UI",true,false});updated->profiles=created;
 CHECK(h.store.Install(updated));h.work->ViewChanged();CHECK(h.failed==2 && h.changed==1 && h.replies.back().find("Created")!=std::string::npos);
 service.RenameProfileWithReply("Created","Renamed from UI",2);CHECK(sent.size()==2 && h.failed==2);accepted.back()(true,102);
 receipt.ticket=102;receipt.result=data_core::host::LocalProfileRename{data_core::host::LocalProfileRenameOutcome::kRenamed,"Renamed from UI"};h.work->Completed(receipt);CHECK(h.failed==2);
 created=std::make_shared<data_core::model::ProfilesView>(*created);created->profiles.back().display_name="Renamed from UI";
 updated=std::make_shared<data_core::StoreSnapshot>(*updated);updated->sequence=3;updated->profiles=created;CHECK(h.store.Install(updated));h.work->ViewChanged();CHECK(h.failed==3 && h.changed==2 && h.replies.back()=="{\"ok\":true}");
 auto stale=std::make_shared<data_core::StoreSnapshot>(*updated);stale->sequence=4;stale->stale.Add(data_core::host::Family::kProfiles);CHECK(h.store.Install(stale));CHECK(!service.Profiles().empty() && service.NameTaken("New",{},false));
 auto ended=std::make_shared<data_core::StoreSnapshot>(*updated);ended->sequence=5;ended->available=false;CHECK(h.store.Install(ended));h.work->ViewChanged();CHECK(service.AllProfiles().empty());CHECK(!h.store.Install(s));CHECK(f.calls==0);
 h.store.Retire();CHECK(service.AllProfiles().empty());service.CreateProfileNamed("No fallback after retirement");CHECK(!service.RenameProfileById("Default","No fallback"));CHECK(f.calls==0);
 Host routed;phi_framework::MockFramework routed_framework;PhiProfileService routed_service(routed_framework,routed);
 routed.session=std::make_unique<data_core::UiSession>();
 CHECK(routed.session->Bind("synthetic",1,[&](data_core::host::Submission sub,data_core::ProfileWork::Admission admit){sent.push_back(std::move(sub));accepted.push_back(std::move(admit));return true;}));
 CHECK(routed.session->Install(s));
 p.display_name="Through session";routed_service.RequestProfile(p);accepted.back()(true,201);
 receipt.ticket=201;receipt.result=data_core::host::ProfileAddition{data_core::host::ProfileAdditionOutcome::kAdded,"SessionProfile","Through session"};
 routed.session->Completed("synthetic",2,"core",receipt);CHECK(routed.failed==0);
 routed.session->Completed("synthetic",1,"core",receipt);CHECK(routed.failed==0);
 auto published=std::make_shared<data_core::StoreSnapshot>(*s);published->sequence=2;
 auto session_profiles=std::make_shared<data_core::model::ProfilesView>(*profiles);session_profiles->profiles.push_back({"SessionProfile","Through session",true,false});published->profiles=session_profiles;
 CHECK(routed.session->Install(published));CHECK(routed.failed==1 && routed.changed==1);
 routed_service.RenameProfileWithReply("SessionProfile","Pending rename",3);auto late=accepted.back();
 routed.session->Retire();CHECK(routed.failed==2);late(true,202);CHECK(routed.failed==2);
 CHECK(routed_service.AllProfiles().empty());CHECK(!routed_service.RenameProfileById("Default","No fallback"));CHECK(routed_framework.calls==0);
 std::puts("PASS production profile UI: receipt-bound create/rename, refreshed names/availability/device-only scope, stale and retired views, zero legacy reads or writes");
}
