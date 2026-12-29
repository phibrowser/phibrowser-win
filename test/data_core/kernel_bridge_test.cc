// Real Windows ABI + filesystem upgrade + same migrated enrolled account.
// Deliberately offline: no credentials or production service requests.
#include "client/phi_data_core_kernel_bridge.h"
#include "client/phi_data_core_runtime.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
using namespace phi_client::data_core;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); std::fflush(stderr); std::exit(1); } } while(0)
CoreApi Api() { return {phi_core_info_v1,phi_core_open_v1,phi_core_poll_v1,phi_core_submit_v1,phi_core_complete_effect_v1,phi_core_begin_close_v1,phi_core_join_close_v1,phi_core_buffer_free_v1}; }
std::wstring W(const std::string& s) { return {s.begin(),s.end()}; }
std::string halt, expected_name="Migrated account edit";
uint32_t Import(const PhiWindowsImportRequestV1* r,PhiWindowsImportResultV1* out) {
  auto status=phi_windows_import_v1(r,out);
  if(status) std::fprintf(stderr,"import action %u status %u\n",r->action,status);
  if(status==0 && ((halt=="prepare" && r->action==1) || (halt=="activate" && r->action==2))) {
    std::puts("INTERRUPT at durable ABI boundary"); std::fflush(stdout); ExitProcess(77);
  }
  return status;
}
template<size_t I> auto Next(AccountRuntime& runtime) {
  for(int i=0;i<1000;++i) {
    std::optional<host::Event> e; CHECK(runtime.Poll(&e));
    if(e) {
      CHECK(e->kind.index()!=host::Event::kMountUnavailable);
      if(auto* effect=std::get_if<host::Event::kEffect>(&e->kind)) CHECK(runtime.CompleteEffect(DeclinedEffect(*effect)));
      if(auto* value=std::get_if<I>(&e->kind)) return *value;
    }
    Sleep(10);
  }
  std::fprintf(stderr,"timeout waiting for event %zu\n",I); std::exit(1);
}
std::vector<host::SpaceRow> Spaces(AccountRuntime& runtime) {
  host::Submission s; s.work=host::ReadSnapshot{host::Family::kSpaces}; uint64_t ticket;
  CHECK(runtime.Submit(s,&ticket)); auto e=Next<host::Event::kCompleted>(runtime); CHECK(e.ticket==ticket);
  return std::get<host::Snapshot::kSpaces>(std::get<host::Completed::kSnapshot>(e.result).content).spaces;
}
void Verify(AccountRuntime& runtime,bool edited) {
  const auto rows=Spaces(runtime);
  CHECK(rows.size()==3);
  CHECK(std::any_of(rows.begin(),rows.end(),[&](const auto& row){return row.id=="work" && row.profile=="Default" && row.name==(edited?expected_name:"Work 工作");}));
}
void Close(AccountRuntime& runtime) {
  for(int i=0;i<1000;++i) {std::optional<host::JoinResult> r;if(runtime.Close(10,&r)){CHECK(r);return;}}
  CHECK(false);
}
int main(int argc,char**argv) {
  CHECK(argc>=3 && argc<=5); std::string mode=argv[1],root=argv[2]; if(argc>=4) halt=argv[3];if(argc==5)expected_name=argv[4];
  std::string suffix;
  if((mode=="rollback" || mode=="verify-retained") && argc>=4) {
    CHECK(!halt.empty() && halt.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")==std::string::npos);
    suffix="-"+halt;
  }
  const auto live=root+"\\live",backup=root+"\\backup";
  const auto directory=live+"\\Phi\\users\\synthetic_user\\dataCore";
  if(mode=="rollback") {
    AccountWriterLease fence; CHECK(fence.Acquire(W(live)));
    CHECK(PrepareActiveRollback(W(backup),W(live),W(root+"\\retained"+suffix),W(root+"\\restored"+suffix)));
    CHECK(VerifyBackup(W(backup)) && VerifyBackup(W(root+"\\retained"+suffix)) && VerifyBackup(W(root+"\\restored"+suffix)));
    CHECK(!LegacyStartupAllowed(W(root+"\\restored"+suffix+"\\payload")));
    std::puts("PASS same-account active generation retained; original older-version tree restored exactly");return 0;
  }
  if(mode=="verify-retained") {
    CHECK(PrepareRollbackCopy(W(root+"\\retained"+suffix),W(root+"\\inspect"+suffix)));
    auto tree=root+"\\inspect"+suffix+"\\payload";
    auto fence=std::make_shared<AccountWriterLease>();CHECK(fence->Acquire(W(tree)));
    AccountRuntime retained(Api());host::OpenRequest r;
    r.backend_identity="synthetic-backend";r.account_storage_id="synthetic|user";
    r.control_directory=tree+"\\Phi\\users\\synthetic_user\\dataCore";r.data_file="data.sqlite";
    CHECK(retained.Open(r,fence));fence.reset();Next<host::Event::kMountReady>(retained);Verify(retained,true);Close(retained);
    CHECK(VerifyBackup(W(root+"\\retained"+suffix)) && VerifyBackup(W(backup)));
    std::puts("PASS edited migrated account reopened from independent retained copy; both backups unchanged");return 0;
  }
  AccountRuntime runtime(Api()); std::string store;
  auto mount=[&](std::shared_ptr<AccountWriterLease> fence) {
    host::OpenRequest r; r.backend_identity="synthetic-backend";r.account_storage_id="synthetic|user";
    r.control_directory=directory;r.data_file="data.sqlite";r.no_legacy_source=false;
    if(!runtime.Open(r,std::move(fence)))return false;
    store=Next<host::Event::kMountReady>(runtime).store;return store.size()==16;
  };
  {
    std::array<unsigned char,16> target{};target.fill(42);
    WindowsKernelBridge kernel(phi_windows_import_abi_version_v1,Import,"synthetic-backend","synthetic|user",directory,target,[]{return true;},mount);
    WindowsUpgradeHost upgrade(W(live),W(backup),kernel);
    CHECK(DispatchUpgrade(LegacyStartupAllowed(W(live)),{true,true,true,true},&upgrade)==StartupStore::kCore);
    // The local test validation does not change the shipping compile-time gate.
    CHECK(!kWindowsUpgradeValidation.complete());
    AccountWriterLease contender;CHECK(!contender.Acquire(W(live)));
  }
  {SyncWriterFence legacy;CHECK(!legacy.Acquire(W(live),W(live+"\\Phi\\users\\synthetic_user")));}
  Verify(runtime,mode=="verify");
  if(mode=="upgrade") {
    host::EditSpace edit;edit.space="work";edit.name="Migrated account edit";
    host::ExecuteCommand cmd;cmd.operation=std::string(16,88);cmd.store=store;cmd.command.emplace().kind=edit;
    host::Submission s;s.work=cmd;uint64_t ticket;CHECK(runtime.Submit(s,&ticket));
    const auto e=Next<host::Event::kCompleted>(runtime);CHECK(e.ticket==ticket);
    CHECK(std::get<host::Completed::kOutcome>(e.result).kind.index()!=host::Outcome::kRejected);
    Verify(runtime,true);
    if(halt=="edit"){std::puts("INTERRUPT after same-account acknowledged edit");std::fflush(stdout);ExitProcess(77);}
  }
  Close(runtime);CHECK(VerifyBackup(W(backup)));
  {AccountWriterLease released;CHECK(released.Acquire(W(live)));}
  std::puts("PASS real ABI automatic dispatch, migrated enrolled account, typed rows/edit, restart authority, exclusive writer, immutable backup");
}
