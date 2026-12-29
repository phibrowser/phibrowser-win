// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#pragma once
#include "third_party/sqlite/sqlite3.h"
#if defined(_WIN32)
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <vector>
#include <cstring>
#endif
#include <bit>
#include <string_view>
#include <cstdint>
#include <string>
namespace phi_client::data_core {
namespace offline {
inline void Milliseconds(sqlite3_context* ctx, int, sqlite3_value** argv) {
  if (sqlite3_value_type(argv[0]) == SQLITE_NULL) return sqlite3_result_null(ctx);
  auto* bytes = static_cast<const unsigned char*>(sqlite3_value_blob(argv[0]));
  int size = sqlite3_value_bytes(argv[0]);
  if (!bytes || (size != 10 && size != 14) || bytes[0] != 1 ||
      bytes[1] != (size == 10 ? 1 : 3))
    return sqlite3_result_error(ctx, "unsupported date", -1);
  uint64_t bits = 0;
  for (int i=2; i<10; ++i) bits = bits*256 + bytes[i];
  int64_t value = std::bit_cast<int64_t>(bits);
  if (size == 14) {
    int64_t nanos = 0;
    for (int i=10; i<14; ++i) nanos = nanos*256 + bytes[i];
    if (nanos >= 1000000000 || value < INT64_MIN/1000 || value >= INT64_MAX/1000)
      return sqlite3_result_error(ctx, "date outside range", -1);
    bool nearest = sqlite3_value_int(argv[1]) != 0;
    value = value*1000 + (nanos + (nearest ? (value<0 ? 499999 : 500000)
                                           : (value<0 ? 999999 : 0)))/1000000;
  }
  sqlite3_result_int64(ctx, value);
}

// Accept only the canonical v1 subset from phi_core::local_intent that
// already agrees with the visible Pin. Never apply a conflicting value or
// acknowledge a stamp. All other intent bytes remain in the sealed core.
inline bool ReadPositiveVarint(std::string_view& bytes, uint64_t& result) {
  result=0;
  for (unsigned shift=0;shift<63 && !bytes.empty();shift+=7) {
    const unsigned char b=bytes.front();
    bytes.remove_prefix(1);
    result|=uint64_t(b&127)<<shift;
    if (!(b&128)) return b!=0;
  }
  return false;
}

inline bool MatchingPinEdit(sqlite3_value** args) {
  if (sqlite3_value_type(args[0])!=SQLITE_BLOB ||
      sqlite3_value_type(args[3])!=SQLITE_INTEGER) return false;
  const auto* data=static_cast<const char*>(sqlite3_value_blob(args[0]));
  int size=sqlite3_value_bytes(args[0]);
  if (!data || size<2 || size>16*1024*1024 || data[0]!=1) return false;
  unsigned count=static_cast<unsigned char>(data[1]);
  if (!count || count>2) return false;
  std::string_view rest(data+2,size-2);
  unsigned last=0;
  for (unsigned i=0;i<count;++i) {
    if (rest.size()<5) return false;
    unsigned field=static_cast<unsigned char>(rest[0]);
    if (field<=last || field>2) return false;
    last=field;
    uint32_t n=0;
    for (int j=1;j<=4;++j) n=n*256+static_cast<unsigned char>(rest[j]);
    rest.remove_prefix(5);
    if (n>rest.size() || n<4) return false;
    auto value=rest.substr(0,n);
    rest.remove_prefix(n);
    if (value.front()!=8) return false;
    value.remove_prefix(1);
    uint64_t stamp=0;
    if (!ReadPositiveVarint(value,stamp) ||
        static_cast<int64_t>(stamp)>sqlite3_value_int64(args[3]) ||
        value.empty() || value.front()!=26) return false;
    value.remove_prefix(1);
    uint64_t length=0;
    if (!ReadPositiveVarint(value,length) || length!=value.size() ||
        sqlite3_value_type(args[field])!=SQLITE_TEXT) return false;
    const auto* current=reinterpret_cast<const char*>(sqlite3_value_text(args[field]));
    if (!current || value!=std::string_view(current,sqlite3_value_bytes(args[field]))) return false;
  }
  return rest.empty();
}

inline void PinEdit(sqlite3_context* ctx,int,sqlite3_value** args) {
  sqlite3_result_int(ctx,MatchingPinEdit(args));
}

// Preserve the core bytes in the current envelope. Decode only small,
// single-frame PNG, JPEG, GIF, ICO and BMP images using the Windows reader's premultiplied BGRA format.
#if defined(_WIN32)
inline bool DecodeIcon(sqlite3_stmt* input, sqlite3_stmt* output) {
  using Microsoft::WRL::ComPtr;
  const int length = sqlite3_column_bytes(input,2);
  if (length < 33 || length > 1024*1024) return false;
  auto* bytes = static_cast<const BYTE*>(sqlite3_column_blob(input,2));
  constexpr BYTE signature[] = {137,80,78,71,13,10,26,10};
  if (!bytes) return false;
  // Never dispatch arbitrary registered codecs from an imported image.
  const CLSID* codec=nullptr;
  if (!memcmp(bytes,signature,sizeof(signature))) codec=&CLSID_WICPngDecoder;
  else if (bytes[0]==255 && bytes[1]==216 && bytes[2]==255) codec=&CLSID_WICJpegDecoder;
  else if (!memcmp(bytes,"GIF87a",6) || !memcmp(bytes,"GIF89a",6)) codec=&CLSID_WICGifDecoder;
  else if (bytes[0]=='B' && bytes[1]=='M') codec=&CLSID_WICBmpDecoder;
  else if (bytes[0]==0 && bytes[1]==0 && bytes[2]==1 && bytes[3]==0) codec=&CLSID_WICIcoDecoder;
  if (!codec) return false;
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICBitmapSource> pixels;
  UINT w=0,h=0,count=0;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
      FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes),length)) ||
      FAILED(CoCreateInstance(*codec,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&decoder))) ||
      FAILED(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand)) ||
      FAILED(decoder->GetFrameCount(&count)) || count!=1 ||
      FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&w,&h)) ||
      !w || !h || w>256 || h>256 ||
      FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA,frame.Get(),&pixels))) return false;
  std::vector<BYTE> buffer(w*h*4);
  return SUCCEEDED(pixels->CopyPixels(nullptr,w*4,w*h*4,buffer.data())) &&
         sqlite3_reset(output)==SQLITE_OK &&
         sqlite3_bind_value(output,1,sqlite3_column_value(input,0))==SQLITE_OK &&
         sqlite3_bind_value(output,2,sqlite3_column_value(input,1))==SQLITE_OK &&
         sqlite3_bind_blob(output,3,buffer.data(),w*h*4,SQLITE_TRANSIENT)==SQLITE_OK &&
         sqlite3_bind_int(output,4,w)==SQLITE_OK && sqlite3_bind_int(output,5,h)==SQLITE_OK &&
         sqlite3_step(output)==SQLITE_DONE;
}
#endif

