// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_auth_transport.h"
#include "client/phi_auth.h"
#include "client/phi_http.h"
#include <algorithm>
namespace phi_client::data_core {
SignedInEffects::Http MakeAuthenticatedCoreHttp(PhiAuth& auth,std::string subject) {
  const std::string origin=PhiAuth::SyncBaseUrl();
  return [&auth,subject=std::move(subject),origin](const host::HttpRequest& request) {
    host::HttpAnswer answer;answer.kind.emplace<host::HttpAnswer::kNoResponse>();
    bool transport_origin=origin.starts_with("https://");
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
    transport_origin=origin=="http://127.0.0.1:18089" &&
        (subject=="synthetic|user" || subject=="synthetic|second");
#endif
    if(subject.empty() || !transport_origin || origin.size()<=8 ||
        origin.find_first_of("/\\?#@",8)!=std::string::npos)return answer;
    const auto& path=request.path;
    if(path.empty() || path[0]!='/' || path.starts_with("//") || path.find("..")!=std::string::npos ||
        path.find_first_of("\\\r\n#")!=std::string::npos || path.find('\0')!=std::string::npos)return answer;
    const wchar_t* method=nullptr;
    switch(request.method) {
      case host::HttpMethod::kGet:method=L"GET";break;
      case host::HttpMethod::kPost:method=L"POST";break;
      case host::HttpMethod::kPut:method=L"PUT";break;
      case host::HttpMethod::kPatch:method=L"PATCH";break;
      default:return answer;
    }
    auto token=auth.AccessTokenBlockingFor(subject);
    if(token.empty()) {answer.kind.emplace<host::HttpAnswer::kResponse>().status=401;return answer;}
    // JWTs are ASCII. Refuse header injection even if a future token source is
    // wrong; never log the token, request payload or response body here.
    if(std::any_of(token.begin(),token.end(),[](unsigned char c){return c<=32 || c>=127;})) {
      SecureZeroMemory(token.data(),token.size());return answer;
    }
    std::wstring headers=L"Authorization: Bearer ";headers.append(token.begin(),token.end());headers+=L"\r\n";
    SecureZeroMemory(token.data(),token.size());
    switch(request.content_type) {
      case host::HttpContentType::kJson:headers+=L"Content-Type: application/json\r\n";break;
      case host::HttpContentType::kOctetStream:headers+=L"Content-Type: application/octet-stream\r\n";break;
      default:break;
    }
    auto result=PhiHttpRequestBoundedBody(method,origin+path,headers,request.body.value_or(""),10000,8u*1024*1024);
    SecureZeroMemory(headers.data(),headers.size()*sizeof(wchar_t));
    if(result.transport_ok) {
      auto& response=answer.kind.emplace<host::HttpAnswer::kResponse>();response.status=result.status;
      response.body=std::move(result.body);response.date=std::move(result.date_headers);response.retry_after=std::move(result.retry_after_headers);
    }
    return answer;
  };
}
}
