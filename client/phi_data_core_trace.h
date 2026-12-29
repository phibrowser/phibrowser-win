// Synthetic native witness diagnostics only: no account, payload or token data.
#ifndef PHI_DATA_CORE_TRACE_H_
#define PHI_DATA_CORE_TRACE_H_
#include <string>
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
#include <windows.h>
#endif
namespace phi_client::data_core {
inline std::wstring& TracePath(){static std::wstring path;return path;}
inline void TraceRoot(const std::wstring& root){
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  if(root.starts_with(L"C:\\phi-cu-core-integration-"))TracePath()=root+L"\\core-runtime-witness.log";
#endif
}
inline void Trace(const std::string& line){
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  if(TracePath().empty())return;
  auto file=CreateFileW(TracePath().c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(file==INVALID_HANDLE_VALUE)return;const auto bytes=std::to_string(GetCurrentThreadId())+" "+line+"\r\n";DWORD n;
  WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr);CloseHandle(file);
#endif
}
}
#endif
