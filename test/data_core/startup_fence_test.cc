#include "client/phi_data_core_startup_fence.h"
#include <filesystem>
#include <fstream>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace phi_client::data_core;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(int argc,char** argv){
 if(argc==2 && std::strcmp(argv[1],"--abandon")==0){
  auto owned=CreateMutexW(nullptr,FALSE,L"Local\\ChromeProcessSingletonStartup!");CHECK(owned && WaitForSingleObject(owned,5000)==WAIT_OBJECT_0);
  ExitProcess(77); // Deliberate interruption while the startup mutex is owned.
 }
 const auto root=std::filesystem::current_path()/"startup-data";CHECK(std::filesystem::create_directory(root));
 const auto lock=root/"lockfile";{std::ofstream f(lock);f<<"retained stale lock evidence";}
 auto native=CreateFileW(lock.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);CHECK(native!=INVALID_HANDLE_VALUE);
 {ChromiumStartupFence busy;CHECK(!busy.Acquire(root.wstring()));}CloseHandle(native);
 ChromiumStartupFence fence;CHECK(fence.Acquire(root.wstring()));CHECK(!fence.CompleteNativeHandoff());CHECK(fence.held());
 bool blocked=false;std::thread other([&]{ChromiumStartupFence second;blocked=!second.Acquire(root.wstring());});other.join();CHECK(blocked);
 // Chromium recursively enters the same mutex on its startup/UI thread,
 // creates the lockfile and then its exact message-only singleton window.
 auto mutex=CreateMutexW(nullptr,FALSE,L"Local\\ChromeProcessSingletonStartup!");CHECK(mutex && WaitForSingleObject(mutex,0)==WAIT_OBJECT_0);
 native=CreateFileW(lock.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);CHECK(native!=INVALID_HANDLE_VALUE);
 WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"Chrome_MessageWindow";CHECK(RegisterClassW(&wc));
 auto window=CreateWindowExW(0,wc.lpszClassName,root.c_str(),0,0,0,0,0,HWND_MESSAGE,nullptr,wc.hInstance,nullptr);CHECK(window);CHECK(ReleaseMutex(mutex));CloseHandle(mutex);
 bool wrong_thread=true;std::thread wrong([&]{wrong_thread=fence.CompleteNativeHandoff();});wrong.join();CHECK(!wrong_thread && fence.held());
 CHECK(fence.CompleteNativeHandoff() && !fence.held());{ChromiumStartupFence old;CHECK(!old.Acquire(root.wstring()));}
 DestroyWindow(window);CloseHandle(native);UnregisterClassW(wc.lpszClassName,wc.hInstance);
 {ChromiumStartupFence next;CHECK(next.Acquire(root.wstring()));}
 // Keep one handle to the kernel object while the disposable child dies as
 // owner; the next acquisition must recover WAIT_ABANDONED and recheck files.
 auto retained=CreateMutexW(nullptr,FALSE,L"Local\\ChromeProcessSingletonStartup!");CHECK(retained);
 std::wstring exe(32768,L'\0');exe.resize(GetModuleFileNameW(nullptr,exe.data(),static_cast<DWORD>(exe.size())));
 std::wstring command=L"\""+exe+L"\" --abandon";STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION child{};
 CHECK(CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&child));CHECK(WaitForSingleObject(child.hProcess,10000)==WAIT_OBJECT_0);DWORD code=0;CHECK(GetExitCodeProcess(child.hProcess,&code) && code==77);CloseHandle(child.hThread);CloseHandle(child.hProcess);
 {ChromiumStartupFence recovered;CHECK(recovered.Acquire(root.wstring()));}CloseHandle(retained);
 std::ifstream f(lock);std::string bytes((std::istreambuf_iterator<char>(f)),{});CHECK(bytes=="retained stale lock evidence");
 {ChromiumStartupFence invalid;CHECK(!invalid.Acquire(root.wstring()+L":alternate"));CHECK(!invalid.Acquire((root/"missing").wstring()));}
 std::puts("PASS startup fence: old native lock refusal, competing startup exclusion, same-thread Chromium mutex handoff, singleton ownership, failed handoff retention, unchanged stale lockfile");
}
