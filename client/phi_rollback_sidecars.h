// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#ifndef PHIBROWSER_WIN_CLIENT_PHI_ROLLBACK_SIDECARS_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ROLLBACK_SIDECARS_H_

#include <windows.h>

#include <optional>
#include <string>

#include "base/json/json_reader.h"
#include "client/phi_file_io.h"

namespace phi_client {

// Called under both writer leases, before the settings worker is constructed.
// Never swap the global JSON on account change: a retiring worker still owns
// its old path. The two independent layout witnesses prevent a missing index
// or a missing directory from silently reverting to device-wide timestamps.
inline std::optional<std::wstring> PhiRollbackSidecarPath(
    const std::wstring& root, const std::wstring& state_path,
    const std::string& subject) {
  const auto prefix = root + L"\\Phi\\syncstate\\";
  const auto dir = prefix + L"sidecars-v1";
  const auto attrs = ::GetFileAttributesW(dir.c_str());
  const auto error = ::GetLastError();
  std::string bytes;
  auto status = PhiReadFile(dir + L".json", &bytes);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    if ((error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) &&
        status == PhiReadStatus::kNotFound) {
      // A partial restore can omit both scoped paths. Never interpret a
      // surviving converted cursor as an ordinary first-run profile.
      const auto cursor = PhiReadFile(state_path, &bytes);
      if (cursor == PhiReadStatus::kError) return std::nullopt;
      if (cursor == PhiReadStatus::kOk) {
        auto state = base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
        if (!state || state->Find("phi.rollback.subject") ||
            state->Find("phi.rollback.store"))
          return std::nullopt;
      }
      return root + L"\\PhiSyncSidecars.json";
    }
    return std::nullopt;
  }
  if (status != PhiReadStatus::kOk || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
      (attrs & FILE_ATTRIBUTE_REPARSE_POINT) || subject.empty() ||
      !state_path.starts_with(prefix))
    return std::nullopt;
  const auto filename = state_path.substr(prefix.size());
  if (!filename.ends_with(L".json") || filename.find_first_of(L"\\/:") != std::wstring::npos)
    return std::nullopt;
  auto index = base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
  if (!index || index->FindInt("schema") != 1) return std::nullopt;
  const auto* stores = index->FindDict("stores");
  const auto* store = stores ? stores->FindString(subject) : nullptr;
  if (!store || store->empty()) return std::nullopt;

  const auto path = dir + L"\\" + filename;
  for (const auto& file : {path, state_path}) {
    const auto flags = ::GetFileAttributesW(file.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES ||
        (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        PhiReadFile(file, &bytes) != PhiReadStatus::kOk)
      return std::nullopt;
    auto dict = base::JSONReader::ReadDict(bytes, base::JSON_PARSE_RFC);
    if (!dict) return std::nullopt;
    const auto* owner = dict->FindString("phi.rollback.subject");
    const auto* id = dict->FindString("phi.rollback.store");
    if (!owner || *owner != subject || !id || *id != *store)
      return std::nullopt;
  }
  return path;
}

}  // namespace phi_client
#endif  // PHIBROWSER_WIN_CLIENT_PHI_ROLLBACK_SIDECARS_H_
