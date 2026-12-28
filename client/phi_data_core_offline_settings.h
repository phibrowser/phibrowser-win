// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#pragma once
#include "third_party/sqlite/sqlite3.h"
#include <cstdint>
#include <string>
#include <set>

namespace phi_client::data_core::offline {
struct Setting {
  std::string key, text, signature;
  int kind;
  int64_t number, stamp;
};

inline std::string Varint(uint64_t value) {
  std::string bytes;
  while (value >= 128) {
    bytes.push_back(static_cast<char>((value & 127) | 128));
    value >>= 7;
  }
  bytes.push_back(static_cast<char>(value));
  return bytes;
}

// The old reader compares the bare protobuf value signature. Preserve
// exact clocks, never acknowledge a local intent or resolve a held edit.
template<class Emit>
bool ReadSettings(sqlite3* db, Emit emit) {
  std::set<std::string> required = {
    "PhiCurrentThemeId","PhiSelectionTintEnabled","PhiUserAppearanceChoice",
    "alwaysShowBookmarkBar","alwaysShowURLPath","autoPictureInPictureMode",
    "layoutMode","newTabsAtTop","openNewTabPageOnCmdT","showBookmarkBarOnNewTabPage",
    "suppressCloseIncognitoSpaceWarning"};
  constexpr char sql[] = R"sql(
    SELECT key,value_kind,coalesce(bool_value,integer_value),text_value,stamp,
           stamped_signature,pending_intent,held_remote,stand_in,applicability,
           (SELECT CASE actual_pin_scope WHEN 0 THEN 'app' WHEN 1 THEN 'profile'
                        WHEN 2 THEN 'space' END FROM data_settings),
           (SELECT CASE local_ref_kind WHEN 0 THEN 'default-space' ELSE local_ref_id END
              FROM space_mappings WHERE global_uuid=CAST(setting_values.text_value AS BLOB))
    FROM setting_values
  )sql";
  sqlite3_stmt* rows=nullptr;
  if (sqlite3_prepare_v2(db,sql,-1,&rows,nullptr)!=SQLITE_OK) return false;
  auto bytes=[&](int i) {
    const char* p=static_cast<const char*>(sqlite3_column_blob(rows,i));
    return p ? std::string(p,sqlite3_column_bytes(rows,i)) : std::string();
  };
  int rc;
  std::set<std::string> seen;
  while ((rc=sqlite3_step(rows))==SQLITE_ROW) {
    Setting s{bytes(0),bytes(3),bytes(5),sqlite3_column_int(rows,1),
              sqlite3_column_int64(rows,2),sqlite3_column_int64(rows,4)};
    if (!seen.insert(s.key).second || s.stamp<0 ||
        sqlite3_column_type(rows,7)!=SQLITE_NULL || sqlite3_column_type(rows,8)!=SQLITE_NULL ||
        sqlite3_column_int(rows,9)!=0) break;
    const bool scope=s.key=="PhiPinnedTabScope", space=s.key=="PhiDefaultSpaceUuid";
    if (!required.erase(s.key) && !scope && !space) break;
    const bool layout=s.key=="layoutMode", pip=s.key=="autoPictureInPictureMode";
    const bool text=scope || space || layout || pip || s.key=="PhiCurrentThemeId";
    if (s.kind!=(text ? 3 : s.key=="PhiUserAppearanceChoice" ? 2 : 1)) break;
    std::string local;
    if (text) {
      if (s.text.empty() || s.text.size()>4096 || s.text.find('\0')!=std::string::npos ||
          (scope && s.text!=bytes(10)) ||
          (layout && s.text!="comfortable" && s.text!="balanced" && s.text!="performance") ||
          (pip && s.text!="off" && s.text!="normal" && s.text!="parked")) break;
      if (space) {
        local=s.text=="default-space" ? s.text : bytes(11);
        if (local.empty()) break;
      }
      if (s.signature!="\x1a"+Varint(s.text.size())+s.text) break;
    } else if (s.number<0 || s.number>(s.kind==1 ? 1 : 2) ||
               s.signature!=std::string(1,s.kind==1 ? 16 : 32)+Varint(s.number)) break;
    if (sqlite3_column_type(rows,6)!=SQLITE_NULL &&
        (!s.stamp || bytes(6)!="\x01\x08"+Varint(s.stamp)+s.signature)) break;
    if (!emit(s,local)) break;
  }
  sqlite3_finalize(rows);
  return rc==SQLITE_DONE && required.empty();
}
}  // namespace phi_client::data_core::offline
