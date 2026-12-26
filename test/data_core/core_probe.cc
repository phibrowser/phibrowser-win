// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
// Synthetic offline ABI probe. Never use an existing user directory.
#include <windows.h>
#include <cstdio>
#include <string>
#include "phi_core.h"
void Varint(std::string& b, size_t n) {
  while (n >= 128) { b.push_back(static_cast<char>((n & 127) | 128)); n >>= 7; }
  b.push_back(static_cast<char>(n));
}
void Text(std::string& b, int field, const std::string& text) {
  Varint(b, (field << 3) | 2); Varint(b, text.size()); b += text;
}
int main(int argc, char** argv) {
  if (argc != 2 || !CreateDirectoryA(argv[1], nullptr)) return 2;
  // The same default directory-open shape used by Rust File::open(dir).
  HANDLE directory = CreateFileA(argv[1], GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  std::printf("directory plain open: %s error=%lu\n",
              directory == INVALID_HANDLE_VALUE ? "failed" : "ok",
              directory == INVALID_HANDLE_VALUE ? GetLastError() : 0);
  if (directory != INVALID_HANDLE_VALUE) CloseHandle(directory);
  PhiBuffer info{};
  auto status = phi_core_info_v1(&info);
  std::printf("core info status=%u bytes=%zu\n", status, info.len);
  phi_core_buffer_free_v1(&info);
  if (status) return 3;
  std::string request;
  Text(request, 1, "guest"); Text(request, 2, "windows-offline-probe");
  Text(request, 3, argv[1]); Text(request, 4, "data.sqlite");
  Varint(request, 5 << 3); Varint(request, 1); // empty, synthetic account only
  uint64_t handle = 0;
  status = phi_core_open_v1(reinterpret_cast<const uint8_t*>(request.data()), request.size(), &handle);
  std::printf("open status=%u\n", status);
  if (status) return 4;
  bool ready = false, unavailable = false;
  for (int i = 0; i < 100; ++i) {
    PhiBuffer event{};
    auto result = phi_core_poll_v1(handle, 100, &event);
    if (event.len) {
      std::printf("poll status=%u event=", result);
      for (size_t j=0;j<event.len && j<40;++j) std::printf("%02x", event.data[j]);
      std::puts("");
      ready = event.data[0] == 0x0a;
      unavailable = event.data[0] == 0x1a;
    }
    phi_core_buffer_free_v1(&event);
    if (ready || unavailable) break;
  }
  phi_core_begin_close_v1(handle, 1000);
  PhiBuffer closed{};
  auto close = phi_core_join_close_v1(handle, 5000, &closed);
  phi_core_buffer_free_v1(&closed);
  std::printf("ready=%d unavailable=%d close=%u\n", ready, unavailable, close);
  return ready && close == 0 ? 0 : 5;
}
