// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef CLIENT_PHI_WORD_EDIT_H_
#define CLIENT_PHI_WORD_EDIT_H_

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <string>

namespace phi_client {

// Match the omnibox: skip spaces, then one run of letters/digits or symbols.
inline size_t PhiPreviousWordStart(const std::wstring& text, size_t caret) {
  size_t at = std::min(caret, text.size());
  while (at > 0 && ::iswspace(text[at - 1])) {
    --at;
  }
  if (at == 0) {
    return 0;
  }
  const bool word = ::IsCharAlphaNumericW(text[at - 1]) != FALSE;
  while (at > 0 && !::iswspace(text[at - 1]) &&
         (::IsCharAlphaNumericW(text[at - 1]) != FALSE) == word) {
    --at;
  }
  return at;
}

inline void PhiEditDeleteWordBack(HWND field) {
  DWORD start = 0, end = 0;
  ::SendMessageW(field, EM_GETSEL, reinterpret_cast<WPARAM>(&start),
                 reinterpret_cast<LPARAM>(&end));
  if (start == end) {
    const int length = ::GetWindowTextLengthW(field);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    ::GetWindowTextW(field, text.data(), length + 1);
    text.resize(static_cast<size_t>(length));
    start = static_cast<DWORD>(PhiPreviousWordStart(text, end));
    if (start == end) {
      return;
    }
    ::SendMessageW(field, EM_SETSEL, start, end);
  }
  ::SendMessageW(field, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L""));
}

}  // namespace phi_client

#endif  // CLIENT_PHI_WORD_EDIT_H_
