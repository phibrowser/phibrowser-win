// Offline, synthetic-only. The actual older Windows projection functions must
// produce the exact settled baselines before a test browser may go online.
#include "client/phi_local_store.h"
#include "client/phi_sync_owned_win.h"
#include "client/phi_sync_store_win.h"
#include "client/phi_sync_owned_kinds.h"
#include "client/phi_sync_rules.h"
#include "client/phi_file_io.h"
#include "base/json/json_reader.h"
#include "base/strings/string_number_conversions.h"
#include <cstdio>
#include <set>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
using namespace phi_client;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
std::string Read(const std::string& p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
base::DictValue Dict(const std::string& p){auto v=base::JSONReader::ReadDict(Read(p),base::JSON_PARSE_RFC);CHECK(v);return std::move(*v);}
template<class K> void Owned(const std::vector<typename K::Local>& locals,const sync::OwnedTable& table,const sync::OwnerResolver& resolver,std::optional<std::string> scope,int64_t floor,int64_t offset){
 auto snapshot=sync::OwnedSnapshot<K>(locals,table,resolver,scope,floor+1,floor,offset);
 CHECK(snapshot.skipped_unmapped_owner==0 && snapshot.skipped_ineligible_owner==0);
 size_t live=0,deleted=0;
 for(const auto& [id,c]:table.cursors){
  if(c.deleted_at_ms){
   ++deleted;CHECK(!snapshot.entities.contains(id) && !c.reconciled && !c.server && !c.pending_delete && !c.pending_tombstone && !c.entity_id.empty() && c.version>0);
  }else ++live;
 }
 CHECK(snapshot.entities.size()==live && live+deleted==table.cursors.size());
 for(const auto& [id,entity]:snapshot.entities){
  auto it=table.cursors.find(id);CHECK(it!=table.cursors.end() && it->second.reconciled && it->second.server==it->second.reconciled);
  if(sync::EncodeOwned<K>(entity)!=*it->second.reconciled){std::fprintf(stderr,"projection mismatch %s\n",id.c_str());for(auto b:sync::EncodeOwned<K>(entity))std::printf("%02x",static_cast<unsigned char>(b));std::puts("");for(auto b:*it->second.reconciled)std::printf("%02x",static_cast<unsigned char>(b));std::puts("");CHECK(false);}
 }
 auto deaths=sync::OwnedTombstones<K>(locals,table,resolver,scope,floor+1);CHECK(deaths.identities.empty() && deaths.cursor_updates.empty() && deaths.deferred.empty());
}
int main(int argc,char** argv){
 const bool check_sidecars = argc == 3 && std::string(argv[2]) == "--check-sidecars";
 CHECK(argc == 2 || check_sidecars);
 std::string root=argv[1];CHECK(root.starts_with("C:\\phi-cu-general-rejoin-"));
 CHECK(!Read(root+"\\ONLINE-REJOIN-NOT-AUTHORIZED").empty());
 auto path=[&](const char* n){std::string s=root+"\\"+n;return std::wstring(s.begin(),s.end());};
 auto local=Dict(root+"\\local.json"), prefs=Dict(root+"\\space-preferences.json");
 sync::OwnedOwnerMaps maps;
 for(const auto [k,v]:*local.FindDict("profiles")){maps.global_uuid_by_profile_id[k]=v.GetString();maps.local_profile_id_by_global_uuid[v.GetString()]=k;}
 for(const auto [k,v]:*local.FindDict("spaces")){maps.sync_uuid_by_space_id[k]=v.GetString();maps.local_space_id_by_sync_uuid[v.GetString()]=k;maps.eligible_space_uuids.insert(v.GetString());}
 store::LocalStore db;CHECK(db.Open(root)==store::LocalStore::OpenResult::kOk);CHECK(db.profiles().size()==maps.global_uuid_by_profile_id.size());
 PhiSpaceTableFile spaces_file(path("spaces.json"));auto table=spaces_file.Load();CHECK(table.has_drained_full_replay && !table.drain_in_progress);
 PhiSyncStateFile state(path("state.json"));int64_t floor=0,offset=0;CHECK(base::StringToInt64(*state.Get("phi.sync.hlcMax"),&floor));CHECK(base::StringToInt64(*state.Get("phi.sync.wallClockOffsetMs"),&offset));
 std::vector<sync::LocalSpace> rows;
 for(const auto& s:db.Spaces()){
  sync::LocalSpace r;r.space_id=s.space_id;r.profile_id=s.profile_id;r.name=s.name;r.icon_name=s.icon_name;r.color_hex=s.color_hex;r.sort_order=s.sort_order;r.created_ms=s.created;
  maps.local_profile_id_by_space_id[r.space_id]=r.profile_id;
  if(auto* p=prefs.FindDict(r.space_id)){if(auto* t=p->FindString("theme"))r.theme_id=*t;r.opacity_light=p->FindDouble("opacity.light");r.opacity_dark=p->FindDouble("opacity.dark");}
  rows.push_back(r);
 }
 auto resolver=maps.Resolver();auto snapshot=sync::SnapshotSpaces(rows,table,resolver.global_uuid,resolver.sync_uuid,floor+1);
 CHECK(snapshot.size()==table.cursors.size() && snapshot.size()==rows.size());
 for(const auto& [id,entity]:snapshot){const auto& c=table.cursors.at(id);if(!c.reconciled || entity.Serialize()!=*c.reconciled){std::fprintf(stderr,"Space mismatch %s\n",id.c_str());CHECK(false);}}
 PhiOwnedSyncHost host;host.store=[&]{return &db;};auto ui=[](const std::function<void()>& f){f();return true;};
 PhiSyncBookmarkAccess bookmarks(ui,host);std::vector<sync::LocalBookmark> bs;CHECK(bookmarks.AllBookmarks(&bs));
 PhiOwnedTableFile bf(path("bookmarks-cursors.json"));bool loss=false;auto bt=bf.Load(table.bookmarks_had_records,&loss);CHECK(!loss);
 auto manifest=Dict(root+"\\checkpoint-manifest.json");size_t deleted_bookmarks=0;
 for(const auto& [id,c]:bt.cursors)if(c.deleted_at_ms)++deleted_bookmarks;
 CHECK(deleted_bookmarks==static_cast<size_t>(manifest.FindInt("deleted_bookmarks").value_or(0)));
 Owned<sync::BookmarkKind>(bs,bt,resolver,{},floor,offset);
 PhiSyncPinAccess pins(ui,host);std::vector<sync::LocalPin> ps;CHECK(pins.AllPins(&ps));PhiOwnedTableFile pf(path("pins-cursors.json"));auto pt=pf.Load(table.pins_had_records,&loss);CHECK(!loss);Owned<sync::PinKind>(ps,pt,resolver,pins.CurrentScope(),floor,offset);
 PhiSyncUrlRuleAccess rules(ui,host);std::vector<sync::LocalUrlRule> rs;CHECK(rules.AllRules(&rs));PhiOwnedTableFile rf(path("urlrules-cursors.json"));auto rt=rf.Load(table.url_rules_had_records,&loss);CHECK(!loss);Owned<sync::UrlRuleKind>(rs,rt,resolver,{},floor,offset);
 sync::SettingEntity settings;CHECK(settings.ParseFrom(Read(root+"\\settings.bin")));
 auto values=base::JSONReader::Read(Read(root+"\\settings-local.json"),base::JSON_PARSE_RFC);
 CHECK(values && values->is_list() && !settings.values.empty());
 PhiSyncStateFile projected(path("projected-state.json"));
 const bool sparse = projected.Get("phi.sync.sparseRollbackV1") == "1";
 std::optional<PhiSyncSidecarFile> sidecars;
 if (check_sidecars) sidecars.emplace(path("PhiSyncSidecars.json"));
 std::set<std::string> seen;
 size_t matched = 0;
 for (const auto& v : values->GetList()) {
   const auto& r = v.GetDict();
   const auto* key = r.FindString("key");
   CHECK(key && !key->empty() && seen.insert(*key).second);
   auto stamp = r.FindDouble("stamp");
   CHECK(stamp && *stamp >= 0 && *stamp < 9007199254740992.0 && std::floor(*stamp) == *stamp);
   sync::SettingValue local_value;
   switch (r.FindInt("value_kind").value_or(0)) {
     case 1: {
       auto flag = r.FindInt("bool_value");
       CHECK(flag && (*flag == 0 || *flag == 1));
       local_value.SetBool(*flag != 0);
       break;
     }
     case 2:
       CHECK(r.FindInt("integer_value"));
       local_value.SetInt(*r.FindInt("integer_value"));
       break;
     case 3:
       CHECK(r.FindString("text_value"));
       local_value.SetString(*r.FindString("text_value"));
       break;
     default: CHECK(false);
   }
   std::string hex;
   for (unsigned char byte : local_value.Serialize()) {
     hex += "0123456789abcdef"[byte >> 4];
     hex += "0123456789abcdef"[byte & 15];
   }
   CHECK(r.FindString("stamped_signature") && *r.FindString("stamped_signature") == hex);
   if (sidecars) {
     CHECK(sidecars->Timestamp(*key) == static_cast<int64_t>(*stamp));
     CHECK(sidecars->Value(*key) == local_value.Serialize());
   }
   local_value.updated_at_ms = static_cast<int64_t>(*stamp);
   auto it = settings.values.find(*key);
   if (it == settings.values.end()) {
     CHECK(sparse && local_value.updated_at_ms == 0);
     continue;
   }
   CHECK(it->second == local_value);
   ++matched;
 }
 CHECK(matched == settings.values.size());
 std::printf("PASS independent legacy projections: %zu Spaces, %zu bookmarks, %zu Pins, %zu rules, %zu settings; no outbound changes or deletions; online hold retained\n",rows.size(),bs.size(),ps.size(),rs.size(),settings.values.size());
}
