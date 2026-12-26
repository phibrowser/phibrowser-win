// Real pinned ABI and the schema-generated codec. Synthetic guest accounts only.
#include "client/phi_data_core_runtime.h"
#include "client/phi_data_core_migration.h"
#include <windows.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string>
using namespace phi_client::data_core;
CoreApi Api() { return {phi_core_info_v1, phi_core_open_v1, phi_core_poll_v1,
    phi_core_submit_v1, phi_core_complete_effect_v1, phi_core_begin_close_v1, phi_core_join_close_v1, phi_core_buffer_free_v1}; }
host::OpenRequest Request(const std::string& path, bool fresh) {
  host::OpenRequest r; r.backend_identity="synthetic"; r.account_storage_id="guest-runtime-test";
  r.control_directory=path; r.data_file="data.sqlite"; r.no_legacy_source=fresh; return r;
}
template<size_t I> auto Next(AccountRuntime& runtime) {
  for(int i=0;i<1000;++i) {
    std::optional<host::Event> e; assert(runtime.Poll(&e));
    if(e) {
      assert(e->kind.index()!=host::Event::kMountUnavailable);
      if(auto* effect=std::get_if<host::Event::kEffect>(&e->kind)) {
        assert(runtime.CompleteEffect(DeclinedEffect(*effect)));
      }
      if(auto* value=std::get_if<I>(&e->kind)) return *value;
    }
    Sleep(10);
  }
  std::abort();
}
void Execute(AccountRuntime& runtime, const std::string& store, int op, host::Command command) {
  host::ExecuteCommand execute; execute.operation=std::string(16,op); execute.store=store;
  execute.command=std::move(command); host::Submission s; s.work=std::move(execute);
  uint64_t ticket; assert(runtime.Submit(s,&ticket));
  auto completed=Next<host::Event::kCompleted>(runtime); assert(completed.ticket==ticket);
  auto* outcome=std::get_if<host::Completed::kOutcome>(&completed.result);
  assert(outcome && outcome->kind.index()!=host::Outcome::kRejected && outcome->kind.index()!=0);
}
void Close(AccountRuntime& runtime,std::weak_ptr<void> fence) {
  for(int i=0;i<1000;++i) {
    std::optional<host::JoinResult> result;
    if(runtime.Close(10,&result)) { assert(result && fence.expired()); return; }
    assert(!fence.expired()); uint64_t ticket; assert(!runtime.Submit({},&ticket));
  }
  std::abort();
}
void Verify(const std::string& root) {
  std::wstring wroot(root.begin(),root.end());
  auto fence=std::make_shared<AccountWriterLease>(); assert(fence->Acquire(wroot));
  std::weak_ptr<void> weak=fence; AccountRuntime runtime(Api());
  assert(runtime.Open(Request(root+"\\dataCore",false),fence)); fence.reset();
  Next<host::Event::kMountReady>(runtime);
  host::Submission s; s.work=host::ReadSnapshot{host::Family::kSpaces};
  uint64_t ticket; assert(runtime.Submit(s,&ticket));
  auto answer=Next<host::Event::kCompleted>(runtime); assert(answer.ticket==ticket);
  const auto& snapshot=std::get<host::Completed::kSnapshot>(answer.result);
  const auto& spaces=std::get<host::Snapshot::kSpaces>(snapshot.content).spaces;
  assert(std::any_of(spaces.begin(),spaces.end(),[](const host::SpaceRow& s){
    return s.name=="Active core work" && s.profile=="Default" && s.color_hex=="#112233";
  }));
  Close(runtime,weak);
}
int main(int argc,char**argv) {
  const bool crash=argc==3 && std::string(argv[1])=="--crash-after-edit";
  assert(argc==2 || crash || (argc==3 && std::string(argv[1])=="--verify"));
  if(argc==3 && !crash) { Verify(argv[2]); std::puts("PASS retained active core work reopened and decoded"); return 0; }
  std::string root=argv[crash?2:1]; assert(CreateDirectoryA(root.c_str(),nullptr));
  std::string core=root+"\\dataCore"; assert(CreateDirectoryA(core.c_str(),nullptr));
  std::wstring wroot(root.begin(),root.end()); auto fence=std::make_shared<AccountWriterLease>();
  assert(fence->Acquire(wroot)); std::weak_ptr<void> weak=fence; AccountRuntime runtime(Api());
  assert(runtime.Open(Request(core,true),fence)); fence.reset();
  { AccountWriterLease contender; assert(!contender.Acquire(wroot)); }
  auto store=Next<host::Event::kMountReady>(runtime).store; assert(store.size()==16);
  host::InitializeAccount init; init.profiles.push_back({"Default","Synthetic",false});
  init.owner="Default"; init.root_title="Bookmarks";
  for(int k=1;k<=13;++k) {
    if(k==8||k==9) continue;
    host::EditSetting pref; pref.key=static_cast<host::SettingKey>(k);
    if(k==6) pref.value=std::string("balanced");
    else if(k==7) pref.value=std::string("normal");
    else if(k==11) pref.value=std::string("default");
    else if(k==10) pref.value=int64_t(0);
    else pref.value=k==1||k==4||k==12;
    init.preferences.push_back(pref);
  }
  host::Command command; command.kind=init; Execute(runtime,store,3,command);
  host::CreateSpace create; create.profile="Default"; create.name="Active core work";
  create.color_hex="#112233"; create.icon_name="folder"; create.root_title="Bookmarks";
  command.kind=create; Execute(runtime,store,4,command);
  if(crash) { std::puts("INTERRUPT after acknowledged core edit, before joined close"); std::fflush(stdout); ExitProcess(77); }
  Close(runtime,weak);
  Verify(root);
  assert(CreateVerifiedBackup(wroot,wroot+L"-retained")); assert(VerifyBackup(wroot+L"-retained"));
  std::puts("PASS generated codec + real ABI: exclusive lease, mount, initialize, active edit, joined close, reopen/read, verified backup");
  return 0;
}
