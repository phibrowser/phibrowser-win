// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_native_mutations.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
namespace phi_client::data_core {
namespace {
std::string Hex(const std::string& data) {
  constexpr char hex[]="0123456789abcdef";std::string out;
  for(unsigned char c:data){out+=hex[c>>4];out+=hex[c&15];}return out;
}
std::optional<std::string> Unhex(const std::string* data) {
  if(!data || data->size()!=64)return {};
  auto digit=[](char c)->int {if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;};
  std::string out;
  for(size_t i=0;i<64;i+=2){int a=digit((*data)[i]),b=digit((*data)[i+1]);if(a<0||b<0)return {};out+=static_cast<char>(16*a+b);}return out;
}
bool Safe(const std::string& s) {return !s.empty() && s.size()<=16384 && s.find('\0')==std::string::npos;}
bool Profile(const std::string& s) {return Safe(s) && s!="." && s!=".." && s.find_first_of("/\\:")==std::string::npos && s.back()!='.' && s.back()!=' ';}
}
std::optional<std::string> NativeProfileRequest(const host::Effect& effect,
    const std::string& account,const std::string& store) {
  if(!effect.token || !Safe(account) || store.size()!=16)return {};
  base::DictValue request;request.Set("account",account);request.Set("store",Hex(store));
  if(const auto* create=std::get_if<host::Effect::kCreateProfile>(&effect.kind)) {
    if(create->creation.size()!=16 || !Safe(create->name))return {};
    request.Set("kind","create");request.Set("operation",Hex(create->creation));
    request.Set("name",create->name);request.Set("lookup",create->lookup);
  } else if(const auto* rename=std::get_if<host::Effect::kRenameProfile>(&effect.kind)) {
    if(rename->operation.size()!=16 || !Safe(rename->name) || !Profile(rename->profile) ||
       (!rename->incarnation.empty() && rename->incarnation.size()!=32))return {};
    request.Set("kind","rename");request.Set("operation",Hex(rename->operation));
    request.Set("profile",rename->profile);request.Set("name",rename->name);
    request.Set("incarnation",Hex(rename->incarnation));request.Set("lookup",rename->lookup);
  } else if (const auto* observe=std::get_if<host::Effect::kObserveProfile>(&effect.kind)) {
    if(!Profile(observe->profile))return {};
    request.Set("kind","observe");request.Set("profile",observe->profile);
    request.Set("operation",std::string(32,'0'));request.Set("name","observe");request.Set("lookup",true);
  } else return {};
  std::string json;if(!base::JSONWriter::Write(request,&json))return {};return json;
}
host::EffectCompletion NativeProfileAnswer(const host::Effect& effect,const std::string& json) {
  auto answer=DeclinedEffect(effect);
  if(json.size()>128*1024 || !effect.token)return answer;
  auto parsed=base::JSONReader::Read(json,base::JSON_PARSE_RFC);
  auto* value=parsed?parsed->GetIfDict():nullptr;
  const auto* status=value?value->FindString("status"):nullptr;
  if(!status || *status!="completed")return answer;
  const auto* profile=value->FindString("profile");const auto* name=value->FindString("name");
  auto incarnation=Unhex(value->FindString("incarnation"));
  if(!profile || !Profile(*profile) || !name || !Safe(*name) || !incarnation)return answer;
  if(const auto* create=std::get_if<host::Effect::kCreateProfile>(&effect.kind)) {
    if(*name!=create->name)return answer;
    auto& result=answer.result.emplace<host::EffectCompletion::kProfileCreation>().kind.emplace<host::ProfileCreation::kCreated>();
    result.profile=*profile;result.incarnation=*incarnation;
  } else if(const auto* rename=std::get_if<host::Effect::kRenameProfile>(&effect.kind)) {
    if(*profile!=rename->profile || (!rename->incarnation.empty() && *incarnation!=rename->incarnation))return answer;
    auto& result=answer.result.emplace<host::EffectCompletion::kProfileRenamed>().kind.emplace<host::ProfileRenamed::kRenamed>();
    result.profile=*profile;result.name=*name;
  } else if(const auto* observe=std::get_if<host::Effect::kObserveProfile>(&effect.kind)) {
    if(*profile!=observe->profile)return answer;
    auto& result=answer.result.emplace<host::EffectCompletion::kProfileObserved>().kind.emplace<host::ProfileObserved::kPresent>();
    result.profile=*profile;result.incarnation=*incarnation;
    // The coordinator must replace these conservative blockers from its UI
    // state immediately before delivering the observation to the mount.
    result.importing=true;result.agent=true;
  }
  return answer;
}
}
