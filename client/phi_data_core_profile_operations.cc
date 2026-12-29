// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_profile_operations.h"
#if defined(_WIN32)
#include <windows.h>
#include <array>
#include <vector>
namespace phi_client::data_core {
namespace {
struct File { HANDLE h=INVALID_HANDLE_VALUE; ~File(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);} };
constexpr size_t kLimit=128*1024;
std::string Pack(const std::vector<std::string>& values) {
  std::string out="PHIPROFILE1";
  for(const auto& s:values){uint32_t n=static_cast<uint32_t>(s.size());for(int i=0;i<4;++i)out.push_back(static_cast<char>(n>>(i*8)));out+=s;}
  return out;
}
std::optional<std::vector<std::string>> Unpack(const std::string& bytes,size_t count){
  if(!bytes.starts_with("PHIPROFILE1"))return {};
  size_t at=11;std::vector<std::string> values;
  while(values.size()<count){if(bytes.size()-at<4)return {};uint32_t n=0;for(int i=0;i<4;++i)n|=static_cast<uint32_t>(static_cast<unsigned char>(bytes[at++]))<<(8*i);
    if(n>bytes.size()-at)return {};values.push_back(bytes.substr(at,n));at+=n;}
  if(at!=bytes.size())return {};return values;
}
bool PlainDirectory(const std::wstring& path){
  if(path.size()<4 || path[1]!=L':' || path[2]!=L'\\' || path.find(L':',2)!=std::wstring::npos || path.find(L'/')!=std::wstring::npos)return false;
  for(size_t i=3;i<=path.size();++i)if(i==path.size() || path[i]==L'\\'){
    const auto part=path.substr(0,i);auto attr=GetFileAttributesW(part.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY) || (attr&FILE_ATTRIBUTE_REPARSE_POINT))return false;
  }
  return path.find(L"\\.\\")==std::wstring::npos && path.find(L"\\..") ==std::wstring::npos;
}
std::optional<std::string> Read(const std::wstring& path){
  File f{CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
  BY_HANDLE_FILE_INFORMATION info;LARGE_INTEGER n;
  if(f.h==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(f.h,&info) ||
     (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) || !GetFileSizeEx(f.h,&n) || n.QuadPart<0 || n.QuadPart>kLimit)return {};
  std::string bytes(static_cast<size_t>(n.QuadPart),0);DWORD got;
  if(!ReadFile(f.h,bytes.data(),static_cast<DWORD>(bytes.size()),&got,nullptr) || got!=bytes.size())return {};return bytes;
}
bool WriteNew(const std::wstring& path,const std::string& bytes){
  File f{CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH,nullptr)};DWORD n;
  return f.h!=INVALID_HANDLE_VALUE && WriteFile(f.h,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr) && n==bytes.size() && FlushFileBuffers(f.h);
}
bool Valid(const ProfileOperation& op,const ProfileReceipt& receipt){
  if(receipt.profile.empty() || receipt.incarnation.empty() || receipt.name!=op.name)return false;
  if(receipt.profile=="." || receipt.profile==".." || receipt.profile.find_first_of("\\/:")!=std::string::npos || receipt.profile.find('\0')!=std::string::npos)return false;
  return op.kind==ProfileOperation::Kind::kCreate || (op.profile==receipt.profile && op.incarnation==receipt.incarnation);
}
}
std::optional<ProfileReceipt> RunProfileOperation(const std::wstring& dir,
    const ProfileOperation& op,bool lookup,ProfileOperationBackend& backend){
  if(!PlainDirectory(dir) || op.account.empty() || op.operation.size()!=16 || op.name.empty() ||
      op.name.find('\0')!=std::string::npos || (op.kind!=ProfileOperation::Kind::kCreate && op.kind!=ProfileOperation::Kind::kRename) ||
      (op.kind==ProfileOperation::Kind::kRename && (op.profile.empty() || op.incarnation.empty())) ||
      (op.kind==ProfileOperation::Kind::kCreate && (!op.profile.empty() || !op.incarnation.empty())))return {};
  if(op.account.size()>16384 || op.profile.size()>16384 || op.incarnation.size()>16384 || op.name.size()>16384)return {};
  const auto input=Pack({op.kind==ProfileOperation::Kind::kCreate?"create":"rename",op.account,op.operation,op.profile,op.incarnation,op.name});
  if(input.size()>kLimit)return {};
  // Deny parallel callers even if a caller accidentally shares its lease.
  File lock{CreateFileW((dir+L"\\profile-operations.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
  BY_HANDLE_FILE_INFORMATION lock_info;
  if(lock.h==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(lock.h,&lock_info) || (lock_info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return {};
  std::wstring stem=dir+L"\\";constexpr wchar_t hex[]=L"0123456789abcdef";
  for(unsigned char c:op.operation){stem+=hex[c>>4];stem+=hex[c&15];}
  const auto intent=stem+L".intent",receipt_file=stem+L".receipt";
  auto recorded=Read(intent);
  bool fresh=false;
  if(!recorded){
    if(lookup || GetFileAttributesW(intent.c_str())!=INVALID_FILE_ATTRIBUTES || GetFileAttributesW(receipt_file.c_str())!=INVALID_FILE_ATTRIBUTES)return {};
    if(!WriteNew(intent,input))return {};
    fresh=true;
  } else if(*recorded!=input)return {};
  if(auto bytes=Read(receipt_file)){
    auto fields=Unpack(*bytes,4);if(!fields || (*fields)[0]!=input)return {};
    ProfileReceipt r{(*fields)[1],(*fields)[2],(*fields)[3]};return Valid(op,r)?std::optional(r):std::nullopt;
  }
  if(GetFileAttributesW(receipt_file.c_str())!=INVALID_FILE_ATTRIBUTES)return {};
  // The intent is also the dispatch barrier: a crash immediately after it is
  // deliberately unknown. Only the backend's operation lookup may settle it.
  auto receipt=fresh?backend.Dispatch(op):backend.Lookup(op);
  if(!receipt || receipt->profile.size()>16384 || receipt->incarnation.size()>16384 || receipt->name.size()>16384 || !Valid(op,*receipt))return {};
  auto bytes=Pack({input,receipt->profile,receipt->incarnation,receipt->name});
  if(bytes.size()>kLimit || !WriteNew(receipt_file,bytes))return {};
  return receipt;
}
}
#endif
