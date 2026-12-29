// Real WinHTTP against an in-process loopback peer. No production credentials.
#include <winsock2.h>
#include <windows.h>
#include "client/phi_http.h"
#include <thread>
#include <cstdio>
#include <cstdlib>
using namespace phi_client;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
 WSADATA w;CHECK(WSAStartup(MAKEWORD(2,2),&w)==0);SOCKET listener=socket(AF_INET,SOCK_STREAM,0);CHECK(listener!=INVALID_SOCKET);
 sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);CHECK(bind(listener,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0);CHECK(listen(listener,4)==0);
 int len=sizeof(address);CHECK(getsockname(listener,reinterpret_cast<sockaddr*>(&address),&len)==0);auto origin="http://127.0.0.1:"+std::to_string(ntohs(address.sin_port));
 std::thread server([&]{for(int i=0;i<4;++i){SOCKET s=accept(listener,nullptr,nullptr);CHECK(s!=INVALID_SOCKET);DWORD timeout=10000;setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout));
  std::string request;char buf[2048];for(;;){int n=recv(s,buf,sizeof(buf),0);CHECK(n>0);request.append(buf,n);auto split=request.find("\r\n\r\n");if(split!=std::string::npos&&request.size()>=split+4+(i==0?7:0))break;}
  CHECK(request.find("Authorization: Bearer synthetic-only")!=std::string::npos);
  std::string response;
  if(i==0){CHECK(request.starts_with("POST /body "));CHECK(request.ends_with("payload"));response="HTTP/1.1 200 OK\r\nContent-Length: 2\r\nDate: Fri, 25 Dec 2026 12:00:00 GMT\r\nRetry-After: 17\r\nConnection: close\r\n\r\nOK";}
  if(i==1){CHECK(request.starts_with("GET /redirect "));response="HTTP/1.1 302 Found\r\nLocation: "+origin+"/never\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";}
  if(i==2){CHECK(request.starts_with("GET /large "));response="HTTP/1.1 200 OK\r\nContent-Length: 128\r\nConnection: close\r\n\r\n"+std::string(128,'x');}
  if(i==3){CHECK(request.starts_with("GET /partial "));response="HTTP/1.1 200 OK\r\nContent-Length: 128\r\nConnection: close\r\n\r\nx";}
  CHECK(send(s,response.data(),static_cast<int>(response.size()),0)==response.size());shutdown(s,SD_SEND);closesocket(s);
 }});
 const auto headers=L"Authorization: Bearer synthetic-only\r\n";
 auto response=PhiHttpRequestBoundedBody(L"POST",origin+"/body",headers,"payload",2000,1024);CHECK(response.transport_ok&&response.status==200&&response.body=="OK");CHECK(response.date_headers==std::vector<std::string>{"Fri, 25 Dec 2026 12:00:00 GMT"});CHECK(response.retry_after_headers==std::vector<std::string>{"17"});
 response=PhiHttpRequestBoundedBody(L"GET",origin+"/redirect",headers,"",2000,1024);CHECK(response.transport_ok&&response.status==302&&response.location==origin+"/never");
 response=PhiHttpRequestBoundedBody(L"GET",origin+"/large",headers,"",2000,16);CHECK(!response.transport_ok&&response.body.empty());
 response=PhiHttpRequestBoundedBody(L"GET",origin+"/partial",headers,"",2000,1024);CHECK(!response.transport_ok&&response.body.empty());
 server.join();closesocket(listener);WSACleanup();std::puts("PASS WinHTTP body, Date/Retry-After, no redirects, response bound, incomplete response refusal");
}
