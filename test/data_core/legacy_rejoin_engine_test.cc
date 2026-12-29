// Actual pre-migration Windows sync engine + file stores. Synthetic native
// surface only; this does not release a production rollback hold or run old UI.
#include <windows.h>
#include "client/phi_sync_engine.h"
#include "client/phi_sync_store_win.h"
#include "client/phi_file_io.h"
#include "client/phi_sync_merge.h"
#include "client/phi_data_core_runtime.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "test/data_core/loopback_sync_transport.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
using namespace phi_client;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
std::string Read(const std::string& path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
struct Domain:sync::DomainKeyProvider {bool DomainKey(keys::Bytes* out)override{*out=keys::Bytes(32,72);return true;}};
struct Local:sync::SpaceLocalAccess {
 std::wstring path;
 bool Persist(){base::DictValue doc,p,s;for(const auto& [k,v]:profiles)p.Set(k,v);for(const auto& [k,v]:spaces)s.Set(k,v);doc.Set("profiles",std::move(p));doc.Set("spaces",std::move(s));base::ListValue list;
  for(const auto& row:rows){base::DictValue value;value.Set("local_id",row.space_id);value.Set("profile_id",row.profile_id);value.Set("name",row.name);value.Set("color_hex",row.color_hex);value.Set("icon_name",row.icon_name);value.Set("sort_order",row.sort_order);list.Append(std::move(value));}doc.Set("rows",std::move(list));return PhiWriteJsonFile(path,std::move(doc));}
 std::vector<sync::LocalSpace> rows;std::map<std::string,std::string> profiles,spaces;
 std::optional<std::vector<sync::LocalSpace>> CurrentSpaces()override{return rows;}
 std::optional<std::vector<sync::LocalSpace>> AllSpacesForOrdering()override{return rows;}
 std::optional<std::vector<sync::LocalSpace>> PairableSpaces()override{return rows;}
 bool SpaceStoreUnavailable()override{return false;}
 static std::optional<std::string> Get(const auto& map,const std::string& id){auto it=map.find(id);return it==map.end()?std::nullopt:std::optional(it->second);}
 static std::optional<std::string> Reverse(const auto& map,const std::string& id){for(const auto& [local,uuid]:map)if(uuid==id)return local;return {};}
 std::optional<std::string> GlobalUuid(const std::string& id)override{return Get(profiles,id);}
 std::optional<std::string> LocalProfileId(const std::string& id)override{return Reverse(profiles,id);}
 sync::LocalPresence IsKnownLocalProfile(const std::string& id)override{return profiles.contains(id)?sync::LocalPresence::kPresent:sync::LocalPresence::kAbsent;}
 void DropProfileMapping(const std::string&)override{CHECK(false);}
 std::string DefaultProfileId()override{return "Default";}
 std::optional<std::string> SyncUuid(const std::string& id)override{return Get(spaces,id);}
 std::optional<std::string> LocalSpaceId(const std::string& id)override{return Reverse(spaces,id);}
 std::optional<std::string> EnsureMapped(const std::string& id)override{return Get(spaces,id);}
 bool MapSpace(const std::string&,const std::string&)override{CHECK(false);return false;}
 void DropSpaceMapping(const std::string&)override{CHECK(false);}
 sync::LocalPresence IsKnownLocalSpace(const std::string& id)override{return spaces.contains(id)?sync::LocalPresence::kPresent:sync::LocalPresence::kAbsent;}
 std::map<std::string,std::string> AllSpaceMappings()override{return spaces;}
 bool IsImporting(const std::string&)override{return false;}
 sync::ProfileRefreshOutcome RefreshAccountProfiles()override{return sync::ProfileRefreshOutcome::kUnchanged;}
 bool Create(const sync::LocalSpace&)override{CHECK(false);return false;}
 sync::LocalSpace& Row(const std::string& id){for(auto& row:rows)if(row.space_id==id)return row;CHECK(false);std::abort();}
 bool Update(const std::string& id,const std::optional<std::string>& name,const std::optional<std::string>& color,const std::optional<std::string>& icon,std::optional<int64_t> created)override{auto& r=Row(id);if(name)r.name=*name;if(color)r.color_hex=*color;if(icon)r.icon_name=*icon;if(created)r.created_ms=*created;return Persist();}
 bool Rebind(const std::string& id,const std::string& profile)override{CHECK(profiles.contains(profile));Row(id).profile_id=profile;return Persist();}
 bool ApplyThemeState(const std::string& id,const std::optional<std::string>& theme,std::optional<double> light,std::optional<double> dark)override{auto& r=Row(id);r.theme_id=theme;r.opacity_light=light;r.opacity_dark=dark;return Persist();}
 bool ApplyOrder(const std::vector<std::string>& order)override{CHECK(order.size()==rows.size());std::vector<sync::LocalSpace> next;for(auto& id:order)next.push_back(Row(id));rows=next;return Persist();}
 bool Hide(const std::string&)override{CHECK(false);return false;}
 bool Purge(const std::string&)override{CHECK(false);return false;}
};
struct Transport:sync::SyncTransport {
 std::string token;PhiSyncMarkerFile* marker=nullptr;int requests=0,commits=0;bool writes=false,interrupt=false;
 sync::ProtocolStatus Post(const std::string& client,const std::string& body,int* status,std::string* response,std::optional<int64_t>* date)override{
  CHECK(client=="qqj_9wO1CyKX9PbhNQj3JA");auto m=marker->Load();
  if(body!=sync::EncodeGetUpdates(m.marker.value_or(""),m.store_birthday)){++commits;if(!writes)return {sync::ProtocolError::kTransport};}
  ++requests;data_core::host::HttpRequest req;req.method=data_core::host::HttpMethod::kPost;req.path="/chromium-sync/phi/command/?client_id="+client;req.body=body;req.content_type=data_core::host::HttpContentType::kOctetStream;
  auto answer=LoopbackSync(req,token.c_str());auto* r=std::get_if<data_core::host::HttpAnswer::kResponse>(&answer.kind);if(!r)return {sync::ProtocolError::kTransport};*status=r->status;*response=r->body;
  if(!r->date.empty()){std::wstring value(r->date[0].begin(),r->date[0].end());SYSTEMTIME st{};FILETIME ft{};if(WinHttpTimeToSystemTime(value.c_str(),&st)&&SystemTimeToFileTime(&st,&ft)){ULARGE_INTEGER t;t.LowPart=ft.dwLowDateTime;t.HighPart=ft.dwHighDateTime;*date=static_cast<int64_t>(t.QuadPart/10000)-11644473600000LL;}}
  if(interrupt && commits && *status==200)ExitProcess(77);
  return {};
 }
};
int main(int argc,char** argv){
 CHECK(argc==4);std::string root=argv[1],mode=argv[3];CHECK(root.starts_with("C:\\phi-cu-rejoin-engine-"));CHECK(!Read(root+"\\ONLINE-REJOIN-NOT-AUTHORIZED").empty());
 auto path=[&](const char* name){std::string s=root+"\\"+name;return std::wstring(s.begin(),s.end());};
 PhiSyncMarkerFile marker(path("marker.json"));PhiSyncStateFile state(path("state.json"));PhiSpaceTableFile table(path("spaces.json"));PhiSyncSidecarFile sidecars(path("sidecars.json"));
 const auto checkpoint=table.Load();CHECK(checkpoint.cursors.size()==3 && marker.Load().marker && !marker.Load().store_birthday.empty());
 Local local;local.path=path("local.json");auto parsed=base::JSONReader::Read(Read(root+"\\local.json"),base::JSON_PARSE_RFC);CHECK(parsed && parsed->is_dict());const auto& doc=parsed->GetDict();
 for(const auto [k,v]:*doc.FindDict("profiles"))local.profiles[k]=v.GetString();for(const auto [k,v]:*doc.FindDict("spaces"))local.spaces[k]=v.GetString();
 for(const auto& value:*doc.FindList("rows")){const auto& r=value.GetDict();sync::LocalSpace row;row.space_id=*r.FindString("local_id");row.profile_id=*r.FindString("profile_id");row.name=*r.FindString("name");row.color_hex=*r.FindString("color_hex");row.icon_name=*r.FindString("icon_name");row.sort_order=*r.FindInt("sort_order");
  auto it=checkpoint.cursors.find(*local.SyncUuid(row.space_id));CHECK(it!=checkpoint.cursors.end() && it->second.reconciled);sync::SpaceEntity baseline;CHECK(baseline.ParseFrom(it->second.pending_projection.value_or(*it->second.reconciled)));
  CHECK(baseline.name.get().str()==row.name && baseline.color_hex.get().str()==row.color_hex && baseline.icon_name.get().str()==row.icon_name && (row.space_id==sync::kDefaultSpaceUuid ? (!baseline.profile_uuid.has() && row.profile_id=="Default") : baseline.profile_uuid.get().str()==*local.GlobalUuid(row.profile_id)));
  row.created_ms=baseline.created_at_ms;if(baseline.theme_id.has() && !baseline.theme_id.get().str().empty())row.theme_id=baseline.theme_id.get().str();if(baseline.overlay_opacity_light.has())row.opacity_light=sync::OpacityFromMilli(baseline.overlay_opacity_light.get());if(baseline.overlay_opacity_dark.has())row.opacity_dark=sync::OpacityFromMilli(baseline.overlay_opacity_dark.get());local.rows.push_back(row);
 }
 sync::SettingEntity settings;CHECK(settings.ParseFrom(Read(root+"\\settings.bin")));CHECK(!settings.values.empty());
 sync::EngineDeps deps;Domain domain;Transport transport;transport.token=argv[2];transport.marker=&marker;sync::SyncProtocolClient client(transport,[]{return std::string("qqj_9wO1CyKX9PbhNQj3JA");});
 deps.client=&client;deps.domain_keys=&domain;deps.marker_store=&marker;deps.state=&state;deps.sidecars=&sidecars;deps.space_access=&local;deps.space_store=&table;deps.new_space_id=[](){CHECK(false);return std::string();};deps.now=[](){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();};deps.build_identity="synthetic-pre-migration-engine";
 for(auto& [key,value]:settings.values){CHECK(sidecars.Set(key,value.updated_at_ms,sync::ValueSignature(value)));deps.settings.push_back({key,[&,key](){return std::optional(settings.values.at(key));},[&,key](const sync::SettingValue& v){settings.values[key]=v;}});}
 int64_t floor=0;CHECK(base::StringToInt64(*state.Get("phi.sync.hlcMax"),&floor));
 auto projections=sync::SnapshotSpaces(local.rows,checkpoint,[&](const auto& id){return local.GlobalUuid(id);},[&](const auto& id){return local.SyncUuid(id);},floor);
 CHECK(projections.size()==3);for(const auto& [uuid,entity]:projections)CHECK(entity.Serialize()==checkpoint.cursors.at(uuid).pending_projection.value_or(*checkpoint.cursors.at(uuid).reconciled));
 if(mode=="offline"){std::puts("PASS legacy checkpoint: 3 unchanged Space projections, original identities/versions/birthday, settings and HLC floor loaded by real legacy Windows code");return 0;}
 CHECK(mode=="read" || mode=="edit" || mode=="interrupt");sync::PhiSyncEngine engine(deps);engine.SetSpaceSyncEnabled(true);engine.PullOnce();CHECK(engine.last_outcome()==sync::RoundOutcome::kOk && engine.status().last_success_ms && transport.commits==0 && engine.last_space_counters().refused==0);
 if(mode=="edit" || mode=="interrupt"){transport.writes=true;transport.interrupt=mode=="interrupt";local.Row("work").name=transport.interrupt?"Legacy interrupted rejoin edit":"Legacy rejoin synthetic edit";CHECK(local.Persist());engine.HandleLocalSpaceChange();CHECK(engine.last_outcome()==sync::RoundOutcome::kOk && engine.status().last_success_ms && transport.commits==1);engine.PullOnce();CHECK(transport.commits==1);}
 int64_t now=0;CHECK(base::StringToInt64(*state.Get("phi.sync.hlcMax"),&now)&&now>=floor);CHECK(local.rows.size()==3);
 std::printf("PASS actual legacy Windows engine: mode=%s requests=%d commits=%d, identities stable, no duplicate Space, HLC did not regress\n",mode.c_str(),transport.requests,transport.commits);
}
