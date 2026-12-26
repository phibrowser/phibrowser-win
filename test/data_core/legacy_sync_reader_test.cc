// Runs the Windows legacy wire/crypto codecs on actual core service ciphertext.
// This is a compatibility witness, not permission to start an old sync writer.
#include "client/phi_sync_protocol.h"
#include "client/phi_sync_proto.h"
#include "client/phi_key_crypto.h"
#include <fstream>
#include <iterator>
#include <cstdio>
#include <cstdlib>
using namespace phi_client;
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(int argc,char** argv){
  CHECK(argc==4);std::ifstream f(argv[1],std::ios::binary);
  std::string body((std::istreambuf_iterator<char>(f)),{});
  CHECK(!body.empty() && body.size()<16*1024*1024);
  sync::DecodedResponse response;CHECK(sync::DecodeResponse(body,&response));
  CHECK(response.has_get_updates && response.has_error_code && response.error_code==0 && !response.changes_remaining);
  int settings=0,spaces=0,unknown=0;bool edit=false;
  for(const auto& e:response.entities){
    CHECK(e.version>0 && !e.deleted);
    auto bytes=keys::OpenWithSymmetric(keys::Bytes(e.ciphertext.begin(),e.ciphertext.end()),keys::Bytes(32,72));CHECK(bytes);
    std::string plain(bytes->begin(),bytes->end());sync::PhiEntity entity;CHECK(entity.ParseFrom(plain));
    CHECK(entity.Serialize()==plain); // Unknown Profile kind must survive exactly.
    if(entity.kind==sync::PhiEntity::Kind::kSetting)++settings;
    else if(entity.kind==sync::PhiEntity::Kind::kSpace){++spaces;edit|=entity.space.name.get().str()==argv[2];}
    else {CHECK(entity.kind==sync::PhiEntity::Kind::kNone && !entity.unknown.empty());++unknown;}
  }
  CHECK(settings==1 && spaces==3 && unknown==std::atoi(argv[3]) && edit);
  std::printf("PASS legacy Windows decode/decrypt: %d settings, %d spaces, %d unknown Profile entities retained byte-for-byte; core edit visible\n",settings,spaces,unknown);
}