inline bool PrepareIcons(sqlite3* db) {
  if (sqlite3_exec(db,"CREATE TEMP TABLE icons AS SELECT tab_id,pane,bytes,width,height "
      "FROM core.tab_assets WHERE format=1",nullptr,nullptr,nullptr)!=SQLITE_OK) return false;
  sqlite3_stmt *input=nullptr,*output=nullptr;
  bool ok=sqlite3_prepare_v2(db,"SELECT tab_id,pane,bytes FROM core.tab_assets WHERE format=0",
                             -1,&input,nullptr)==SQLITE_OK;
#if defined(_WIN32)
  HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
  ok=ok && sqlite3_prepare_v2(db,"INSERT INTO icons VALUES(?,?,?,?,?)",-1,&output,nullptr)==SQLITE_OK;
#endif
  while (ok) {
    int rc=sqlite3_step(input);
    if (rc==SQLITE_DONE) break;
#if defined(_WIN32)
    ok=rc==SQLITE_ROW && DecodeIcon(input,output);
#else
    ok=false;
#endif
  }
#if defined(_WIN32)
  if (SUCCEEDED(com)) CoUninitialize();
#endif
  sqlite3_finalize(input);
  sqlite3_finalize(output);
  return ok;
}

// Both files must be private, disposable copies. SQLite may replay a WAL.
inline bool Project(const std::string& legacy, const std::string& core,
                    const std::string& account, const std::string& backend,
                    const unsigned char* attempt) {
  sqlite3* db = nullptr;
  int rc = sqlite3_open_v2(legacy.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr);
  if (rc != SQLITE_OK) { sqlite3_close(db); return false; }
  auto exec = [&](const char* sql) {
    return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
  };
  auto check = [&](const char* sql, const char* value) {
    sqlite3_stmt* stmt = nullptr;
    bool ok = sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr)==SQLITE_OK &&
        sqlite3_step(stmt)==SQLITE_ROW && sqlite3_column_text(stmt,0) &&
        std::string(reinterpret_cast<const char*>(sqlite3_column_text(stmt,0)))==value &&
        sqlite3_step(stmt)==SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
  };
  sqlite3_stmt* stmt = nullptr;
  bool ok = exec("PRAGMA trusted_schema=OFF") &&
      sqlite3_prepare_v2(db,"ATTACH ? AS core",-1,&stmt,nullptr)==SQLITE_OK &&
      sqlite3_bind_text(stmt,1,core.c_str(),-1,SQLITE_STATIC)==SQLITE_OK &&
      sqlite3_step(stmt)==SQLITE_DONE;
  sqlite3_finalize(stmt);
  stmt = nullptr;
  ok = ok && check("PRAGMA core.integrity_check","ok") &&
      check("SELECT count(*) FROM pragma_foreign_key_check(NULL,'core')","0") &&
      sqlite3_prepare_v2(db,"SELECT 1 FROM core.store_meta WHERE schema_version=13 AND state=1 "
         "AND account_storage_id=? AND backend_identity=? AND migration_uuid=?",-1,&stmt,nullptr)==SQLITE_OK &&
      sqlite3_bind_text(stmt,1,account.c_str(),-1,SQLITE_STATIC)==SQLITE_OK &&
      sqlite3_bind_text(stmt,2,backend.c_str(),-1,SQLITE_STATIC)==SQLITE_OK &&
      sqlite3_bind_blob(stmt,3,attempt,16,SQLITE_STATIC)==SQLITE_OK &&
      sqlite3_step(stmt)==SQLITE_ROW;
  sqlite3_finalize(stmt);
  constexpr char sql[] =
#include "client/phi_data_core_offline_rows.inc"
      ;
  ok = ok && sqlite3_create_function(db,"phi_ms",2,SQLITE_UTF8,nullptr,Milliseconds,nullptr,nullptr)==SQLITE_OK &&
       sqlite3_create_function(db,"phi_pin_edit",4,SQLITE_UTF8,nullptr,PinEdit,nullptr,nullptr)==SQLITE_OK &&
       PrepareIcons(db) && exec(sql) && check("PRAGMA main.integrity_check","ok") &&
       exec("DETACH core") && check("PRAGMA main.journal_mode=DELETE","delete");
  return sqlite3_close(db)==SQLITE_OK && ok;
}
}  // namespace offline
}  // namespace phi_client::data_core
