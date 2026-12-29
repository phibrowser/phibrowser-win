// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
#include "client/phi_data_core_migration.h"
#if defined(_WIN32)
#include <windows.h>
#if defined(PHI_DATA_CORE_LINKED)
#include "client/phi_local_store.h"
#include "client/phi_file_io.h"
#include "base/json/json_reader.h"
#include "base/strings/utf_string_conversions.h"
#endif
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cstdint>
#include <memory>
#include <vector>

namespace phi_client::data_core {
namespace {
constexpr wchar_t kSeal[] = L"\\backup.seal";
constexpr wchar_t kPayload[] = L"\\payload";
constexpr char kMagic[] = "PHI-BACKUP-1";
struct Handle {
  HANDLE h = INVALID_HANDLE_VALUE;
  explicit Handle(HANDLE value) : h(value) {}
  ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
};
using Digest = std::array<unsigned char, 32>;
struct File {
  std::wstring relative;
  std::unique_ptr<Handle> handle;
};
bool PlainDirectory(const std::wstring& path) {
  const DWORD flags = GetFileAttributesW(path.c_str());
  return flags != INVALID_FILE_ATTRIBUTES &&
         (flags & FILE_ATTRIBUTE_DIRECTORY) &&
         !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
}
// Check every ancestor too: a plain final directory may be behind a junction.
bool PlainAncestors(std::wstring path) {
  if (path.size() < 3 || path[1] != L':' || path[2] != L'\\') return false;
  for (size_t i = 3; i < path.size(); ++i) {
    if (path[i] == L'\\' && !PlainDirectory(path.substr(0, i))) return false;
  }
  return PlainDirectory(path);
}
bool FullPath(const std::wstring& input, std::wstring* out) {
  // Local absolute paths only; disallow device/UNC paths and alternate streams.
  if (input.size() < 3 || input[1] != L':' || input[2] != L'\\' ||
      input.find(L':', 2) != std::wstring::npos ||
      input.find(L'\0') != std::wstring::npos) return false;
  DWORD size = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
  if (!size) return false;
  std::vector<wchar_t> buffer(size);
  DWORD written = GetFullPathNameW(input.c_str(), size, buffer.data(), nullptr);
  if (!written || written >= size) return false;
  out->assign(buffer.data(), written);
  while (out->size() > 3 && out->back() == L'\\') out->pop_back();
  return true;
}
// FullPath removes trailing separators except for a volume root. Compare
// path components, not string prefixes, in both directions.
bool WithinOrEqual(const std::wstring& child, const std::wstring& parent) {
  if (!_wcsicmp(child.c_str(), parent.c_str())) return true;
  std::wstring prefix = parent;
  if (prefix.back() != L'\\') prefix.push_back(L'\\');
  return !_wcsnicmp(child.c_str(), prefix.c_str(), prefix.size());
}
std::wstring ParentDirectory(const std::wstring& path) {
  const size_t slash = path.find_last_of(L'\\');
  // C:\\file has parent C:\\, not the drive-relative path C:.
  return path.substr(0, slash == 2 ? 3 : slash);
}
bool FlushDirectory(const std::wstring& path) {
  if (!PlainAncestors(path)) return false;
  Handle dir(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  BY_HANDLE_FILE_INFORMATION info;
  return dir.h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(dir.h, &info) &&
         (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
         !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && FlushFileBuffers(dir.h);
}
bool Enumerate(const std::wstring& root, const std::wstring& relative,
               std::vector<std::wstring>* files,
               std::vector<std::wstring>* dirs) {
  const std::wstring path = root + (relative.empty() ? L"" : L"\\" + relative);
  if (!PlainDirectory(path)) return false;
  WIN32_FIND_DATAW data;
  HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &data);
  if (search == INVALID_HANDLE_VALUE) return false;
  bool ok = true;
  do {
    std::wstring name = data.cFileName;
    if (name == L"." || name == L"..") continue;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { ok = false; break; }
    std::wstring child = relative.empty() ? name : relative + L"\\" + name;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      dirs->push_back(child);
      if (!Enumerate(root, child, files, dirs)) { ok = false; break; }
    } else {
      files->push_back(child);
    }
  } while (FindNextFileW(search, &data));
  if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = false;
  FindClose(search);
  return ok;
}
bool Inventory(const std::wstring& root, std::vector<std::wstring>* files,
               std::vector<std::wstring>* dirs) {
  if (!Enumerate(root, L"", files, dirs)) return false;
  std::sort(files->begin(), files->end());
  std::sort(dirs->begin(), dirs->end());
  return true;
}
bool Hash(HANDLE file, Digest* digest) {
  LARGE_INTEGER zero{};
  if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return false;
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
    return false;
  bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
  std::array<unsigned char, 65536> buffer;
  while (ok) {
    DWORD read = 0;
    if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
      ok = false; break;
    }
    if (!read) break;
    ok = BCryptHashData(hash, buffer.data(), read, 0) >= 0;
  }
  if (ok) ok = BCryptFinishHash(hash, digest->data(), static_cast<ULONG>(digest->size()), 0) >= 0;
  if (hash) BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(algorithm, 0);
  return ok;
}
bool Write(HANDLE file, const void* bytes, DWORD count) {
  DWORD written = 0;
  return WriteFile(file, bytes, count, &written, nullptr) && written == count;
}
void Append(std::string* out, const void* bytes, size_t count) {
  out->append(static_cast<const char*>(bytes), count);
}
bool Manifest(const std::wstring& root, std::string* out) {
  std::vector<std::wstring> files, dirs;
  if (!Inventory(root, &files, &dirs)) return false;
  out->assign(kMagic, sizeof(kMagic));
  // Length-prefixed UTF-16 names, type byte and SHA-256. Verification rebuilds
  // this canonical stream; no untrusted manifest paths are ever followed.
  for (const auto& name : dirs) {
    out->push_back('D');
    uint64_t size = name.size() * sizeof(wchar_t);
    Append(out, &size, sizeof(size)); Append(out, name.data(), size);
  }
  for (const auto& name : files) {
    Handle file(CreateFileW((root + L"\\" + name).c_str(), GENERIC_READ,
                           FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    Digest digest;
    if (file.h == INVALID_HANDLE_VALUE || !Hash(file.h, &digest)) return false;
    out->push_back('F');
    uint64_t size = name.size() * sizeof(wchar_t);
    Append(out, &size, sizeof(size)); Append(out, name.data(), size);
    Append(out, digest.data(), digest.size());
  }
  return true;
}
}  // namespace

SyncIdentityLease::~SyncIdentityLease() {
  if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
}
bool SyncIdentityLease::Acquire(const std::string& backend,
                                const std::string& account) {
  if (handle_ || backend.empty() || account.empty() ||
      backend.size()>4096 || account.size()>4096) return false;
  // Length framing avoids ambiguity between (backend, account) pairs. This
  // digest names a lock; it is not an authentication or authorization token.
  std::string binding="phi/windows/sync-writer/v1";
  for(const auto* part:{&backend,&account}) {
    uint32_t length=static_cast<uint32_t>(part->size());
    for(int i=0;i<4;++i)binding.push_back(static_cast<char>(length>>(8*i)));
    binding+=*part;
  }
  BCRYPT_ALG_HANDLE algorithm=nullptr;
  if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return false;
  Digest digest{};
  const auto hashed=BCryptHash(algorithm,nullptr,0,
      reinterpret_cast<PUCHAR>(binding.data()),static_cast<ULONG>(binding.size()),
      digest.data(),static_cast<ULONG>(digest.size()));
  BCryptCloseAlgorithmProvider(algorithm,0);
  if(hashed<0)return false;
  std::wstring name=L"Global\\PhiSyncWriter.v1.";
  constexpr wchar_t hex[]=L"0123456789abcdef";
  for(unsigned char b:digest){name.push_back(hex[b>>4]);name.push_back(hex[b&15]);}
  // CreateEvent atomically distinguishes the creator from another holder.
  // Unlike a semaphore count this cannot remain locked after process death;
  // unlike mutex ownership its lifetime can transfer between UI and worker.
  SetLastError(ERROR_SUCCESS);
  HANDLE lease=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
  const auto error=GetLastError();
  if(!lease)return false;
  if(error==ERROR_ALREADY_EXISTS){CloseHandle(lease);return false;}
  handle_=lease;
  return true;
}

AccountWriterLease::~AccountWriterLease() {
  if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
}

bool AccountWriterLease::Acquire(const std::wstring& account_directory) {
  if (handle_) return false;
  std::wstring directory;
  if (!FullPath(account_directory, &directory) || !PlainAncestors(directory)) return false;
  HANDLE handle = CreateFileW((directory + L".data-core-writer.lock").c_str(),
      GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
      FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle(handle, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
    CloseHandle(handle); return false;
  }
  handle_ = handle;
  return true;
}

bool SyncWriterFence::Acquire(const std::wstring& user_data_directory,
                              const std::wstring& account_directory) {
  // Read-only refusal precedes construction of file stores (some legacy
  // readers quarantine bad files). Recheck after both exclusive leases.
  return LegacyStartupAllowed(user_data_directory) &&
         device_.Acquire(user_data_directory) &&
         account_.Acquire(account_directory) &&
         LegacyStartupAllowed(user_data_directory);
}

namespace {
constexpr char kJournalMagic[] = "PHI-UPGRADE-1";
constexpr size_t kMaxJournal = 256 * 1024;
bool ReadAll(HANDLE file, std::string* out) {
  LARGE_INTEGER size, zero{};
  if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > kMaxJournal ||
      !SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return false;
  out->resize(static_cast<size_t>(size.QuadPart));
  DWORD got = 0;
  return ReadFile(file, out->data(), static_cast<DWORD>(out->size()), &got, nullptr) &&
         got == out->size();
}
bool ValidRecord(const UpgradeRecord& record) {
  std::wstring full;
  return record.phase >= UpgradePhase::kLegacy && record.phase <= UpgradePhase::kCoreActive &&
         std::any_of(record.attempt.begin(), record.attempt.end(), [](auto b) { return b != 0; }) &&
         record.backup_directory.size() <= 16000 &&
         FullPath(record.backup_directory, &full) && full == record.backup_directory;
}
std::string EncodeJournal(const UpgradeRecord& record) {
  std::string out(kJournalMagic, sizeof(kJournalMagic));
  uint32_t phase = static_cast<uint32_t>(record.phase);
  uint32_t length = static_cast<uint32_t>(record.backup_directory.size());
  Append(&out, &phase, sizeof(phase)); Append(&out, record.attempt.data(), record.attempt.size());
  Append(&out, &length, sizeof(length));
  Append(&out, record.backup_directory.data(), length * sizeof(wchar_t));
  return out;
}
bool DecodeJournal(const std::string& bytes, UpgradeRecord* result) {
  const size_t fixed = sizeof(kJournalMagic) + 4 + 16 + 4;
  size_t offset = 0; uint32_t expected_phase = 0;
  UpgradeRecord last;
  while (offset < bytes.size()) {
    if (bytes.size() - offset < fixed ||
        std::memcmp(bytes.data() + offset, kJournalMagic, sizeof(kJournalMagic))) return false;
    size_t at = offset + sizeof(kJournalMagic); uint32_t phase, count;
    std::memcpy(&phase, bytes.data() + at, 4); at += 4;
    UpgradeRecord next; next.phase = static_cast<UpgradePhase>(phase);
    std::memcpy(next.attempt.data(), bytes.data() + at, 16); at += 16;
    std::memcpy(&count, bytes.data() + at, 4); at += 4;
    if (count > 16000 || bytes.size() - at < count * sizeof(wchar_t) || phase != expected_phase) return false;
    next.backup_directory.resize(count);
    std::memcpy(next.backup_directory.data(), bytes.data() + at, count * sizeof(wchar_t));
    at += count * sizeof(wchar_t);
    if (!ValidRecord(next) || (offset && (next.attempt != last.attempt ||
        next.backup_directory != last.backup_directory))) return false;
    // Trailing checksum is SHA-256 of the complete prefix, checked separately
    // on read using BCrypt. Include prior records to detect reordering.
    if (bytes.size() - at < 32) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr; BCRYPT_HASH_HANDLE hash = nullptr; Digest digest{};
    bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0 &&
              BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                             static_cast<ULONG>(at), 0) >= 0 &&
              BCryptFinishHash(hash, digest.data(), 32, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok || std::memcmp(bytes.data() + at, digest.data(), 32)) return false;
    offset = at + 32; last = std::move(next); ++expected_phase;
  }
  if (!offset) return false;
  *result = std::move(last); return true;
}
bool JournalPath(const std::wstring& path) {
  std::wstring full;
  return FullPath(path, &full) && full == path &&
         PlainAncestors(ParentDirectory(path));
}
bool AppendJournal(HANDLE file, const UpgradeRecord& record) {
  LARGE_INTEGER end{};
  if (!SetFilePointerEx(file, end, nullptr, FILE_END)) return false;
  const std::string encoded = EncodeJournal(record);
  if (!Write(file, encoded.data(), static_cast<DWORD>(encoded.size()))) return false;
  Digest digest;
  if (!Hash(file, &digest) || !SetFilePointerEx(file, end, nullptr, FILE_END) ||
      !Write(file, digest.data(), 32) || !FlushFileBuffers(file)) return false;
  std::string bytes; UpgradeRecord check;
  return ReadAll(file, &bytes) && DecodeJournal(bytes, &check) && check.phase == record.phase &&
         check.attempt == record.attempt && check.backup_directory == record.backup_directory;
}
}  // namespace

bool CreateUpgradeJournal(const std::wstring& path, const UpgradeRecord& record) {
  if (!JournalPath(path) || !ValidRecord(record) || record.phase != UpgradePhase::kLegacy) return false;
  Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                          FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, nullptr));
  return file.h != INVALID_HANDLE_VALUE && AppendJournal(file.h, record) &&
         FlushDirectory(ParentDirectory(path));
}
bool ReadUpgradeJournal(const std::wstring& path, UpgradeRecord* record) {
  if (!record || !JournalPath(path)) return false;
  Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  BY_HANDLE_FILE_INFORMATION info; std::string bytes;
  return file.h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file.h, &info) &&
         !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
         ReadAll(file.h, &bytes) && DecodeJournal(bytes, record);
}
bool AdvanceUpgradeJournal(const std::wstring& path, const UpgradeRecord& expected, UpgradePhase next) {
  if (!JournalPath(path) || !ValidRecord(expected) || expected.phase == UpgradePhase::kCoreActive ||
      static_cast<int>(next) != static_cast<int>(expected.phase) + 1) return false;
  Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, nullptr));
  BY_HANDLE_FILE_INFORMATION info; std::string bytes; UpgradeRecord actual;
  if (file.h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file.h, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
      !ReadAll(file.h, &bytes) || !DecodeJournal(bytes, &actual) || actual.phase != expected.phase ||
      actual.attempt != expected.attempt || actual.backup_directory != expected.backup_directory) return false;
  actual.phase = next; return AppendJournal(file.h, actual);
}

