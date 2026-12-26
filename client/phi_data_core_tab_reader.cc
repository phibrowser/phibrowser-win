// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_tab_reader.h"
#include <set>
#include <algorithm>
namespace phi_client::data_core {
bool TabReader::Routed()const{return ui_.store().route()!=BrowserStore::Route::kLegacy;}
bool TabReader::Fresh(host::Family family)const{
 auto s=ui_.store().display_snapshot();
 return ui_.store().route()==BrowserStore::Route::kCore && s &&
     !s->stale.Has(family) && !s->stale.Has(host::Family::kSpaces) && !s->stale.Has(host::Family::kProfiles);
}
bool TabReader::ProfileAvailable(const std::string& id)const{
 auto s=ui_.store().display_snapshot();if(s && s->profiles)for(const auto& p:s->profiles->profiles)if(p.id==id)return p.available && !p.device_only;
 return false;
}
bool TabReader::SpaceAvailable(const std::string& profile,const std::string& space)const{
 if(!ProfileAvailable(profile))return false;
 auto display=ui_.store().display_snapshot();auto view=display ? display->spaces : nullptr;if(view)for(const auto& s:view->spaces)if(s.id==space)return s.profile==profile && s.profile_available;
 // Every available native profile may own its historical default tree even
 // when another Space holds the account's default role.
 return space==store::kDefaultSpaceId;
}
PhiPinScope TabReader::Scope()const{
 if(Fresh(host::Family::kPins))switch(ui_.store().display_snapshot()->pins->scope){
  case host::PinScope::kApp:return PhiPinScope::kApp;
  case host::PinScope::kProfile:return PhiPinScope::kProfile;
  default:break;
 }
 return PhiPinScope::kSpace;
}
std::vector<PhiRow> TabReader::Pins(const std::string& profile,const std::string& space)const{
 std::vector<PhiRow> out;if(!Fresh(host::Family::kPins) || !ProfileAvailable(profile))return out;
 const auto& view=*ui_.store().display_snapshot()->pins;if(view.dropped || view.scope==host::PinScope::kUnspecified)return out;
 // Profile/app Pins do not belong to the active Space. A profile without a
 // window (or whose last active Space moved) must still expose its own Pins.
 if(view.scope==host::PinScope::kSpace && !SpaceAvailable(profile,space))return out;
 const auto owner=view.scope==host::PinScope::kApp ? model::OwnerKey::App() :
     view.scope==host::PinScope::kProfile ? model::OwnerKey::Profile(profile) :
     space==store::kDefaultSpaceId ? model::OwnerKey::DefaultSpace(profile) : model::OwnerKey::Space(profile,space);
 const auto& rows=view.Of(owner);std::set<std::string> consumed;
 for(const auto& p:rows){
  if(consumed.contains(p.id))continue;
  std::vector<std::string> members=p.panes;
  if(members.empty()){members.push_back(p.id);if(!p.partner.empty())members.push_back(p.partner);}
  bool valid=!members.empty() && members.size()<=4 && std::find(members.begin(),members.end(),p.id)!=members.end();std::set<std::string> unique;
  for(const auto& id:members){const auto* pane=view.Find(id);if(!pane || pane->owner!=owner || consumed.contains(id) || !unique.insert(id).second){valid=false;break;}}
  if(!valid)return {}; // Never project half of an ambiguous grid.
  const auto& primary=*view.Find(members.front());
  PhiRow row;row.guid=primary.id;row.type=PhiRowType::kPinnedTab;row.title=primary.title;row.url=primary.url;row.icon=primary.icon;row.layout=primary.layout;row.index=static_cast<int>(out.size());
  row.profile_id=owner.profile;row.space_id=owner.kind==model::OwnerKey::Kind::kSpace ? (owner.default_space ? store::kDefaultSpaceId : owner.space) : std::string();
  for(size_t i=0;i<members.size();++i){const auto* pane=view.Find(members[i]);consumed.insert(pane->id);
   if(i==1){row.partner_guid=pane->id;row.url_b=pane->url;row.title_b=pane->title;}
   else if(i>1){PhiRow::ExtraPane extra;extra.url=pane->url;extra.title=pane->title;row.more.push_back(std::move(extra));}
  }
  out.push_back(std::move(row));
 }
 return out;
}
std::vector<PhiRow> TabReader::Bookmarks(const std::string& profile,const std::string& space)const{
 std::vector<PhiRow> out;if(!Fresh(host::Family::kBookmarks) || !SpaceAvailable(profile,space))return out;
 const auto& view=*ui_.store().display_snapshot()->bookmarks;if(view.dropped)return out;
 const auto owner=space==store::kDefaultSpaceId ? model::OwnerKey::DefaultSpace(profile) : model::OwnerKey::Space(profile,space);
 std::map<std::string,int> indices;
 for(const auto& b:view.Of(owner)){
  PhiRow row;row.guid=b.id;row.type=b.folder ? PhiRowType::kBookmarkFolder : PhiRowType::kBookmark;row.title=b.title;row.url=b.url;row.icon=b.icon;row.layout=b.layout;
  row.profile_id=profile;row.space_id=space;row.parent_guid=b.parent;row.index=indices[b.parent]++;
  if(b.panes.size()>3)return {};
  for(size_t i=0;i<b.panes.size();++i){const auto& pane=b.panes[i];if(i==0){row.url_b=pane.url;row.title_b=pane.title;}else{PhiRow::ExtraPane extra;extra.url=pane.url;extra.title=pane.title;row.more.push_back(std::move(extra));}}
  out.push_back(std::move(row));
 }
 return out;
}
std::optional<PhiRow> TabReader::Find(const std::string& id)const{
 auto s=ui_.store().display_snapshot();if(!s || !s->profiles)return {};
 for(const auto& p:s->profiles->profiles){
  std::set<std::string> spaces{store::kDefaultSpaceId};if(auto view=s->spaces)for(const auto& space:view->spaces)if(space.profile==p.id)spaces.insert(space.id);
  for(const auto& space:spaces){
   for(auto row:Bookmarks(p.id,space))if(row.guid==id)return row;
   for(auto row:Pins(p.id,space)){
    const auto* pin=s->pins->Find(row.guid);
    if(row.guid==id || row.partner_guid==id || (pin && std::find(pin->panes.begin(),pin->panes.end(),id)!=pin->panes.end()))return row;
   }
  }
 }
 return {};
}
}
