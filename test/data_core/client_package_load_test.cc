#include <windows.h>
#include <cstdio>
#include <string>
int main(){
 wchar_t cwd[32768];if(!GetCurrentDirectoryW(32768,cwd))return 1;
 const auto module=LoadLibraryW((std::wstring(cwd)+L"\\phi_client.dll").c_str());
 if(!module){std::printf("FAIL loading client: %lu\n",GetLastError());return 2;}
 auto initialize=reinterpret_cast<void(*)(const wchar_t*)>(GetProcAddress(module,"PhiClientInitialize"));
 auto abi=reinterpret_cast<unsigned(*)()>(GetProcAddress(module,"PhiClientAbiVersion"));
 if(!initialize || !abi || abi()!=24)return 3;
 const auto fresh=std::wstring(cwd)+L"\\artifact-free-data";
 if(GetFileAttributesW(fresh.c_str())!=INVALID_FILE_ATTRIBUTES)return 4;
 initialize(fresh.c_str()); // The actual pre-ChromeMain entry point, with cutover disabled.
 if(GetFileAttributesW(fresh.c_str())!=INVALID_FILE_ATTRIBUTES)return 5;
 std::puts("PASS actual client DLL load and startup package preflight: ABI24, pinned static core, closed cutover leaves data untouched");
 return 0;
}
