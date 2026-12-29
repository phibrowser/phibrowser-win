// Probe the built client's actual pre-Chrome entry point in a child process.
#include <windows.h>
#include <cstdio>
#include <string>
struct Dialog { DWORD pid; bool seen = false; };
BOOL CALLBACK CloseOwnDialog(HWND hwnd, LPARAM arg) {
  auto* d = reinterpret_cast<Dialog*>(arg); DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  wchar_t cls[64]{}; GetClassNameW(hwnd, cls, 64);
  if (pid == d->pid && std::wstring(cls) == L"#32770") {
    d->seen = true;
    if (HWND button = GetDlgItem(hwnd, IDOK)) PostMessageW(button, BM_CLICK, 0, 0);
    else PostMessageW(hwnd, WM_CLOSE, 0, 0);
  }
  return TRUE;
}
int wmain(int argc, wchar_t** argv) {
  if (argc == 4 && std::wstring(argv[1]) == L"--child") {
    HMODULE dll = LoadLibraryW(argv[2]); if (!dll) return 3;
    auto init = reinterpret_cast<void(*)(const wchar_t*)>(GetProcAddress(dll, "PhiClientInitialize"));
    if (!init) return 4;
    init(argv[3]); return 0;
  }
  if (argc != 3) return 2;
  const std::wstring root = argv[2];
  if (!CreateDirectoryW(root.c_str(), nullptr)) return 5;
  FILE* log = nullptr; _wfreopen_s(&log, (root + L"\\probe.log").c_str(), L"w", stdout);
  setvbuf(stdout, nullptr, _IONBF, 0);
  // This real OS probe establishes whether directory flush is available with
  // an ordinary account handle. It does not claim power-loss durability.
  HANDLE directory = CreateFileW(root.c_str(), GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  const DWORD open_error = directory == INVALID_HANDLE_VALUE ? GetLastError() : 0;
  BOOL flushed = directory != INVALID_HANDLE_VALUE && FlushFileBuffers(directory);
  const DWORD flush_error = directory != INVALID_HANDLE_VALUE && !flushed ? GetLastError() : 0;
  if (directory != INVALID_HANDLE_VALUE) CloseHandle(directory);
  std::printf("directory flush probe: open_error=%lu flushed=%d flush_error=%lu\n",open_error,flushed,flush_error);
  wchar_t executable[32768]; GetModuleFileNameW(nullptr, executable, 32768);
  for (int blocked : {0, 1}) {
    if (blocked && !CreateDirectoryW((root + L"\\PhiDataCoreMigration").c_str(), nullptr)) return 6;
    std::wstring command = L"\"" + std::wstring(executable) + L"\" --child \"" + argv[1] + L"\" \"" + root + L"\"";
    STARTUPINFOW startup{sizeof(startup)}; PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return 7;
    Dialog dialog{process.dwProcessId}; DWORD wait = WAIT_TIMEOUT;
    for (int i = 0; i != 100 && wait == WAIT_TIMEOUT; ++i) {
      EnumWindows(CloseOwnDialog, reinterpret_cast<LPARAM>(&dialog));
      wait = WaitForSingleObject(process.hProcess, 200);
    }
    if (wait != WAIT_OBJECT_0) {
      std::printf("TIMEOUT reserved=%d pid=%lu dialog_seen=%d\n",blocked,process.dwProcessId,dialog.seen);
      TerminateProcess(process.hProcess, 8); WaitForSingleObject(process.hProcess, 5000);
      CloseHandle(process.hThread); CloseHandle(process.hProcess); return 8;
    }
    DWORD code; GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    std::printf("client startup: reserved=%d exit=%lu own_dialog=%d\n",blocked,code,dialog.seen);
    if ((!blocked && code != 0) || (blocked && (code != ERROR_REVISION_MISMATCH || !dialog.seen))) return 9;
  }
  std::puts("PASS actual client Initialize permits legacy and blocks reserved upgrade before ChromeMain");
  return 0;
}
