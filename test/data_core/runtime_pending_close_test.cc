#include "client/phi_data_core_runtime.h"
#include <cassert>
using namespace phi_client::data_core;
static int joins=0,begins=0,frees=0,opens=0;
static uint32_t effect_status=0;static int effects=0;
static uint32_t submit_status=0;static uint64_t submitted_ticket=0;
static uint8_t info[]={8,1,16,70,26,1,120,32,1,40,13,48,128,128,128,8};
uint32_t Info(PhiBuffer* b){b->data=info;b->len=sizeof(info);return 0;}
static uint8_t terminal[]={8,1};
uint32_t Open(const uint8_t*,size_t,uint64_t* h){++opens;*h=7;return 0;}
uint32_t Poll(uint64_t,uint32_t,PhiBuffer* b){b->data=terminal;b->len=2;return 0;} // Wrong Event wire type.
uint32_t Submit(uint64_t,const uint8_t*,size_t,uint64_t* ticket){*ticket=submitted_ticket;return submit_status;}
uint32_t Complete(uint64_t,const uint8_t*,size_t){++effects;return effect_status;}
uint32_t Secret(uint64_t,uint64_t,uint64_t,const uint8_t*,size_t){++effects;return effect_status;}
uint32_t Begin(uint64_t,uint32_t){++begins;return 0;}
uint32_t Join(uint64_t,uint32_t,PhiBuffer* b){if(++joins==2){b->data=terminal;b->len=2;}return 0;}
void Free(PhiBuffer* b){++frees;*b={};}
int main(){
 AccountRuntime r({Info,Open,Poll,Submit,Complete,Begin,Join,Free,Secret});
 auto owner=std::make_shared<int>(1);std::weak_ptr<void> weak=owner;
 info[3]=69;
 assert(!r.Open(host::OpenRequest{"synthetic","test","C:/test","data.sqlite",true},owner));
 assert(opens==0 && !r.open()); info[3]=70;
 assert(r.Open(host::OpenRequest{"synthetic","test","C:/test","data.sqlite",true},owner));owner.reset();std::optional<host::JoinResult> result;
 host::Submission early;early.work=host::ReadSnapshot{host::Family::kSpaces};
 uint64_t admitted=9;submitted_ticket=22;submit_status=PHI_CORE_BUSY;
 assert(r.TrySubmit(early,&admitted)==AccountRuntime::SubmitResult::kBusy && !admitted);
 submit_status=PHI_CORE_OK;submitted_ticket=0;
 assert(r.TrySubmit(early,&admitted)==AccountRuntime::SubmitResult::kRefused && !admitted);
 submitted_ticket=22;
 assert(r.TrySubmit(early,&admitted)==AccountRuntime::SubmitResult::kAccepted && admitted==22);
 host::EffectCompletion answer;answer.token=host::EffectToken{1,2};
 answer.result.emplace<host::EffectCompletion::kDeviceKeyMissing>();
 uint8_t key[32]={};
 for(auto status:{PHI_CORE_OK,PHI_CORE_UNKNOWN_EFFECT,PHI_CORE_INVALID_ARGUMENT,PHI_CORE_BUSY}){
   effect_status=status;
   const auto expected=status==PHI_CORE_OK ? AccountRuntime::EffectResult::kAccepted :
       status==PHI_CORE_UNKNOWN_EFFECT ? AccountRuntime::EffectResult::kExpired : AccountRuntime::EffectResult::kFailed;
   assert(r.TryCompleteEffect(answer)==expected);
   assert(r.TryCompleteDeviceKey(*answer.token,key)==expected);
   assert(r.open() && !weak.expired());
 }
 assert(effects==8);
 assert(r.TryCompleteEffect({})==AccountRuntime::EffectResult::kFailed && effects==8);
 assert(r.TryCompleteDeviceKey(*answer.token,{key,31})==AccountRuntime::EffectResult::kFailed && effects==8);
 std::optional<host::Event> event; assert(!r.Poll(&event) && !event);
 assert(!r.Close(0,&result));assert(r.open()&&!weak.expired()&&!result);
 host::Submission read; read.work=host::ReadSnapshot{host::Family::kSpaces};
 uint64_t ticket=99;assert(!r.Submit(read,&ticket)&&ticket==0);
 assert(r.Close(0,&result));assert(!r.open()&&weak.expired());
 assert(result && result->report==host::CloseReport::kClean);assert(begins==1&&joins==2&&frees==5);
 assert(r.Close(0,&result));assert(begins==1&&joins==2);
 host::Effect effect; effect.kind.emplace<host::Effect::kReadDeviceKey>();
 assert(DeclinedEffect(effect).result.index()==host::EffectCompletion::kDeviceKeyUnavailable);
 AccountRuntime invalid({Info,Open,Poll,Submit,Complete,Begin,Join,Free});
 assert(invalid.Open(host::OpenRequest{"synthetic","test","C:/test","data.sqlite",true},std::make_shared<int>(1)));
 terminal[1]=99; joins=1;
 assert(!invalid.Close(0,&result) && !invalid.open() && !result);
 assert(!invalid.Close(0,&result)); // A retry cannot erase an invalid terminal report.
}
