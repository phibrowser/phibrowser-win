// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_guest_transfer_win.h"
#include <windows.h>
#include <cstdint>
#include <vector>
namespace phi_client::data_core {
namespace {
struct Handle { HANDLE h; explicit Handle(HANDLE v):h(v){} ~Handle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);} Handle(const Handle&)=delete; };
constexpr size_t kMaxRecord=100000;
std::string Pack(const char* magic,const std::vector<std::string>& fields) {
  std::string out(magic);
  for(const auto& field:fields){if(field.size()>16384)return {};uint32_t n=static_cast<uint32_t>(field.size());for(int j=0;j<4;++j)out.push_back(static_cast<char>(n>>(j*8)));out+=field;}
  return out.size()<=kMaxRecord?out:std::string();
}
bool Unpack(const std::string& bytes,const char* magic,size_t count,std::vector<std::string>* fields) {
  const std::string prefix(magic);if(!bytes.starts_with(prefix))return false;
  size_t at=prefix.size();fields->clear();
  for(size_t j=0;j<count;++j){if(bytes.size()-at<4)return false;uint32_t n=0;for(int k=0;k<4;++k)n|=uint32_t(static_cast<unsigned char>(bytes[at++]))<<(8*k);if(n>16384 || n>bytes.size()-at)return false;fields->push_back(bytes.substr(at,n));at+=n;}
  return at==bytes.size();
}
std::vector<std::string> Fields(const GuestTransferIntent& i){return {i.operation,i.source_store,i.source_snapshot,i.destination_account,i.destination_store};}
GuestTransferIntent Intent(const std::vector<std::string>& f){return {f[0],f[1],f[2],f[3],f[4]};}
bool PlainFile(HANDLE h) {BY_HANDLE_FILE_INFORMATION i{};return GetFileInformationByHandle(h,&i) && !(i.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) && i.nNumberOfLinks==1;}
}
struct WindowsGuestTransferJournal::Impl {
  std::wstring dir;
  std::vector<std::unique_ptr<Handle>> ancestors;
  std::unique_ptr<Handle> lock;
  bool FlushDir(){return FlushFileBuffers(ancestors.back()->h)!=0;}
  State Read(const wchar_t* name,std::string* out){
    // An interrupted creator may have left a complete-looking record without
    // completing its flush. Adopt it only after flushing both the file and its
    // directory; read-only or unsupported storage stays blocked.
    Handle f(CreateFileW((dir+L"\\"+name).c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(f.h==INVALID_HANDLE_VALUE){DWORD e=GetLastError();return e==ERROR_FILE_NOT_FOUND?State::kAbsent:State::kError;}
    LARGE_INTEGER size{};if(!PlainFile(f.h) || !GetFileSizeEx(f.h,&size) || size.QuadPart<=0 || size.QuadPart>kMaxRecord)return State::kError;
    std::string bytes(static_cast<size_t>(size.QuadPart),'\0');DWORD n=0;
    if(!ReadFile(f.h,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr) || n!=bytes.size() || !FlushFileBuffers(f.h) || !FlushDir())return State::kError;
    *out=std::move(bytes);return State::kPresent;
  }
  bool Create(const wchar_t* name,const std::string& bytes){
    if(bytes.empty())return false;
    Handle f(CreateFileW((dir+L"\\"+name).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
    DWORD n=0;return f.h!=INVALID_HANDLE_VALUE && PlainFile(f.h) && WriteFile(f.h,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr) && n==bytes.size() && FlushFileBuffers(f.h) && FlushDir();
  }
};
WindowsGuestTransferJournal::WindowsGuestTransferJournal(std::unique_ptr<Impl> p):impl_(std::move(p)){}
WindowsGuestTransferJournal::~WindowsGuestTransferJournal()=default;
std::unique_ptr<WindowsGuestTransferJournal> WindowsGuestTransferJournal::Open(const std::wstring& dir){
  if(dir.size()<4 || !((dir[0]>=L'A' && dir[0]<=L'Z')||(dir[0]>=L'a' && dir[0]<=L'z')) || dir[1]!=L':' || dir[2]!=L'\\' || dir.find_first_of(L"/:",2)!=std::wstring::npos || dir.find(L'\0')!=std::wstring::npos || dir.back()==L'\\')return {};
  if(GetDriveTypeW(dir.substr(0,3).c_str())!=DRIVE_FIXED)return {};
  auto p=std::make_unique<Impl>();p->dir=dir;
  for(size_t end=3;end<=dir.size();++end)if(end==3 || end==dir.size() || dir[end]==L'\\'){
    if(end>3){size_t start=dir.rfind(L'\\',end-1)+1;auto component=dir.substr(start,end-start);if(component.empty() || component==L"." || component==L".." || component.back()==L'.' || component.back()==L' ' || component.find_first_of(L"<>\"|?*")!=std::wstring::npos)return {};}
    auto h=std::make_unique<Handle>(CreateFileW(dir.substr(0,end).c_str(),GENERIC_READ|(end==dir.size()?GENERIC_WRITE:0),FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};if(h->h==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h->h,&info) || !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return {};
    p->ancestors.push_back(std::move(h));
  }
  p->lock=std::make_unique<Handle>(CreateFileW((dir+L"\\guest-transfer.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
  if(p->lock->h==INVALID_HANDLE_VALUE || !PlainFile(p->lock->h) || !FlushFileBuffers(p->lock->h) || !p->FlushDir())return {};
  return std::unique_ptr<WindowsGuestTransferJournal>(new WindowsGuestTransferJournal(std::move(p)));
}
GuestTransferJournal::State WindowsGuestTransferJournal::ReadIntent(GuestTransferIntent* out){
  if(!out)return State::kError;std::string bytes;auto state=impl_->Read(L"guest-transfer.intent",&bytes);if(state!=State::kPresent)return state;
  std::vector<std::string> f;if(!Unpack(bytes,"PHIGUESTI1",5,&f))return State::kError;*out=Intent(f);return state;
}
GuestTransferJournal::State WindowsGuestTransferJournal::ReadReceipt(GuestTransferReceipt* out){
  if(!out)return State::kError;std::string bytes;auto state=impl_->Read(L"guest-transfer.receipt",&bytes);if(state!=State::kPresent)return state;
  std::vector<std::string> f;if(!Unpack(bytes,"PHIGUESTR1",6,&f))return State::kError;*out={Intent(f),f[5]};return state;
}
bool WindowsGuestTransferJournal::CreateIntent(const GuestTransferIntent& i){return impl_->Create(L"guest-transfer.intent",Pack("PHIGUESTI1",Fields(i)));}
bool WindowsGuestTransferJournal::CreateReceipt(const GuestTransferReceipt& r){auto f=Fields(r.intent);f.push_back(r.import_token);return impl_->Create(L"guest-transfer.receipt",Pack("PHIGUESTR1",f));}
}