bool RollbackHoldAbsent(const std::wstring& user_data_directory) {
  std::wstring root;
  if (!FullPath(user_data_directory, &root)) return false;
  for (const auto& path : {root + L".data-core-rejoin", ParentDirectory(root) + L".data-core-rejoin"}) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
  }
  return true;
}

bool LegacyStartupAllowed(const std::wstring& user_data_directory) {
  std::wstring root;
  if (!FullPath(user_data_directory, &root)) return false;
  auto absent = [](const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
  };
  if (!absent(root + L".data-core-upgrade")) return false;
  // Rollback preparation reserves both the envelope and its working payload
  // before copying. Unknown/partial holds also block; no timeout clears them.
  if (!RollbackHoldAbsent(root)) return false;
  if (absent(root)) return true;
  if (!PlainAncestors(root) || !absent(root + L"\\PhiDataCoreMigration")) return false;
  const std::wstring users = root + L"\\Phi\\users";
  if (absent(users)) return true;
  if (!PlainAncestors(users)) return false;
  WIN32_FIND_DATAW item;
  HANDLE search = FindFirstFileW((users + L"\\*").c_str(), &item);
  if (search == INVALID_HANDLE_VALUE) return false;
  bool ok = true;
  do {
    const std::wstring name = item.cFileName;
    if (name == L"." || name == L"..") continue;
    if (item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { ok = false; break; }
    if (!(item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    // Even a partial, empty core directory means recovery must run before
    // legacy data or either sync engine can open. No silent fallback.
    if (!absent(users + L"\\" + name + L"\\dataCore")) { ok = false; break; }
  } while (FindNextFileW(search, &item));
  if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = false;
  FindClose(search); return ok;
}

bool VerifyBackup(const std::wstring& destination) {
  std::wstring path;
  if (!FullPath(destination, &path) || !PlainAncestors(path)) return false;
  const DWORD attrs = GetFileAttributesW((path + kSeal).c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
  Handle seal(CreateFileW((path + kSeal).c_str(), GENERIC_READ, FILE_SHARE_READ,
                         nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  std::string expected;
  if (seal.h == INVALID_HANDLE_VALUE || !Manifest(path + kPayload, &expected)) return false;
  LARGE_INTEGER size;
  if (!GetFileSizeEx(seal.h, &size) || size.QuadPart != static_cast<LONGLONG>(expected.size())) return false;
  std::array<char, 65536> buffer;
  size_t offset = 0;
  while (offset < expected.size()) {
    DWORD count = static_cast<DWORD>(std::min(buffer.size(), expected.size() - offset));
    DWORD read = 0;
    if (!ReadFile(seal.h, buffer.data(), count, &read, nullptr) || read != count ||
        std::memcmp(buffer.data(), expected.data() + offset, count)) return false;
    offset += count;
  }
  return true;
}

bool CreateVerifiedBackup(const std::wstring& source,
                          const std::wstring& destination) {
  std::wstring src, dst;
  if (!FullPath(source, &src) || !FullPath(destination, &dst) ||
      !PlainAncestors(src) ||
      !PlainAncestors(ParentDirectory(dst))) return false;
  if (WithinOrEqual(dst, src) || WithinOrEqual(src, dst)) return false;
  std::vector<std::wstring> files, dirs;
  if (!Inventory(src, &files, &dirs)) return false;
  std::vector<File> locked;
  for (const auto& name : files) {
    auto handle = std::make_unique<Handle>(CreateFileW((src + L"\\" + name).c_str(),
        GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (handle->h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(handle->h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return false;
    locked.push_back({name, std::move(handle)});
  }
  if (!CreateDirectoryW(dst.c_str(), nullptr) ||
      !CreateDirectoryW((dst + kPayload).c_str(), nullptr)) return false;
  for (const auto& name : dirs)
    if (!CreateDirectoryW((dst + kPayload + L"\\" + name).c_str(), nullptr)) return false;
  for (const auto& file : locked) {
    Handle target(CreateFileW((dst + kPayload + L"\\" + file.relative).c_str(),
        GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (target.h == INVALID_HANDLE_VALUE) return false;
    std::array<char, 65536> buffer;
    for (;;) {
      DWORD read = 0;
      if (!ReadFile(file.handle->h, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) return false;
      if (!read) break;
      if (!Write(target.h, buffer.data(), read)) return false;
    }
    Digest original, copy;
    if (!FlushFileBuffers(target.h) || !Hash(file.handle->h, &original) ||
        !Hash(target.h, &copy) || original != copy) return false;
  }
  // Flush child directory entries before publishing the seal. Unsupported
  // filesystems or denied directory handles block, never become a no-op.
  for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
    if (!FlushDirectory(dst + kPayload + L"\\" + *it)) return false;
  if (!FlushDirectory(dst + kPayload) || !FlushDirectory(dst) ||
      !FlushDirectory(ParentDirectory(dst))) return false;
  std::vector<std::wstring> after_files, after_dirs;
  if (!Inventory(src, &after_files, &after_dirs) || files != after_files || dirs != after_dirs) return false;
  std::string manifest;
  if (!Manifest(dst + kPayload, &manifest) || manifest.size() > MAXDWORD) return false;
  {
    Handle seal(CreateFileW((dst + L"\\backup.pending").c_str(), GENERIC_WRITE, 0,
                           nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (seal.h == INVALID_HANDLE_VALUE ||
        !Write(seal.h, manifest.data(), static_cast<DWORD>(manifest.size())) ||
        !FlushFileBuffers(seal.h)) return false;
  }
  if (!MoveFileExW((dst + L"\\backup.pending").c_str(), (dst + kSeal).c_str(), MOVEFILE_WRITE_THROUGH)) return false;
  return FlushDirectory(dst) && FlushDirectory(ParentDirectory(dst)) && VerifyBackup(dst);
}
bool PrepareActiveRollback(const std::wstring& old_backup,
                           const std::wstring& current_tree,
                           const std::wstring& retained_current,
                           const std::wstring& restored_old) {
  // Never reserve a hold or copy inside another generation/backup. In
  // particular, a mistyped restore target must not block the live account.
  // The hold is a fifth filesystem object, not merely metadata for the
  // restored envelope. It too must be disjoint before any output is created.
  std::array<std::wstring,5> roots;
  const std::array<const std::wstring*,4> inputs={&old_backup,&current_tree,&retained_current,&restored_old};
  for(size_t i=0;i<inputs.size();++i)if(!FullPath(*inputs[i],&roots[i]))return false;
  if(!FullPath(roots[3]+L".data-core-rejoin",&roots[4]))return false;
  for(size_t i=0;i<roots.size();++i)for(size_t j=0;j<roots.size();++j) {
    if(i==j)continue;
    if(WithinOrEqual(roots[j],roots[i]))return false;
  }
  const auto& backup=roots[0];const auto& current=roots[1];
  const auto& retained=roots[2];const auto& restored=roots[3];const auto& hold=roots[4];
  if (!VerifyBackup(backup)) return false;
  // Existing archives are never overwritten. Resume only if they still match
  // every byte and entry of the quiescent current generation.
  if (GetFileAttributesW(retained.c_str()) == INVALID_FILE_ATTRIBUTES) {
    if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
      return false;
    if (!CreateVerifiedBackup(current, retained)) return false;
  }
  std::string live, kept;
  if (!VerifyBackup(retained) || !Manifest(current, &live) ||
      !Manifest(retained + kPayload, &kept) || live != kept) return false;
  // A verified pre-upgrade snapshot contains valid OLD credentials/cursors.
  // Byte-for-byte restoration is not permission to resume network writes.
  // Persist the hold before a restored tree can exist, outside its sealed
  // payload. There is intentionally no release operation until rejoin/replay
  // and older-client enforcement have been validated end-to-end.
  if (!EnsureControlDirectory(hold)) return false;
  if (GetFileAttributesW(restored.c_str()) == INVALID_FILE_ATTRIBUTES) {
    if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
      return false;
    if (!PrepareRollbackCopy(backup, restored)) return false;
  }
  std::string old_manifest, restored_manifest;
  return VerifyBackup(backup) && VerifyBackup(restored) &&
         Manifest(backup + kPayload, &old_manifest) &&
         Manifest(restored + kPayload, &restored_manifest) && old_manifest == restored_manifest &&
         VerifyBackup(retained) && Manifest(current, &live) &&
         Manifest(retained + kPayload, &kept) && live == kept &&
         PlainAncestors(hold);
}

bool PrepareRollbackCopy(const std::wstring& backup,
                         const std::wstring& destination) {
  if (!VerifyBackup(backup) ||
      !CreateVerifiedBackup(backup + kPayload, destination)) return false;
  // Independently compare the exact canonical inventories and hashes; a
  // changed old snapshot never silently becomes the restored generation.
  std::string original, restored;
  return VerifyBackup(backup) && VerifyBackup(destination) &&
         Manifest(backup + kPayload, &original) &&
         Manifest(destination + kPayload, &restored) && original == restored;
}

bool EnsureControlDirectory(const std::wstring& input) {
  std::wstring path;
  if (!FullPath(input, &path) || !PlainAncestors(ParentDirectory(path))) return false;
  if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
  return PlainAncestors(path) && FlushDirectory(path) && FlushDirectory(ParentDirectory(path));
}

WindowsUpgradeHost::WindowsUpgradeHost(std::wstring user_data, std::wstring backup,
                                       UpgradeKernel& kernel)
    : user_data_(std::move(user_data)), backup_(std::move(backup)), kernel_(kernel) {}

bool WindowsUpgradeHost::AcquireLease() {
  if (!RollbackHoldAbsent(user_data_)) return false;
  if (lease_) return true;
  std::wstring source, backup;
  if (!FullPath(user_data_, &source) || !FullPath(backup_, &backup) ||
      !PlainAncestors(source) || !PlainAncestors(ParentDirectory(backup))) return false;
  if (WithinOrEqual(source, backup) || WithinOrEqual(backup, source)) return false;
  auto lease = std::make_shared<AccountWriterLease>();
  if (!lease->Acquire(source) || !RollbackHoldAbsent(source)) return false;
  user_data_ = std::move(source); backup_ = std::move(backup);
  journal_ = user_data_ + L".data-core-upgrade\\upgrade.journal";
  lease_ = std::move(lease);
  return true;
}
bool WindowsUpgradeHost::QuiesceLegacy() {
  quiesced_ = lease_ && kernel_.QuiesceAllLegacyWriters();
  return quiesced_;
}
namespace {
// This is only called for a completed cold login before its first
// snapshot. An existing empty/partial localDB is never a blank account.
bool PrepareColdStore(const std::wstring& root, const std::wstring& folder,
                       const std::wstring& live, const std::wstring& supplement) {
  const auto local = live + L"\\localDB";
  if (GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES)
    return PlainAncestors(local) &&
           GetFileAttributesW((local + L"\\LocalStore.sqlite").c_str()) != INVALID_FILE_ATTRIBUTES;
#if defined(PHI_DATA_CORE_LINKED)
  if (GetLastError() != ERROR_FILE_NOT_FOUND || !PlainAncestors(live)) return false;
  std::vector<std::wstring> files, dirs;
  if (!Inventory(live, &files, &dirs) ||
      files != std::vector<std::wstring>{L"defaults\\account_defaults.json"} ||
      dirs != std::vector<std::wstring>{L"defaults"}) return false;
  // Existing preferences referring to Spaces or other previous work
  // are evidence of an incomplete legacy tree, not an empty account.
  std::string raw;
  if (!PhiReadFileBytes(live + L"\\defaults\\account_defaults.json", &raw)) return false;
  auto defaults = base::JSONReader::ReadDict(raw,base::JSON_PARSE_RFC);
  if (!defaults || defaults->FindInt("loginPhase") != 6) return false;
#if defined(PHI_DATA_CORE_SYNTHETIC_TEST)
  defaults->Remove("witness");
#endif
  if (defaults->size() != 1) return false;
  const auto state = root + L"\\Phi\\syncstate\\" + folder + L".json";
  if (GetFileAttributesW(state.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
  const auto error = GetLastError();
  if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
  if (GetFileAttributesW(supplement.c_str()) != INVALID_FILE_ATTRIBUTES ||
      GetLastError() != ERROR_FILE_NOT_FOUND ||
      !CreateVerifiedBackup(root, supplement + L"-before-init")) return false;
  const auto pending = supplement + L"-new-store";
  if (!CreateDirectoryW(pending.c_str(), nullptr)) return false;
  store::LocalStore db;
  if (db.Open(base::WideToUTF8(pending)) != store::LocalStore::OpenResult::kOk)
    return false;
  // Core-routed startup bypasses PhiSpaceManager's legacy first-launch
  // bootstrap. Create the shared Default profile/Space root before sealing.
  if (!db.EnsureDefaultSpace(store::kDefaultProfileId) ||
      db.BookmarkRoot(store::kDefaultProfileId, store::kDefaultSpaceId, true).empty())
    return false;
  db.Close();
  if (db.Open(base::WideToUTF8(pending)) != store::LocalStore::OpenResult::kOk ||
      !db.FindProfile(store::kDefaultProfileId) ||
      !db.FindSpace(store::kDefaultSpaceId) ||
      db.ExistingBookmarkRoot(store::kDefaultProfileId, store::kDefaultSpaceId).empty())
    return false;
  db.Close();
  return MoveFileExW(pending.c_str(), local.c_str(), MOVEFILE_WRITE_THROUGH) &&
         FlushDirectory(live);
#else
  return false;
#endif
}
}  // namespace

bool WindowsUpgradeHost::RemountActive(const std::wstring& sibling, bool cold_import) {
  UpgradeRecord record;
  if (loaded_ || !AcquireLease() || !QuiesceLegacy() ||
      !ReadUpgradeJournal(journal_, &record) ||
      record.phase != UpgradePhase::kCoreActive ||
      record.backup_directory != backup_ || !RollbackHoldAbsent(user_data_))
    return false;
  attempt_ = record.attempt;
  phase_ = record.phase;
  loaded_ = true;
  if (!sibling.empty()) {
    if (sibling.find_first_of(L"\\/:") != std::wstring::npos ||
        sibling.find(L'\0') != std::wstring::npos || sibling.back()==L'.' ||
        sibling.back()==L' ' || sibling==L"default-account-id") return false;
    const auto relative=L"\\Phi\\users\\"+sibling;
    const auto live=user_data_+relative;
    const auto control=live+L"\\dataCore";
    if (!VerifyBackup()) return false;
    const bool missing = GetFileAttributesW(control.c_str()) == INVALID_FILE_ATTRIBUTES;
    if (missing && GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    const auto reservation = ParentDirectory(journal_) + L"\\first-" + sibling;
    if (GetFileAttributesW((backup_ + kPayload + relative).c_str()) == INVALID_FILE_ATTRIBUTES) {
      // An account added after the original seal needs its own immutable
      // import source. Never capture a running profile, even on first login.
      if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
      const auto supplement = ParentDirectory(journal_) + L"\\account-" + sibling;
      if (missing) {
        if (!cold_import || GetFileAttributesW(reservation.c_str()) != INVALID_FILE_ATTRIBUTES ||
            GetLastError() != ERROR_FILE_NOT_FOUND ||
            !PrepareColdStore(user_data_, sibling, live, supplement) ||
            !CreateVerifiedBackup(user_data_, supplement)) return false;
        std::string before, after;
        if (!Manifest(user_data_, &before) || !Manifest(supplement + kPayload, &after) ||
            before != after) return false;
      } else if (!PlainAncestors(reservation)) {
        return false;
      }
      backup_ = supplement;
    }
    if (missing) {
      // Never repair a partial control directory or silently replay an old
      // snapshot after account removal. Claim this import exactly once.
      if (!VerifyBackup()) return false;
      std::string current,sealed;
      if (!Manifest(live,&current) || !Manifest(backup_+kPayload+relative,&sealed) ||
          current!=sealed || !RollbackHoldAbsent(user_data_) ||
          !CreateDirectoryW(reservation.c_str(),nullptr) ||
          !FlushDirectory(ParentDirectory(reservation)) ||
          !kernel_.ImportVerifiedBackup(backup_+kPayload,attempt_)) return false;
    }
  }
  return RollbackHoldAbsent(user_data_) && MountCore();
}

bool WindowsUpgradeHost::ReadPhase(UpgradePhase* phase) {
  loaded_ = false;
  if (!phase || !lease_ || !quiesced_) return false;
  const auto reservation = ParentDirectory(journal_);
  if (GetFileAttributesW(reservation.c_str()) == INVALID_FILE_ATTRIBUTES) {
    const DWORD error = GetLastError();
    if ((error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) ||
        !LegacyStartupAllowed(user_data_)) return false;
    // The journal lives outside the backed-up tree: the rollback snapshot
    // contains only pre-upgrade data, not this attempt's recovery markers.
    if (!CreateDirectoryW(reservation.c_str(), nullptr) ||
        !FlushDirectory(ParentDirectory(reservation))) return false;
    UpgradeRecord record;
    record.backup_directory = backup_;
    if (BCryptGenRandom(nullptr, record.attempt.data(),
                        static_cast<ULONG>(record.attempt.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
        !CreateUpgradeJournal(journal_, record)) return false;
  }
  UpgradeRecord record;
  // Empty reservations, torn journals and a changed backup destination are
  // retained and blocked. Never manufacture a replacement attempt on retry.
  if (!ReadUpgradeJournal(journal_, &record) || record.backup_directory != backup_) return false;
  attempt_ = record.attempt; phase_ = record.phase; *phase = phase_; loaded_ = true;
  return true;
}
bool WindowsUpgradeHost::SavePhase(UpgradePhase phase) {
  if (!loaded_ || !quiesced_ || !lease_ || !VerifyBackup() ||
      (phase == UpgradePhase::kCoreActive && !CoreHasAuthority())) return false;
  // A pre-import crash can leave a sealed snapshot while an older build
  // changes legacy files. Before granting permission to start import, the
  // live tree must still match. Once importing, the kernel writes control
  // files into this tree and must reconcile its own attempt on restart.
  if (phase == UpgradePhase::kImporting) {
    std::string live, snapshot;
    if (!Manifest(user_data_, &live) || !Manifest(backup_ + kPayload, &snapshot) ||
        live != snapshot) return false;
  }
  UpgradeRecord expected{phase_, attempt_, backup_};
  // A failed durable append has unknown outcome; force a disk read next time.
  loaded_ = false;
  if (!AdvanceUpgradeJournal(journal_, expected, phase)) return false;
  phase_ = phase; loaded_ = true;
  return true;
}
bool WindowsUpgradeHost::BackupAndVerify() {
  if (!loaded_ || !quiesced_ || phase_ != UpgradePhase::kLegacy) return false;
  if (GetFileAttributesW(backup_.c_str()) == INVALID_FILE_ATTRIBUTES) {
    const DWORD error = GetLastError();
    if ((error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) ||
        !RollbackHoldAbsent(user_data_)) return false;
    if (!primary_.empty()) {
      if (primary_.find_first_of(L"\\/:") != std::wstring::npos ||
          primary_.find(L'\0') != std::wstring::npos || primary_.back()==L'.' ||
          primary_.back()==L' ' || primary_==L"default-account-id" ||
          !PrepareColdStore(user_data_, primary_, user_data_ + L"\\Phi\\users\\" + primary_,
                            ParentDirectory(journal_) + L"\\primary")) return false;
    }
    if (!CreateVerifiedBackup(user_data_, backup_)) return false;
  }
  // A crash after sealing but before journalling can reuse only an exact
  // snapshot of the still-quiescent source. Partial backups stay untouched.
  std::string source, copy;
  return data_core::VerifyBackup(backup_) && Manifest(user_data_, &source) &&
         Manifest(backup_ + kPayload, &copy) && source == copy;
}
bool WindowsUpgradeHost::VerifyBackup() {
  return loaded_ && quiesced_ && lease_ && data_core::VerifyBackup(backup_);
}
bool WindowsUpgradeHost::ImportOrResumeAndVerify() {
  return phase_ == UpgradePhase::kImporting && VerifyBackup() &&
         kernel_.ImportVerifiedBackup(backup_ + kPayload, attempt_);
}
bool WindowsUpgradeHost::CoreHasAuthority() {
  return loaded_ && quiesced_ && lease_ && kernel_.HasCoreAuthority(backup_ + kPayload, attempt_);
}
bool WindowsUpgradeHost::MountCore() {
  return phase_ == UpgradePhase::kCoreActive && VerifyBackup() &&
         CoreHasAuthority() && kernel_.Mount(lease_);
}

}  // namespace phi_client::data_core
#endif
