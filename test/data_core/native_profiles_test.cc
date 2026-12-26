// Windows native query semantics; no framework, credential or user data access.
#include "client/phi_data_core_native_profiles.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client::data_core;
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
  host::Effect e;e.token.emplace();e.kind.emplace<host::Effect::kObserveProfiles>();
  std::optional<std::vector<host::NativeProfile>> rows{{{"Default","Main 主账号",false},{"Profile 1","Personal",false},{"Agent","Agent",true}}};
  auto result=NativeProfileQuery(e,rows,"Agent");
  CHECK(std::get<host::EffectCompletion::kProfiles>(result.result).kind.index()==host::NativeProfileList::kObserved);
  CHECK(std::get<host::NativeProfileList::kObserved>(std::get<host::EffectCompletion::kProfiles>(result.result).kind).profiles==*rows);
  auto missing=NativeProfileQuery(e,{},"Agent");
  CHECK(std::get<host::EffectCompletion::kProfiles>(missing.result).kind.index()==host::NativeProfileList::kUnavailable);
  rows->push_back(rows->front());
  CHECK(std::get<host::EffectCompletion::kProfiles>(NativeProfileQuery(e,rows,"Agent").result).kind.index()==host::NativeProfileList::kUnavailable);
  rows->pop_back();
  auto& check=e.kind.emplace<host::Effect::kCheckProfileNames>();
  check.candidates={"MAIN 主账号","Personal","agent","Reserved","Fresh",""};check.reserved={"reserved"};check.excluding="Default";
  auto checked=NativeProfileQuery(e,rows,"Agent");
  const auto& names=std::get<host::ProfileNamesChecked::kChecked>(std::get<host::EffectCompletion::kProfileNames>(checked.result).kind);
  CHECK((names.refused==std::vector<std::string>{"Personal","agent","Reserved",""}));
  auto& compare=e.kind.emplace<host::Effect::kCompareProfileNames>();compare.name="Main 主账号";compare.names={"MAIN 主账号","Other"};
  auto compared=NativeProfileQuery(e,rows,"Agent");
  CHECK((std::get<host::ProfileNamesCompared::kCompared>(std::get<host::EffectCompletion::kProfileNamesCompared>(compared.result).kind).same==std::vector<std::string>{"MAIN 主账号"}));
  compare.names={std::string("bad\0name",8)};
  CHECK(std::get<host::EffectCompletion::kProfileNamesCompared>(NativeProfileQuery(e,rows,"Agent").result).kind.index()==host::ProfileNamesCompared::kUnavailable);
  e.kind.emplace<host::Effect::kRenameProfile>();
  CHECK(std::get<host::EffectCompletion::kProfileRenamed>(NativeProfileQuery(e,rows,"Agent").result).kind.index()==host::ProfileRenamed::kUnresolved);
  std::puts("PASS native profile queries: observed UTF-8 names, unavailable/duplicate refusal, Windows name guard, exclusions, reservations, no fabricated rename");
}
