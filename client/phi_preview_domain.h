// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHI_CLIENT_PHI_PREVIEW_DOMAIN_H_
#define PHI_CLIENT_PHI_PREVIEW_DOMAIN_H_

#include <string>

namespace phi_client {

// A preview shows only a host, never credentials, a port, path or query.
// Hostless and extension URLs have no useful domain to display.
inline std::wstring PhiPreviewDomain(const std::wstring& url) {
  const size_t scheme_end = url.find(L"://");
  if (scheme_end == std::wstring::npos || scheme_end == 0 ||
      url.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz"
                            L"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.") !=
          scheme_end ||
      url.compare(0, scheme_end, L"chrome-extension") == 0) {
    return {};
  }
  const size_t start = scheme_end + 3;
  const size_t end = url.find_first_of(L"/?#", start);
  std::wstring host = url.substr(start, end == std::wstring::npos
                                            ? std::wstring::npos
                                            : end - start);
  const size_t at = host.rfind(L'@');
  if (at != std::wstring::npos) {
    host.erase(0, at + 1);
  }
  if (!host.empty() && host.front() == L'[') {
    const size_t bracket = host.find(L']');
    if (bracket == std::wstring::npos) return {};
    host.erase(bracket + 1);
  } else {
    const size_t port = host.find(L':');
    if (port != std::wstring::npos) host.erase(port);
  }
  if (host.compare(0, 4, L"www.") == 0) host.erase(0, 4);
  return host;
}

}  // namespace phi_client

#endif  // PHI_CLIENT_PHI_PREVIEW_DOMAIN_H_
