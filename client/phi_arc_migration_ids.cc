// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_arc_migration_ids.h"

#include <cstdint>
#include <cstdio>

#include "base/hash/sha1.h"

namespace phi_client {

std::string PhiArcTargetGuid(std::string_view scope_key,
                             std::string_view arc_id) {
  std::string name = "phi.arc-migration/";
  name.append(scope_key);
  name.push_back('/');
  name.append(arc_id);
  const std::string hash = base::SHA1HashString(name);
  uint8_t b[16];
  for (int i = 0; i < 16; ++i) {
    b[i] = static_cast<uint8_t>(hash[i]);
  }
  b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x50);  // Version 5.
  b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);  // RFC 4122.
  char text[37];
  std::snprintf(text, sizeof(text),
                "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-"
                "%02X%02X%02X%02X%02X%02X",
                b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9],
                b[10], b[11], b[12], b[13], b[14], b[15]);
  return text;
}

std::string PhiArcSpaceScope(const std::string& profile_id) {
  return "space/" + profile_id;
}

std::string PhiArcBookmarkScope(const std::string& space_id) {
  return "bookmark/" + space_id;
}

std::string PhiArcPinScope(PhiPinScope scope,
                           const std::string& profile_id,
                           const std::string& space_id,
                           const std::string& arc_profile_directory,
                           bool pane_b) {
  std::string key = pane_b ? "pin-b/" : "pin/";
  switch (scope) {
    case PhiPinScope::kSpace:
      key += "space/" + space_id;
      break;
    case PhiPinScope::kProfile:
      key += "profile/" + profile_id;
      break;
    default:
      key += "app";
      break;
  }
  return key + "/" + arc_profile_directory;
}

}  // namespace phi_client
