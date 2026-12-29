// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_native_profiles.h"
#if defined(_WIN32)
#include <windows.h>
#include <algorithm>
#include <set>
namespace phi_client::data_core {
namespace {
std::optional<std::wstring> Wide(const std::string& s) {
  if(s.empty() || s.size()>16384 || s.find('\0')!=std::string::npos)return {};
  int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
  if(!n)return {};
  std::wstring out(n,0);
  if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),n)!=n)return {};
  return out;
}
bool Same(const std::string& a,const std::string& b) {
  auto x=Wide(a),y=Wide(b);return x && y && CompareStringOrdinal(x->data(),static_cast<int>(x->size()),y->data(),static_cast<int>(y->size()),TRUE)==CSTR_EQUAL;
}
}
host::EffectCompletion NativeProfileQuery(const host::Effect& effect,
    const std::optional<std::vector<host::NativeProfile>>& inventory,
    const std::string& reserved_agent_name) {
  auto answer=DeclinedEffect(effect);
  if(!effect.token || !inventory || inventory->empty() || inventory->size()>1024)return answer;
  std::set<std::string> ids;
  for(const auto& p:*inventory)if(!Wide(p.id) || !Wide(p.name) || !ids.insert(p.id).second)return answer;
  if(effect.kind.index()==host::Effect::kObserveProfiles) {
    answer.result.emplace<host::EffectCompletion::kProfiles>().kind.emplace<host::NativeProfileList::kObserved>().profiles=*inventory;
  } else if(const auto* check=std::get_if<host::Effect::kCheckProfileNames>(&effect.kind)) {
    if(check->candidates.size()>1024 || check->reserved.size()>1024)return answer;
    for(const auto& name:check->reserved)if(!Wide(name))return answer;
    auto& result=answer.result.emplace<host::EffectCompletion::kProfileNames>().kind.emplace<host::ProfileNamesChecked::kChecked>();
    result.profiles=*inventory;
    for(const auto& name:check->candidates) {
      bool refused=!Wide(name) || Same(name,reserved_agent_name);
      for(const auto& p:*inventory)refused|=p.id!=check->excluding && Same(name,p.name);
      for(const auto& reserved:check->reserved)refused|=Same(name,reserved);
      if(refused)result.refused.push_back(name);
    }
  } else if(const auto* compare=std::get_if<host::Effect::kCompareProfileNames>(&effect.kind)) {
    if(!Wide(compare->name) || compare->names.size()>1024)return answer;
    for(const auto& name:compare->names)if(!Wide(name))return answer;
    auto& result=answer.result.emplace<host::EffectCompletion::kProfileNamesCompared>().kind.emplace<host::ProfileNamesCompared::kCompared>();
    result.profiles=*inventory;
    for(const auto& name:compare->names)if(Same(name,compare->name))result.same.push_back(name);
  }
  return answer;
}
}
#endif
