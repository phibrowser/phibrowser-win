// Real core, Windows worker and DPAPI; optional isolated authenticated service.
#include "client/phi_data_core_browser_host.h"
#include "client/phi_data_core_signed_in.h"
#include "client/phi_data_core_native_profiles.h"
#include <windows.h>
#include <dpapi.h>
#include <future>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#ifdef PHI_ISOLATED_SYNC_TEST
#include "test/data_core/loopback_sync_transport.h"
#endif
using namespace phi_client::data_core;
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
std::wstring W(const std::string&s){return {s.begin(),s.end()};}
int main(int argc,char**argv) {
  CHECK(argc>=3 && argc<=5);std::string root=argv[1],mode=argv[2];bool interrupt=mode=="interrupt",receive=mode=="receive";bool replay=mode=="replay" || interrupt;if(replay || receive)mode="enrolled";
  const bool dual=mode=="dual";
  if(dual){CHECK(argc==5);mode="enrolled";}
  const bool handoff = dual || mode=="remount" || mode=="switch";
  const std::string backend=mode=="switch"?"http://127.0.0.1:18089":"synthetic-backend";
  if (handoff) CHECK(root.starts_with(mode=="switch"?"C:\\phi-cu-core-integration-":"C:\\phi-cu-general-rejoin-"));
  BrowserStore ui;
  std::shared_ptr<const StoreSnapshot> previous;
  for (unsigned generation=1; generation <= (handoff?4u:1u); ++generation) {
  const bool second = generation%2==0;
  const std::string subject=second?"synthetic|second":"synthetic|user";
  const std::string directory=second?"synthetic_second":"synthetic_user";
  const std::string edit_name=second?"Second account edit":"Migrated account edit";
  const std::string expected_name=argc==5?argv[4]:"Migrated account edit";
  const auto live=root+"\\live",key=live+"\\Phi\\users\\"+directory+"\\sync\\device_key.dat";
  // Test-only DPAPI fixture in this synthetic tree; no production secret read.
  if((!dual || generation==1) && !replay && (mode=="key" || mode=="mismatch" || mode=="service" || mode=="enrolled")) {
    unsigned char bytes[32];for(int i=0;i<32;++i)bytes[i]=static_cast<unsigned char>(i+1);
    DATA_BLOB in{32,bytes},out{};CHECK(CryptProtectData(&in,L"PhiSyncDeviceKey",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out));
    HANDLE f=CreateFileW(W(key).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);CHECK(f!=INVALID_HANDLE_VALUE);
    DWORD n;CHECK(WriteFile(f,out.pbData,out.cbData,&n,nullptr)&&n==out.cbData&&FlushFileBuffers(f));CloseHandle(f);
    if(dual){
      auto other=W(live+"\\Phi\\users\\synthetic_second\\sync\\device_key.dat");
      CHECK(CopyFileW(W(key).c_str(),other.c_str(),TRUE));
    }
    LocalFree(out.pbData);SecureZeroMemory(bytes,32);
  }
  if(mode=="corrupt") {
    HANDLE f=CreateFileW(W(key).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);CHECK(f!=INVALID_HANDLE_VALUE);
    DWORD n;CHECK(WriteFile(f,"unreadable synthetic key",24,&n,nullptr)&&n==24&&FlushFileBuffers(f));CloseHandle(f);
  }
  std::mutex mutex;std::condition_variable changed;std::deque<host::Event> events;std::deque<std::shared_ptr<const StoreSnapshot>> views;std::atomic<int> requests{0};
  std::deque<host::Effect> native_pending;bool native_stop=false;std::atomic<int> native_answers{0};
  SignedInEffects effects(W(key),[&](const host::HttpRequest&r) {
    CHECK(r.path.starts_with("/keys/v1/") || r.path.starts_with("/chromium-sync/phi/command/"));++requests;std::printf("HTTP %s request %d\n",(mode=="service" || mode=="enrolled")?"isolated service":"stub",requests.load());std::fflush(stdout);
#ifdef PHI_ISOLATED_SYNC_TEST
    if((mode=="service" || mode=="enrolled")) {CHECK(argc>=4);auto answer=LoopbackSync(r,argv[dual && second?4:3]);CHECK(answer.kind.index()==host::HttpAnswer::kResponse);auto status=std::get<host::HttpAnswer::kResponse>(answer.kind).status;std::printf("isolated service HTTP status %u\n",status);CHECK(status==200 || status==204 || status==404);
      const auto& response=std::get<host::HttpAnswer::kResponse>(answer.kind);
      // Test-only kill after an actual service commit reply, before handing the
      // receipt to core. The prepared request must survive as outcome unknown.
      if(interrupt && r.path.starts_with("/chromium-sync/phi/command/") && status==200 && !response.body.empty() && static_cast<unsigned char>(response.body[0])==0x0a) {
        std::puts("INTERRUPT after service commit, before core receipt");std::fflush(stdout);ExitProcess(77);
      }
      return answer;}
#endif
    host::HttpAnswer a;auto& response=a.kind.emplace<host::HttpAnswer::kResponse>();response.status=401;response.body="{}";return a;
  },{},[&](const host::Effect& e){
    if(e.kind.index()!=host::Effect::kObserveProfiles && e.kind.index()!=host::Effect::kCheckProfileNames && e.kind.index()!=host::Effect::kCompareProfileNames)return false;
    std::lock_guard lock(mutex);if(native_stop)return false;
    native_pending.push_back(e);changed.notify_all();return true;
  });
  CoreApi api{phi_core_info_v1,phi_core_open_v1,phi_core_poll_v1,phi_core_submit_v1,phi_core_complete_effect_v1,phi_core_begin_close_v1,phi_core_join_close_v1,phi_core_buffer_free_v1,phi_core_complete_effect_secret_v1};
  BrowserHost browser(api,phi_windows_import_abi_version_v1,phi_windows_import_v1,
      [&](auto&rt,const auto&e){std::printf("host effect %zu\n",e.kind.index());std::fflush(stdout);return effects.Handle(rt,e);},[&](const auto&e){std::lock_guard lock(mutex);events.push_back(e);changed.notify_all();},
      [&](auto v){std::lock_guard lock(mutex);views.push_back(std::move(v));changed.notify_all();});
  // A separate UI surrogate owns native-profile observation. Startup itself
  // must make progress while the host is not yet ready for user commands.
  std::thread native_ui([&]{
    for(;;){
      std::unique_lock lock(mutex);changed.wait(lock,[&]{return native_stop || !native_pending.empty();});
      if(native_stop)return;
      auto e=std::move(native_pending.front());native_pending.pop_front();lock.unlock();
      auto answer=NativeProfileQuery(e,std::vector<host::NativeProfile>{{"Default","Main 主账号",false},{"Profile 1","Personal",false}},"Agent");
      if(browser.CompleteEffect(std::move(answer)))++native_answers;
    }
  });
  auto next=[&](size_t kind) {
    std::unique_lock lock(mutex);
    for(;;){
      CHECK(changed.wait_for(lock,std::chrono::seconds(15),[&]{return !events.empty();}));
      auto e=std::move(events.front());events.pop_front();
      CHECK(e.kind.index()!=host::Event::kMountUnavailable);
      if(e.kind.index()==kind)return e;
    }
  };
  BrowserHost::Upgrade u;u.user_data=W(live);u.backup=(mode=="recovery" || mode=="switch")?W(live+".data-core-backup-v1"):W(root+"\\backup");u.proposed_target.fill(52);
  u.request.backend_identity=backend;u.request.account_storage_id=subject;
  u.request.control_directory=live+"\\Phi\\users\\"+directory+"\\dataCore";u.request.data_file="data.sqlite";
  u.quiesce=[]{return true;};u.validation={true,true,true,true};
  u.generation=generation;
  if (handoff && generation>1) {
    u.active_only=true;
    if (generation==2) {
      u.proposed_target.fill(53);
      u.first_mount_directory=W(directory);
      auto mismatch=u;mismatch.first_mount_directory=L"synthetic_user";
      CHECK(!BrowserHost::PrepareUpgrade(phi_windows_import_abi_version_v1,phi_windows_import_v1,mismatch));
    }
    u.prepared=BrowserHost::PrepareUpgrade(phi_windows_import_abi_version_v1,phi_windows_import_v1,u);
    CHECK(u.prepared);
  }
  if(mode=="prepared"){
    auto denied=u;denied.validation={true,false,false,false};
    CHECK(!BrowserHost::PrepareUpgrade(phi_windows_import_abi_version_v1,phi_windows_import_v1,denied));
    u.prepared=BrowserHost::PrepareUpgrade(phi_windows_import_abi_version_v1,phi_windows_import_v1,u);CHECK(u.prepared);
    {AccountWriterLease conflict;CHECK(!conflict.Acquire(W(live)));}
    {SyncIdentityLease conflict;CHECK(!conflict.Acquire(backend,subject));}
    // Native startup may now open/change its own files. Runtime mounting must
    // consume preparation without backing up this newer tree or reimporting it.
    HANDLE changed=CreateFileW(W(live+"\\native-started-after-backup").c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);CHECK(changed!=INVALID_HANDLE_VALUE);CloseHandle(changed);
    CHECK(VerifyBackup(u.backup));
    auto wrong=u;wrong.request.account_storage_id="synthetic|other";
    CHECK(!browser.Start(wrong));
  }
  CHECK(browser.Start(u));if(handoff)u.prepared.reset();CHECK(browser.WaitReady(15000));
  if(mode=="prepared"){
    BrowserHost duplicate(api,phi_windows_import_abi_version_v1,phi_windows_import_v1,{},[](auto&){});
    CHECK(!duplicate.Start(u));
  }
  auto store=std::get<host::Event::kMountReady>(next(host::Event::kMountReady).kind).store;
  {AccountWriterLease conflict;CHECK(!conflict.Acquire(W(live)));}
  {SyncIdentityLease other_copy;CHECK(!other_copy.Acquire(backend,subject));}
  auto post=[&](host::Submission s) {
    std::promise<uint64_t> accepted;auto f=accepted.get_future();
    CHECK(browser.Post(std::move(s),[&](bool ok,uint64_t t){CHECK(ok);accepted.set_value(t);}));
    CHECK(f.wait_for(std::chrono::seconds(15))==std::future_status::ready);return f.get();
  };
  CHECK(ui.Bind(subject,generation));
  if(previous) CHECK(!ui.Install(previous));
  auto view=[&](const std::string& name) {
    std::unique_lock lock(mutex);
    for(;;) {
      CHECK(changed.wait_for(lock,std::chrono::seconds(15),[&]{return !views.empty();}));
      auto v=std::move(views.front());views.pop_front();CHECK(ui.Install(v));
      if(v->available && v->stale.empty()) {
        CHECK(v->profiles && v->pins && v->bookmarks && v->rules && v->settings);
        for(const auto& row:v->spaces->spaces)if(row.id=="work" && row.name==name)return;
      }
    }
  };
  if(generation>2) view(edit_name);
  else if(receive) {view("Work 工作");}
  else if(!replay) {
  view("Work 工作");
  host::Command command;auto& edit=command.kind.emplace<host::Command::kEditSpace>();
  edit.space="work";edit.name=edit_name;
  auto submission=ui.Command(std::string(16,88),command);CHECK(submission);
  auto edit_ticket=post(*submission);
  auto edited=std::get<host::Event::kCompleted>(next(host::Event::kCompleted).kind);
  CHECK(edited.ticket==edit_ticket && edited.result.index()==host::Completed::kOutcome);
  CHECK(std::get<host::Completed::kOutcome>(edited.result).kind.index()!=host::Outcome::kRejected);
  view(edit_name);
  // Queue a command based on the old displayed revision: no silent rebasing.
  std::promise<bool> refused;auto refusal=refused.get_future();
  CHECK(browser.Post(*submission,[&](bool ok,uint64_t ticket){CHECK(!ticket);refused.set_value(!ok);}));
  CHECK(refusal.wait_for(std::chrono::seconds(15))==std::future_status::ready && refusal.get());
  } else view(expected_name);
  if(interrupt) {
    host::Command command;auto& edit=command.kind.emplace<host::Command::kEditSpace>();
    edit.space="work";edit.name="Interrupted account edit";
    auto submission=ui.Command(std::string(16,90),command);CHECK(submission);
    auto ticket=post(*submission);auto result=std::get<host::Event::kCompleted>(next(host::Event::kCompleted).kind);
    CHECK(result.ticket==ticket && result.result.index()==host::Completed::kOutcome);
    CHECK(std::get<host::Completed::kOutcome>(result.result).kind.index()!=host::Outcome::kRejected);
  }
  host::Submission read;read.work=host::ReadSnapshot{host::Family::kSpaces};auto t=post(read);
  auto completed=std::get<host::Event::kCompleted>(next(host::Event::kCompleted).kind);CHECK(completed.ticket==t);
  const auto& rows=std::get<host::Snapshot::kSpaces>(std::get<host::Completed::kSnapshot>(completed.result).content).spaces;CHECK(rows.size()==3);
  host::Submission unlock;unlock.work=host::UnlockSync{store};post(unlock);
  bool stopped=false;
  for(int i=0;i<6;++i) {
    auto status=std::get<host::Event::kSync>(next(host::Event::kSync).kind).status;std::printf("sync status %u\n",static_cast<unsigned>(status));std::fflush(stdout);
    const auto expected=mode=="enrolled"?host::SyncStatus::kReady:mode=="key"?host::SyncStatus::kNotSignedIn:(mode=="mismatch" || (mode=="service" || mode=="enrolled"))?host::SyncStatus::kNeedsJoin:mode=="corrupt"?host::SyncStatus::kDeviceKeyUnavailable:host::SyncStatus::kDeviceKeyMissing;
    if(status==expected){stopped=true;break;}
    CHECK(status==host::SyncStatus::kUnlocking || status==host::SyncStatus::kResolving);
  }
  CHECK(stopped);CHECK((mode=="key" || (mode=="service" || mode=="enrolled"))?requests>0:requests==0);
  if(mode=="enrolled") {
    host::Submission sync;sync.work=host::RequestSync{store,host::SyncDemand::kUser};post(sync);
    bool complete=false;
    for(int i=0;i<30;++i){auto report=std::get<host::Event::kSyncReport>(next(host::Event::kSyncReport).kind);std::printf("report running=%d problem=%u failures=%u setup=%d success=%d\n",report.round_running,static_cast<unsigned>(report.problem),report.failed_rounds,report.setup_required,report.last_success_ms.has_value());std::fflush(stdout);if(!report.round_running && report.failed_rounds){std::fprintf(stderr,"sync round failed with problem %u\n",static_cast<unsigned>(report.problem));CHECK(false);}if(report.last_success_ms && !report.round_running && report.failed_rounds==0 && report.problem==host::SyncProblem::kNone && !report.setup_required){complete=true;break;}}
    CHECK(complete && !interrupt);if(receive)view(expected_name);std::puts("PASS authenticated enrolled account sync round completed");
  }
  previous=ui.snapshot();
  browser.Stop();
  {std::lock_guard lock(mutex);native_stop=true;changed.notify_all();}native_ui.join();
  CHECK(native_answers>0);
  host::EffectCompletion late;late.token.emplace();late.result.emplace<host::EffectCompletion::kDeviceKeyMissing>();
  CHECK(!browser.CompleteEffect(std::move(late)));
  {std::lock_guard lock(mutex);while(!views.empty()){CHECK(ui.Install(views.front()));views.pop_front();}}
  CHECK(ui.route()==BrowserStore::Route::kUnavailable);
  CHECK(!browser.Post(read,[](bool,uint64_t){}));
  {AccountWriterLease released;CHECK(released.Acquire(W(live)));}
  {SyncIdentityLease released;CHECK(released.Acquire(backend,subject));}
  CHECK(VerifyBackup(u.backup));
  std::printf("PASS worker upgrade/mount, six-family UI snapshots, acknowledged edit, stale-write refusal, secret ABI %s, HTTP requests %d, sync outcome checked, joined retirement, writer fence, immutable backup\n",mode.c_str(),requests.load());
  ui.Retire();
  }
  if(handoff)std::puts("PASS live A-B-A-B remount, independent edits and stale views rejected");
}
