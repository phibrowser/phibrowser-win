// Test-only transport: synthetic credentials, fixed SSH-forwarded loopback.
// Never compiled into the shipping client; never accepts a remote origin.
#include <winhttp.h>
#include <fstream>
#include <iterator>
inline phi_client::data_core::host::HttpAnswer LoopbackSync(
    const phi_client::data_core::host::HttpRequest& request,const char* token_file) {
  namespace h=phi_client::data_core::host;
  h::HttpAnswer answer;answer.kind.emplace<h::HttpAnswer::kNoResponse>();
  std::ifstream input(token_file,std::ios::binary);
  std::string token((std::istreambuf_iterator<char>(input)),{});
  if(token.empty() || token.size()>8192 || token.find_first_of("\r\n ")!=std::string::npos)return answer;
  struct Handle {HINTERNET value;~Handle(){if(value)WinHttpCloseHandle(value);}};
  Handle session{WinHttpOpen(L"Phi isolated migration test",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0)};
  if(!session.value)return answer;
  WinHttpSetTimeouts(session.value,5000,5000,5000,5000);
  Handle connection{WinHttpConnect(session.value,L"127.0.0.1",18089,0)};
  if(!connection.value || !(request.path.starts_with("/keys/v1/") || request.path.starts_with("/chromium-sync/phi/command/")))return answer;
  const wchar_t* method=request.method==h::HttpMethod::kGet?L"GET":request.method==h::HttpMethod::kPost?L"POST":request.method==h::HttpMethod::kPut?L"PUT":request.method==h::HttpMethod::kPatch?L"PATCH":nullptr;
  if(!method)return answer;
  std::wstring path(request.path.begin(),request.path.end());
  Handle operation{WinHttpOpenRequest(connection.value,method,path.c_str(),nullptr,nullptr,nullptr,0)};
  if(!operation.value)return answer;
  DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
  if(!WinHttpSetOption(operation.value,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)))return answer;
  std::wstring header=L"Authorization: Bearer ";header.append(token.begin(),token.end());header+=L"\r\n";
  SecureZeroMemory(token.data(),token.size());
  if(request.content_type==h::HttpContentType::kJson)header+=L"Content-Type: application/json\r\n";
  if(request.content_type==h::HttpContentType::kOctetStream)header+=L"Content-Type: application/octet-stream\r\n";
  std::string payload=request.body.value_or("");if(payload.size()>8*1024*1024)return answer;
  bool sent=WinHttpSendRequest(operation.value,header.c_str(),static_cast<DWORD>(header.size()),payload.empty()?nullptr:payload.data(),static_cast<DWORD>(payload.size()),static_cast<DWORD>(payload.size()),0);
  SecureZeroMemory(header.data(),header.size()*sizeof(wchar_t));
  if(!sent || !WinHttpReceiveResponse(operation.value,nullptr))return answer;
  DWORD status=0,size=sizeof(status);
  if(!WinHttpQueryHeaders(operation.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr))return answer;
  std::string body;char chunk[8192];DWORD count=0;
  for(;;){if(!WinHttpReadData(operation.value,chunk,sizeof(chunk),&count))return answer;if(!count)break;body.append(chunk,count);if(body.size()>1024*1024)return answer;}
  auto& response=answer.kind.emplace<h::HttpAnswer::kResponse>();response.status=status;response.body=std::move(body);
  auto headers=[&](const wchar_t* name,auto& values){DWORD index=0;for(unsigned i=0;i<16;++i){wchar_t buffer[2048];DWORD bytes=sizeof(buffer);if(!WinHttpQueryHeaders(operation.value,WINHTTP_QUERY_CUSTOM,name,buffer,&bytes,&index))break;std::wstring value(buffer,bytes/sizeof(wchar_t));while(!value.empty() && value.back()==0)value.pop_back();values.emplace_back(value.begin(),value.end());}};
  headers(L"Date",response.date);headers(L"Retry-After",response.retry_after);
  return answer;
}
