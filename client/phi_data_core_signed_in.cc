// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_signed_in.h"
#if defined(_WIN32)
#include <windows.h>
#include <dpapi.h>
#include <array>
#include <vector>
namespace phi_client::data_core {
namespace {
struct File {HANDLE h;~File(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}};
// Secret reads are deliberately bounded/read-only and never invoke the legacy
// LoadOrCreate path: its absence branch would create a replacement key.
bool PlainKeyParent(const std::wstring& p) {
  if(p.size()<4 || p[1]!=L':' || p[2]!=L'\\' || p.find(L':',2)!=std::wstring::npos)return false;
  for(size_t i=3;i<p.size();++i)if(p[i]==L'\\') {
    auto a=GetFileAttributesW(p.substr(0,i).c_str());
    if(a==INVALID_FILE_ATTRIBUTES || !(a&FILE_ATTRIBUTE_DIRECTORY) || (a&FILE_ATTRIBUTE_REPARSE_POINT))return false;
  }
  return true;
}
}
bool SignedInEffects::ReadKey(AccountRuntime& runtime,const host::Effect& effect) {
  auto unavailable=[&]{return runtime.TryCompleteEffect(DeclinedEffect(effect))!=AccountRuntime::EffectResult::kFailed;};
  if(!effect.token || !PlainKeyParent(device_key_))return unavailable();
  File file{CreateFileW(device_key_.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr)};
  if(file.h==INVALID_HANDLE_VALUE) {
    if(GetLastError()!=ERROR_FILE_NOT_FOUND)return unavailable();
    host::EffectCompletion answer;answer.token=effect.token;answer.result.emplace<host::EffectCompletion::kDeviceKeyMissing>();
    return runtime.TryCompleteEffect(answer)!=AccountRuntime::EffectResult::kFailed;
  }
  BY_HANDLE_FILE_INFORMATION info;LARGE_INTEGER size;
  if(!GetFileInformationByHandle(file.h,&info) || (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
      !GetFileSizeEx(file.h,&size) || size.QuadPart<=0 || size.QuadPart>65536)return unavailable();
  std::vector<uint8_t> blob(static_cast<size_t>(size.QuadPart));DWORD read;
  if(!ReadFile(file.h,blob.data(),static_cast<DWORD>(blob.size()),&read,nullptr) || read!=blob.size())return unavailable();
  DATA_BLOB in{static_cast<DWORD>(blob.size()),blob.data()},plain{};
  if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain))return unavailable();
  bool result=plain.cbData==32 && plain.pbData && runtime.TryCompleteDeviceKey(*effect.token,{plain.pbData,plain.cbData})!=AccountRuntime::EffectResult::kFailed;
  const bool valid=plain.cbData==32 && plain.pbData;
  if(plain.pbData){SecureZeroMemory(plain.pbData,plain.cbData);LocalFree(plain.pbData);}
  return valid?result:unavailable();
}
bool SignedInEffects::Handle(AccountRuntime& runtime,const host::Effect& effect) {
  if(!effect.token)return false;
  if(effect.kind.index()==host::Effect::kReadDeviceKey)return ReadKey(runtime,effect);
  if(auto* request=std::get_if<host::Effect::kHttp>(&effect.kind)) {
    // No authority/scheme override, CRLF, traversal or fragment can reach an
    // authenticated transport. Core-generated paths are canonical ASCII.
    const auto& p=request->path;
    if(!http_ || p.empty() || p[0]!='/' || p.starts_with("//") || p.find("..")!=std::string::npos ||
        p.find_first_of("\\\r\n#")!=std::string::npos || p.find('\0')!=std::string::npos)
      return runtime.TryCompleteEffect(DeclinedEffect(effect))!=AccountRuntime::EffectResult::kFailed;
    host::EffectCompletion answer;answer.token=effect.token;answer.result=http_(*request);
    return runtime.TryCompleteEffect(answer)!=AccountRuntime::EffectResult::kFailed;
  }
  if(effect.kind.index()==host::Effect::kObserveProfiles && profiles_) {
    auto profiles=profiles_();
    if(profiles) {
      host::EffectCompletion answer;answer.token=effect.token;
      answer.result.emplace<host::EffectCompletion::kProfiles>().kind.emplace<host::NativeProfileList::kObserved>().profiles=std::move(*profiles);
      return runtime.TryCompleteEffect(answer)!=AccountRuntime::EffectResult::kFailed;
    }
  }
  if(native_ && native_(effect))return true;
  return runtime.TryCompleteEffect(DeclinedEffect(effect))!=AccountRuntime::EffectResult::kFailed;
}
}
#endif
