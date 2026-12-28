// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_startup_fence.h"
#include <cstdlib>
#include <vector>
#include <memory>
namespace phi_client::data_core {
namespace {
bool Root(const std::wstring& input,std::wstring* output){
 if(input.size()<3 || input[1]!=L':' || input[2]!=L'\\' || input.find(L':',2)!=std::wstring::npos || input.find(L'\0')!=std::wstring::npos)return false;
 const DWORD n=GetFullPathNameW(input.c_str(),0,nullptr,nullptr);if(!n || n>32768)return false;
 std::vector<wchar_t> buffer(n);const DWORD used=GetFullPathNameW(input.c_str(),n,buffer.data(),nullptr);if(!used || used>=n)return false;
 output->assign(buffer.data(),used);while(output->size()>3 && output->back()==L'\\')output->pop_back();
 if(GetDriveTypeW(output->substr(0,3).c_str())!=DRIVE_FIXED)return false;
 for(size_t i=3;i<=output->size();++i)if(i==output->size() || (*output)[i]==L'\\'){
  const DWORD a=GetFileAttributesW(output->substr(0,i).c_str());
  if(a==INVALID_FILE_ATTRIBUTES || !(a&FILE_ATTRIBUTE_DIRECTORY) || (a&FILE_ATTRIBUTE_REPARSE_POINT))return false;
 }
 return true;
}
HWND Singleton(const std::wstring& root){return FindWindowExW(HWND_MESSAGE,nullptr,L"Chrome_MessageWindow",root.c_str());}
// No CREATE_ALWAYS: preserve even an abandoned lockfile byte for byte.
HANDLE Probe(const std::wstring& root){return CreateFileW((root+L"\\lockfile").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);}
}
ChromiumStartupFence::~ChromiumStartupFence(){
 if(mutex_){if(thread_!=GetCurrentThreadId() || !ReleaseMutex(mutex_))std::abort();CloseHandle(mutex_);}
}
bool ChromiumStartupFence::Acquire(const std::wstring& user_data){
 if(mutex_)return false;
 std::wstring root;if(!Root(user_data,&root))return false;
 HANDLE mutex=CreateMutexW(nullptr,FALSE,L"Local\\ChromeProcessSingletonStartup!");if(!mutex)return false;
 const DWORD waited=WaitForSingleObject(mutex,0);
 if(waited!=WAIT_OBJECT_0 && waited!=WAIT_ABANDONED){CloseHandle(mutex);return false;}
 auto refuse=[&]{ReleaseMutex(mutex);CloseHandle(mutex);return false;};
 if(Singleton(root))return refuse();
 HANDLE file=Probe(root);
 if(file==INVALID_HANDLE_VALUE){if(GetLastError()!=ERROR_FILE_NOT_FOUND)return refuse();}
 else{
  BY_HANDLE_FILE_INFORMATION info{};const bool plain=GetFileInformationByHandle(file,&info) && !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));CloseHandle(file);if(!plain)return refuse();
 }
 // Recheck the path after acquiring ownership. New same-machine Chromium
 // startups now wait on this mutex until the real singleton has taken over.
 std::wstring checked;if(!Root(user_data,&checked) || checked!=root || Singleton(root))return refuse();
 mutex_=mutex;thread_=GetCurrentThreadId();root_=std::move(root);return true;
}
bool ChromiumStartupFence::CompleteNativeHandoff(){
 if(!mutex_ || thread_!=GetCurrentThreadId())return false;
 HWND window=Singleton(root_);DWORD process=0;
 if(!window || !GetWindowThreadProcessId(window,&process) || process!=GetCurrentProcessId())return false;
 HANDLE probe=Probe(root_);if(probe!=INVALID_HANDLE_VALUE){CloseHandle(probe);return false;}
 if(GetLastError()!=ERROR_SHARING_VIOLATION)return false;
 if(!ReleaseMutex(mutex_))return false;CloseHandle(mutex_);mutex_=nullptr;thread_=0;root_.clear();return true;
}
namespace { ChromiumStartupFence* production_fence=nullptr; }
void AbortProductionStartupFence() {
  delete production_fence;
  production_fence = nullptr;
}
bool ProductionStartupFenceHeld(){return production_fence && production_fence->held();}
bool AcquireProductionStartupFence(const std::wstring& user_data){
 if(production_fence)return false;
 auto fence=std::make_unique<ChromiumStartupFence>();if(!fence->Acquire(user_data))return false;
 production_fence=fence.release();return true;
}
bool CompleteProductionStartupHandoff(){
 if(!production_fence)return true;
 if(!production_fence->CompleteNativeHandoff())return false;
 delete production_fence;production_fence=nullptr;return true;
}

}
