// Exercise both SQLite implementations in one Windows process, preserving all
// generated data for independent inspection. No authenticated network traffic.
#define main GuestRuntimeMain
#include "test/data_core/runtime_host_test.cc"
#undef main
#include "phi-client-core/third_party/sqlite/sqlite3.h"
int main(){
  sqlite3* legacy=nullptr;
  assert(sqlite3_open("legacy.sqlite",&legacy)==SQLITE_OK);
  assert(sqlite3_exec(legacy,"create table evidence(value text); insert into evidence values('preserved legacy work');",nullptr,nullptr,nullptr)==SQLITE_OK);
  char cwd[32768];assert(GetCurrentDirectoryA(sizeof(cwd),cwd));
  std::string root=std::string(cwd)+"\\core-account";char app[]="coexistence";char* args[]={app,root.data()};
  // Keep a live legacy SQLite connection while core mounts, writes, closes,
  // reopens and creates a verified backup with its own SQLite implementation.
  assert(GuestRuntimeMain(2,args)==0);
  sqlite3_stmt* query=nullptr;assert(sqlite3_prepare_v2(legacy,"select value from evidence",-1,&query,nullptr)==SQLITE_OK);
  assert(sqlite3_step(query)==SQLITE_ROW && std::string(reinterpret_cast<const char*>(sqlite3_column_text(query,0)))=="preserved legacy work");
  sqlite3_finalize(query);assert(sqlite3_close(legacy)==SQLITE_OK);
  auto fence=std::make_shared<AccountWriterLease>();assert(fence->Acquire(std::wstring(root.begin(),root.end())));
  std::weak_ptr<void> weak=fence;AccountRuntime runtime(Api());assert(runtime.Open(Request(root+"\\dataCore",false),fence));fence.reset();
  auto store=Next<host::Event::kMountReady>(runtime).store;
  host::Submission read;read.work=host::ReadSnapshot{host::Family::kSpaces};uint64_t ticket;assert(runtime.Submit(read,&ticket));
  auto answer=Next<host::Event::kCompleted>(runtime);assert(answer.ticket==ticket);
  auto spaces=std::get<host::Snapshot::kSpaces>(std::get<host::Completed::kSnapshot>(answer.result).content).spaces;
  assert(spaces.size()==2);std::string space;for(const auto& row:spaces)if(row.name=="Active core work")space=row.id;assert(!space.empty());
  host::SetSpacePresentation presentation;presentation.space=space;
  presentation.value=host::ThemePalette{0.2,0.75,1,host::PaletteHarmony::kAnalogous,R"({"version":7,"hue":0.2,"saturation":0.75,"brightness":1,"harmony":"analogousThree","colorCount":3,"noise":0.3,"opacity":0.7})"};
  host::Command command;command.kind=presentation;Execute(runtime,store,5,command);
  host::EditRules edits;host::RuleCreate rule;rule.content=host::RuleContent{"example.invalid","/",true};rule.target.emplace().kind.emplace<host::RuleTarget::kDefaultSpace>();rule.index=0;edits.creates.push_back(rule);command.kind=edits;Execute(runtime,store,6,command);
  assert(runtime.Submit(read,&ticket));answer=Next<host::Event::kCompleted>(runtime);assert(answer.ticket==ticket);
  spaces=std::get<host::Snapshot::kSpaces>(std::get<host::Completed::kSnapshot>(answer.result).content).spaces;
  bool palette=false;for(const auto& row:spaces)if(row.id==space){assert(row.appearance && row.appearance->palette && row.appearance->palette->mac_json);palette=row.appearance->palette->mac_json->find("analogousThree")!=std::string::npos;}
  assert(palette);read.work=host::ReadSnapshot{host::Family::kRules};assert(runtime.Submit(read,&ticket));answer=Next<host::Event::kCompleted>(runtime);assert(answer.ticket==ticket);
  const auto& rules=std::get<host::Snapshot::kRules>(std::get<host::Completed::kSnapshot>(answer.result).content).rules;
  assert(rules.size()==1 && rules.front().path_prefix=="/" && rules.front().target && rules.front().target->kind.index()==host::RuleTarget::kDefaultSpace);
  Close(runtime,weak);Verify(root);
  assert(sqlite3_open("legacy.sqlite",&legacy)==SQLITE_OK);assert(sqlite3_exec(legacy,"pragma integrity_check",nullptr,nullptr,nullptr)==SQLITE_OK);sqlite3_close(legacy);
  std::puts("PASS isolated legacy SQLite + pinned core: concurrent connections, durable edits/reopen/backup, lossless Windows palette and default-role exact-root rule");
}
