#include "client/phi_data_core_startup.h"
#include "client/phi_auth.h"
#include <windows.h>
#include <dpapi.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cstdlib>
namespace phi_client {std::string PhiAuth::SyncBaseUrl(){return "https://synthetic.invalid";}}
using namespace phi_client::data_core;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);std::exit(1);}}while(0)
void Write(const std::filesystem::path& path,const std::string& bytes){std::ofstream f(path,std::ios::binary);f<<bytes;CHECK(bool(f));}
void Identity(const std::filesystem::path& root,bool reauth=false){
  std::string text=reauth?R"({"user":{"sub":"synthetic|startup"},"reauthRequired":true})":R"({"user":{"sub":"synthetic|startup"},"refreshToken":"synthetic-not-a-token"})";
  DATA_BLOB in{static_cast<DWORD>(text.size()),reinterpret_cast<BYTE*>(text.data())},out{};
  CHECK(CryptProtectData(&in,L"synthetic",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out));
  Write(root/"PhiAuth.dat",{reinterpret_cast<char*>(out.pbData),out.cbData});LocalFree(out.pbData);
}
int main(){
  const auto root=std::filesystem::current_path()/"user";CHECK(std::filesystem::create_directory(root));
  CHECK(!DiscoverSignedInUpgrade(root.wstring()));CHECK(PrepareProductionStartup(root.wstring())==StartupStore::kLegacy);
  CHECK(!std::filesystem::exists(root/"Phi"));Identity(root);
  CHECK(!DiscoverSignedInUpgrade(root.wstring()));
  const auto defaults=root/"Phi/users/synthetic_startup/defaults";std::filesystem::create_directories(defaults);
  Write(defaults/"account_defaults.json",R"({"loginPhase":5})");CHECK(!DiscoverSignedInUpgrade(root.wstring()));
  Write(defaults/"account_defaults.json",R"({"loginPhase":6})");
  auto discovered=DiscoverSignedInUpgrade(root.wstring());CHECK(discovered);
  CHECK(discovered->request.account_storage_id=="synthetic|startup" && discovered->request.backend_identity=="https://synthetic.invalid");
  CHECK(discovered->backup==root.wstring()+L".data-core-backup-v1" && !discovered->prepared && !discovered->validation.complete());
  CHECK(!std::filesystem::exists(root/"Phi/users/synthetic_startup/dataCore"));CHECK(!std::filesystem::exists(discovered->backup));
  Identity(root,true);CHECK(DiscoverSignedInUpgrade(root.wstring()));
  Write(root/"PhiAuth.dat","retained unreadable synthetic credential");CHECK(!DiscoverSignedInUpgrade(root.wstring()));
  std::ifstream f(root/"PhiAuth.dat");std::string retained((std::istreambuf_iterator<char>(f)),{});CHECK(retained=="retained unreadable synthetic credential");
  Identity(root);Write(defaults/"account_defaults.json","{torn");CHECK(!DiscoverSignedInUpgrade(root.wstring()));
  CHECK(!TakeProductionUpgrade(root.wstring()));
  Identity(root,true);Write(defaults/"account_defaults.json",R"({"loginPhase":6})");
  const auto backup=root.wstring()+L".data-core-backup-v1";
  Write(root/"synthetic-work.txt","before upgrade");CHECK(CreateVerifiedBackup(root.wstring(),backup));
  const auto journal=root.wstring()+L".data-core-upgrade";CHECK(EnsureControlDirectory(journal));
  UpgradeRecord record;record.attempt.fill(1);record.backup_directory=backup;
  CHECK(CreateUpgradeJournal(journal+L"\\upgrade.journal",record));
  for(auto phase:{UpgradePhase::kBackupVerified,UpgradePhase::kImporting,UpgradePhase::kCoreActive}){
    CHECK(AdvanceUpgradeJournal(journal+L"\\upgrade.journal",record,phase));record.phase=phase;
  }
  Write(root/"synthetic-work.txt","current core-era work");
  const auto prefix=(root.parent_path()/"recovery").wstring();
  {AccountWriterLease busy;CHECK(busy.Acquire(root.wstring()));
   CHECK(PrepareProductionRollback(root.wstring(),prefix)==RollbackPreparation::kBlocked);
   CHECK(!std::filesystem::exists(prefix+L"-current"));}
  CHECK(PrepareProductionRollback(root.wstring(),prefix)==RollbackPreparation::kPreparedHeld);
  CHECK(VerifyBackup(backup) && VerifyBackup(prefix+L"-current") && VerifyBackup(prefix+L"-previous"));
  CHECK(!RollbackHoldAbsent(prefix+L"-previous\\payload"));
  CHECK(RollbackHoldAbsent(root.wstring()));
  CHECK(PrepareProductionRollback(root.wstring(),prefix)==RollbackPreparation::kPreparedHeld);
  Write(root/"synthetic-work.txt","further work after preparation");
  CHECK(PrepareProductionRollback(root.wstring(),prefix)==RollbackPreparation::kBlocked);
  CHECK(VerifyBackup(prefix+L"-current") && VerifyBackup(prefix+L"-previous"));
  std::ifstream current(std::filesystem::path(prefix+L"-current")/"payload/synthetic-work.txt");
  std::string saved((std::istreambuf_iterator<char>(current)),{});CHECK(saved=="current core-era work");
  std::ifstream previous(std::filesystem::path(prefix+L"-previous")/"payload/synthetic-work.txt");
  std::string old((std::istreambuf_iterator<char>(previous)),{});CHECK(old=="before upgrade");
  std::puts("PASS read-only startup discovery: DPAPI subject, reauthentication, finished-account selection, exact account paths, missing/corrupt/onboarding refusal, no backup/control writes, shipping gate closed");
  std::puts("PASS pre-Chrome rollback preparation: writer exclusion, verified old/current copies, held previous generation, identical resume and newer-source refusal; no online authorization");
}
