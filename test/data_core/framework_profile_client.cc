// Isolated real-browser ABI test. Never installed as a production client.
#include <windows.h>
#include <string>
#include "client/phi_data_core_startup_fence.h"
#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"
namespace {
std::wstring root;
std::string phase;
[[noreturn]] void Interrupt(UINT code) {
  // This witness models power loss after a durable callback. ExitProcess runs
  // DLL teardown, which is neither an interruption nor safe inside a framework
  // callback. Kill this disposable process without running DLL destructors.
  TerminateProcess(GetCurrentProcess(),code);
  for(;;) Sleep(INFINITE);
}
void Record(const char* line) {
  auto path=root+L"\\native-test.log";
  HANDLE file=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,FILE_FLAG_WRITE_THROUGH,nullptr);
  if(file==INVALID_HANDLE_VALUE)Interrupt(81);DWORD n;
  std::string bytes=std::string(line)+"\r\n";
  if(!WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr)||n!=bytes.size()||!FlushFileBuffers(file))Interrupt(82);
  CloseHandle(file);
}
struct Delegate:phi_framework::PhiFrameworkDelegate {
 phi_framework::PhiFramework* framework=nullptr;
 std::string creation_identity;
 void Send(uint64_t id,const char* kind,const char* op,const char* name,bool lookup) {
  std::string json="{\"account\":\"synthetic|native\",\"store\":\"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee\",\"kind\":\""+std::string(kind)+"\",\"operation\":\""+op+"\",\"name\":\""+name+"\",\"lookup\":"+(lookup?"true":"false")+",\"profile\":\"Profile Core cccccccccccccccccccccccccccccccc\",\"incarnation\":\"\"}";
  framework->CoreProfileOperation(id,json.c_str());
 }
 void OnFrameworkReady(phi_framework::PhiFramework* f,const char*) override {
  if(!phi_client::data_core::CompleteProductionStartupHandoff()){Record("FAIL native singleton handoff");Interrupt(89);}
  framework=f;Record("PASS real Chromium startup handoff");Record("ready");
  Send(1,"create","cccccccccccccccccccccccccccccccc","Native synthetic",phase!="create");
 }
 void OnCoreProfileOperation(uint64_t id,const char* json) override {
  Record(json);
  if(!json || std::string(json).find("\"status\":\"completed\"")==std::string::npos)Interrupt(83);
  if(id==1){
    const std::string text=json;const auto begin=text.find("\"incarnation\":\"");
    if(begin==std::string::npos)Interrupt(87);creation_identity=text.substr(begin+15,64);
    Send(3,"observe","00000000000000000000000000000000","observe",true);return;
  }
  if(id==3){
    if(std::string(json).find(creation_identity)==std::string::npos)Interrupt(88);
    Record("PASS native observation matches durable creation incarnation");
    if(phase=="create"){Record("PASS create durable callback; interrupt before core receipt");Interrupt(77);}
    Send(2,"rename","dddddddddddddddddddddddddddddddd","Renamed synthetic",phase!="rename");return;
  }
  if(id==2 && phase=="rename"){Record("PASS rename durable callback; interrupt before core receipt");Interrupt(78);}
  if(id==2){Record("PASS restarted create and rename lookups after later native edit");Interrupt(0);}
  Interrupt(84);
 }
};
}
extern "C" __declspec(dllexport) uint32_t PhiClientAbiVersion(){return phi_framework::kPhiFrameworkAbiVersion;}
extern "C" __declspec(dllexport) void PhiClientInitialize(const wchar_t* path){
 root=path?path:L"";
 if(root.find(L"C:\\phi-cu-native-framework-")!=0)Interrupt(85);
 if(!phi_client::data_core::AcquireProductionStartupFence(root))Interrupt(90);
 wchar_t mode[32]={};GetEnvironmentVariableW(L"PHI_NATIVE_TEST_PHASE",mode,32);
 std::wstring wmode=mode;phase=std::string(wmode.begin(),wmode.end());
 if(phase!="create" && phase!="rename" && phase!="replay")Interrupt(86);
}
extern "C" __declspec(dllexport) phi_framework::PhiFrameworkDelegate* PhiClientCreateDelegate(){return new Delegate;}
extern "C" __declspec(dllexport) const char* PhiClientStartupProfile(){return "Default";}
extern "C" __declspec(dllexport) const char* PhiClientSyncServerUrl(){return "http://127.0.0.1:9";}
