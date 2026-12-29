// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_GUEST_MERGE_H_
#define PHI_DATA_CORE_GUEST_MERGE_H_
#include <string>
#include <map>
namespace phi_client::data_core {
// Offline only, before ChromeMain. The caller supplies a canonical user-data
// root and the authenticated destination's account directory component.
// Success covers the additive store plan only. Never clean up guest files.
bool MergeStoppedGuest(const std::wstring& root, const std::string& backend,
                       const std::string& account, const std::wstring& directory,
                       const std::string& title,
                       std::map<std::string,std::string>* bindings=nullptr);
}
#endif
