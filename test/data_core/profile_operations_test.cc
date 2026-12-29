#include "client/phi_data_core_profile_operations.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
using namespace phi_client::data_core;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
struct Native:ProfileOperationBackend {
 std::string file;bool crash=false;int dispatched=0,looked=0;
 std::optional<ProfileReceipt> Lookup(const ProfileOperation& op) override {++looked;std::ifstream in(file);std::string name;std::getline(in,name);if(name!=op.name)return {};return ProfileReceipt{op.kind==ProfileOperation::Kind::kCreate?"Profile 9":op.profile,"physical-9",name};}
 std::optional<ProfileReceipt> Dispatch(const ProfileOperation& op) override {++dispatched;HANDLE f=CreateFileA(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH,nullptr);CHECK(f!=INVALID_HANDLE_VALUE);DWORD n;CHECK(WriteFile(f,op.name.data(),static_cast<DWORD>(op.name.size()),&n,nullptr)&&n==op.name.size()&&FlushFileBuffers(f));CloseHandle(f);if(crash)ExitProcess(77);return Lookup(op);}
};
int main(int argc,char**argv){CHECK(argc==3);std::string path=argv[1],mode=argv[2];std::wstring dir(path.begin(),path.end());
 ProfileOperation op{ProfileOperation::Kind::kCreate,"synthetic|account",std::string(16,'c'),{}, {},"Created"};Native n;n.file=path+"\\native-create";
 if(mode=="crash"){CHECK(CreateDirectoryW(dir.c_str(),nullptr));n.crash=true;CHECK(!RunProfileOperation(dir,op,true,n));RunProfileOperation(dir,op,false,n);CHECK(false);}
 CHECK(mode=="recover");auto result=RunProfileOperation(dir,op,false,n);CHECK(result && result->profile=="Profile 9" && n.dispatched==0 && n.looked==1);
 CHECK(RunProfileOperation(dir,op,true,n)==result && n.looked==1);
 auto changed=op;changed.account="another";CHECK(!RunProfileOperation(dir,changed,false,n));changed=op;changed.name="Other";CHECK(!RunProfileOperation(dir,changed,false,n));
 op={ProfileOperation::Kind::kRename,"synthetic|account",std::string(16,'r'),"Profile 9","physical-9","Renamed"};n.file=path+"\\native-rename";
 CHECK(RunProfileOperation(dir,op,false,n));CHECK(n.dispatched==1);CHECK(RunProfileOperation(dir,op,false,n));CHECK(n.dispatched==1);
 op.incarnation="replacement-profile";CHECK(!RunProfileOperation(dir,op,false,n));
 // A torn receipt cannot become permission for another native dispatch.
 std::string stem=path+"\\";for(int i=0;i<16;++i)stem+="72";
 {std::ofstream f(stem+".receipt",std::ios::binary|std::ios::trunc);f<<"torn";}
 op.incarnation="physical-9";CHECK(!RunProfileOperation(dir,op,false,n));CHECK(n.dispatched==1);
 std::puts("PASS durable dispatch: process interruption recovered by operation lookup, no duplicate create/rename, account/name/incarnation conflicts and torn receipt refused");
}
