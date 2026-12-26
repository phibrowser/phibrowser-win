#include "client/phi_data_core_guest_transfer_win.h"
#include <windows.h>
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
struct Backend : GuestTransferBackend {
 int dispatched=0, looked=0; std::optional<GuestTransferReceipt> answer;
 std::optional<GuestTransferReceipt> Dispatch(const GuestTransferIntent&) override {++dispatched;return answer;}
 std::optional<GuestTransferReceipt> Lookup(const GuestTransferIntent&) override {++looked;return answer;}
};
void Write(const std::wstring& path,const char* bytes){HANDLE h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);assert(h!=INVALID_HANDLE_VALUE);DWORD n;assert(WriteFile(h,bytes,static_cast<DWORD>(strlen(bytes)),&n,nullptr));assert(FlushFileBuffers(h));CloseHandle(h);}
int wmain(int argc,wchar_t** argv){
 assert(argc==2);std::wstring root=argv[1];assert(CreateDirectoryW(root.c_str(),nullptr));
 GuestTransferIntent i{std::string(16,'o'),"guest","snapshot","account","account-store"};GuestTransferReceipt r{i,"proof"};
 auto fresh=root+L"\\fresh";assert(CreateDirectoryW(fresh.c_str(),nullptr));
 {auto j=WindowsGuestTransferJournal::Open(fresh);assert(j);assert(!WindowsGuestTransferJournal::Open(fresh));Backend b;assert(!RunGuestTransfer(i,*j,b));assert(b.dispatched==1);}
 {auto j=WindowsGuestTransferJournal::Open(fresh);assert(j);Backend b;b.answer=r;assert(RunGuestTransfer(i,*j,b)==r);assert(!b.dispatched && b.looked==1);auto changed=i;changed.destination_account="other";assert(!RunGuestTransfer(changed,*j,b));assert(!j->CreateIntent(changed));assert(!j->CreateReceipt(r));}
 {auto j=WindowsGuestTransferJournal::Open(fresh);Backend b;b.answer=r;assert(RunGuestTransfer(i,*j,b)==r);assert(!b.dispatched && b.looked==1);}
 // A well-formed but altered receipt must not become evidence of an import.
 {HANDLE h=CreateFileW((fresh+L"\\guest-transfer.receipt").c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);assert(h!=INVALID_HANDLE_VALUE);LARGE_INTEGER offset{};offset.QuadPart=-1;assert(SetFilePointerEx(h,offset,nullptr,FILE_END));DWORD n=0;assert(WriteFile(h,"X",1,&n,nullptr) && n==1 && FlushFileBuffers(h));CloseHandle(h);}
 {auto j=WindowsGuestTransferJournal::Open(fresh);assert(j);Backend b;b.answer=r;assert(!RunGuestTransfer(i,*j,b));assert(!b.dispatched && b.looked==1);}
 auto torn=root+L"\\torn";assert(CreateDirectoryW(torn.c_str(),nullptr));Write(torn+L"\\guest-transfer.intent","PHIGUESTI1\x01");
 {auto j=WindowsGuestTransferJournal::Open(torn);assert(j);Backend b;assert(!RunGuestTransfer(i,*j,b));assert(!b.dispatched && !b.looked);}
 auto orphan=root+L"\\orphan";assert(CreateDirectoryW(orphan.c_str(),nullptr));Write(orphan+L"\\guest-transfer.receipt","partial");
 {auto j=WindowsGuestTransferJournal::Open(orphan);assert(j);Backend b;assert(!RunGuestTransfer(i,*j,b));assert(!b.dispatched);}
 auto readonly=root+L"\\readonly";assert(CreateDirectoryW(readonly.c_str(),nullptr));
 {auto j=WindowsGuestTransferJournal::Open(readonly);assert(j && j->CreateIntent(i));}
 const auto ro_intent=readonly+L"\\guest-transfer.intent";assert(SetFileAttributesW(ro_intent.c_str(),FILE_ATTRIBUTE_READONLY));
 {auto j=WindowsGuestTransferJournal::Open(readonly);assert(j);GuestTransferIntent value;assert(j->ReadIntent(&value)==GuestTransferJournal::State::kError);Backend b;assert(!RunGuestTransfer(i,*j,b));assert(!b.dispatched && !b.looked);}
 assert(SetFileAttributesW(ro_intent.c_str(),FILE_ATTRIBUTE_NORMAL));
 assert(!WindowsGuestTransferJournal::Open(root+L"\\..\\unsafe"));
 std::puts("PASS Windows guest transfer durable journal");
}
