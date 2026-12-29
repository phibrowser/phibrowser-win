#include "client/phi_data_core_native_mutations.h"
#include <cstdio>
#include <cstdlib>
using namespace phi_client::data_core;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
 host::Effect e;e.token=host::EffectToken{17,91};auto& c=e.kind.emplace<host::Effect::kCreateProfile>();c.creation=std::string(16,'c');c.name="Created";
 CHECK(!NativeProfileRequest(e,"a","text-is-not-a-uuid"));
 auto request=NativeProfileRequest(e,"synthetic|user",std::string(16,static_cast<char>(0xff)));CHECK(request && request->find(std::string(32,'f'))!=std::string::npos && request->find("63636363636363636363636363636363")!=std::string::npos);
 std::string reply="{\"status\":\"completed\",\"profile\":\"Profile Core x\",\"name\":\"Created\",\"incarnation\":\""+std::string(64,'a')+"\"}";
 auto result=NativeProfileAnswer(e,reply);CHECK(result.token==e.token);auto& created=std::get<host::EffectCompletion::kProfileCreation>(result.result);
 CHECK(created.kind.index()==host::ProfileCreation::kCreated);CHECK(std::get<host::ProfileCreation::kCreated>(created.kind).incarnation==std::string(32,static_cast<char>(0xaa)));
 c.creation.clear();CHECK(!NativeProfileRequest(e,"a",std::string(16,0)));c.creation=std::string(16,'c');c.name="Different";
 CHECK(std::get<host::EffectCompletion::kProfileCreation>(NativeProfileAnswer(e,reply).result).kind.index()==host::ProfileCreation::kUnresolved);
 auto& r=e.kind.emplace<host::Effect::kRenameProfile>();r.operation=std::string(16,'r');r.profile="Profile Core x";r.name="Created";r.incarnation=std::string(32,static_cast<char>(0xaa));r.lookup=true;
 CHECK(NativeProfileRequest(e,"a",std::string(16,0)));CHECK(std::get<host::EffectCompletion::kProfileRenamed>(NativeProfileAnswer(e,reply).result).kind.index()==host::ProfileRenamed::kRenamed);
 r.incarnation[0]='b';CHECK(std::get<host::EffectCompletion::kProfileRenamed>(NativeProfileAnswer(e,reply).result).kind.index()==host::ProfileRenamed::kUnresolved);
 r.profile="../Default";CHECK(!NativeProfileRequest(e,"a",std::string(16,0)));CHECK(!NativeProfileRequest(e,"",std::string(16,0)));
 CHECK(std::get<host::EffectCompletion::kProfileRenamed>(NativeProfileAnswer(e,"{}").result).kind.index()==host::ProfileRenamed::kUnresolved);
 e.kind.emplace<host::Effect::kObserveProfile>().profile="Profile Core x";
 CHECK(NativeProfileRequest(e,"a",std::string(16,0)));
 auto observed=std::get<host::EffectCompletion::kProfileObserved>(NativeProfileAnswer(e,reply).result);
 CHECK(observed.kind.index()==host::ProfileObserved::kPresent);
 CHECK(std::get<host::ProfileObserved::kPresent>(observed.kind).importing && std::get<host::ProfileObserved::kPresent>(observed.kind).agent);
 e.kind.emplace<host::Effect::kObserveProfile>().profile="Different";
 CHECK(std::get<host::EffectCompletion::kProfileObserved>(NativeProfileAnswer(e,reply).result).kind.index()==host::ProfileObserved::kUnavailable);
 std::puts("PASS ABI native profile request/reply: opaque IDs, 32-byte identity, observe, lookup, token binding and malformed/conflicting reply refusal");
}
