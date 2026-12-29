#include "client/phi_tab_archive_store.h"
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include "third_party/sqlite/sqlite3.h"

int main(int argc, char**) {
  namespace fs = std::filesystem;
  const fs::path root = fs::current_path() / L"archive-durability";
  if (argc == 2) {
    phi_client::PhiTabArchiveStore archive;
    assert(archive.Open(root.string()));
    auto record = archive.Get("durable-record");
    assert(record && archive.ReserveRestore("operation-1", "work", {*record}));
    // No destructors or clean SQLite close: model loss after reservation.
    ::TerminateProcess(::GetCurrentProcess(), 77);
    return 1;
  }
  assert(!fs::exists(root));
  assert(fs::create_directory(root));
  phi_client::PhiTabArchiveRecord record;
  record.id = "durable-record";
  record.source_profile_id = "Default";
  record.source_space_id = "work";
  record.members.push_back({"https://example.test/", "Test"});
  {
    phi_client::PhiTabArchiveStore archive;
    assert(archive.Open(root.string()));
    assert(archive.Save(record));
    auto stale = archive.Get(record.id);
    assert(stale);
    record.members[0].title = "New title";
    assert(archive.Save(record));
    assert(!archive.ReserveRestore("stale-operation", "work", {*stale}));
    archive.Close();
  }
  wchar_t module[MAX_PATH] = {};
  assert(::GetModuleFileNameW(nullptr, module, MAX_PATH));
  std::wstring command = L"\"" + std::wstring(module) + L"\" --crash-child";
  STARTUPINFOW startup{}; startup.cb = sizeof(startup);
  PROCESS_INFORMATION child{};
  assert(::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0,
                          nullptr, nullptr, &startup, &child));
  assert(::WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0);
  DWORD status = 0;
  assert(::GetExitCodeProcess(child.hProcess, &status) && status == 77);
  ::CloseHandle(child.hThread); ::CloseHandle(child.hProcess);
  {
    phi_client::PhiTabArchiveStore archive;
    assert(archive.Open(root.string()));
    const auto found = archive.Get(record.id);
    assert(found && found->members.size() == 1 &&
           found->members[0].url == "https://example.test/");
    bool held = false;
    assert(archive.HasUnresolvedRestore(&held) && held);
    std::optional<phi_client::PhiTabArchiveRestoreHold> evidence;
    assert(archive.ReadUnresolvedRestore(&evidence) && evidence);
    assert(evidence->operation == "operation-1" && evidence->space_id == "work" &&
           evidence->entry_ids == std::vector<std::string>{record.id});
    assert(!archive.Remove({record.id}));
    assert(!archive.Save(record));
    assert(!archive.RemoveProfile("Default"));
    assert(!archive.ReserveRestore("other", "work", {*found}));
    assert(!archive.CompleteRestore("operation-1", {"wrong"}));
    sqlite3* fault = nullptr;
    assert(sqlite3_open((root / L"TabArchive.sqlite").string().c_str(), &fault) == SQLITE_OK);
    assert(sqlite3_exec(fault,
        "INSERT INTO phiArchiveRestoreEntry(operation,entryId,restored) "
        "VALUES('operation-1','missing-record',0);", nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(!archive.ReadUnresolvedRestore(&evidence));
    assert(sqlite3_exec(fault,
        "DELETE FROM phiArchiveRestoreEntry WHERE entryId='missing-record';",
        nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(sqlite3_exec(fault,
        "CREATE TRIGGER deny_restore_delete BEFORE DELETE ON tabArchive "
        "BEGIN SELECT RAISE(ABORT,'injected'); END;", nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(!archive.CompleteRestore("operation-1", {record.id}));
    assert(archive.HasUnresolvedRestore(&held) && held && archive.Get(record.id));
    assert(sqlite3_exec(fault, "DROP TRIGGER deny_restore_delete;", nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(sqlite3_close(fault) == SQLITE_OK);
    assert(archive.CompleteRestore("operation-1", {record.id}));
    assert(archive.CompleteRestore("operation-1", {record.id}));
    assert(!archive.CompleteRestore("operation-1", {}));
    assert(archive.HasUnresolvedRestore(&held) && !held);
    assert(archive.ReadUnresolvedRestore(&evidence) && !evidence);
    assert(!archive.Get(record.id));
  }
  {
    phi_client::PhiTabArchiveStore archive;
    assert(archive.Open(root.string()));
    assert(archive.CompleteRestore("operation-1", {record.id}));
    assert(!archive.CompleteRestore("operation-1", {}));
    bool held = true;
    assert(archive.HasUnresolvedRestore(&held) && !held);
  }
  std::puts("PASS archive durable restore hold, conflict refusal and exact idempotent completion");
}
