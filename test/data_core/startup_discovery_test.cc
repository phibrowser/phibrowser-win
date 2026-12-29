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
void Identity(const std::filesystem::path& root,bool reauth=false,bool late=false){
  std::string text=reauth?R"({"user":{"sub":"synthetic|startup"},"reauthRequired":true})":R"({"user":{"sub":"synthetic|startup"},"refreshToken":"synthetic-not-a-token"})";
  if(late) text=R"({"user":{"sub":"synthetic|late"},"reauthRequired":true})";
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
  Write(defaults/"account_defaults.json",R"({"loginPhase":7})");
  CHECK(!DiscoverSignedInUpgrade(root.wstring()));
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
  const auto sync=defaults.parent_path()/"sync";
  std::filesystem::create_directory(sync);
  Write(sync/"marker.json",R"({"formatVersion":1,"storeBirthday":"fixture"})");
  Write(sync/"device_key.dat","synthetic key placeholder");
  Identity(root);
  Write(root/"synthetic-work.txt","before upgrade");CHECK(CreateVerifiedBackup(root.wstring(),backup));
  const auto journal=root.wstring()+L".data-core-upgrade";CHECK(EnsureControlDirectory(journal));
  UpgradeRecord record;record.attempt.fill(1);record.backup_directory=backup;
  CHECK(CreateUpgradeJournal(journal+L"\\upgrade.journal",record));
  CHECK(!CanOfferOfflineRecovery(root.wstring()));
  for(auto phase:{UpgradePhase::kBackupVerified,UpgradePhase::kImporting,UpgradePhase::kCoreActive}){
    CHECK(AdvanceUpgradeJournal(journal+L"\\upgrade.journal",record,phase));record.phase=phase;
    CHECK(CanOfferOfflineRecovery(root.wstring()));
    if(phase!=UpgradePhase::kCoreActive){
      const auto prefix=(root.parent_path()/(phase==UpgradePhase::kImporting?"import":"sealed")).wstring();
      CHECK(PrepareProductionRollback(root.wstring(),prefix,true)==RollbackPreparation::kPreparedHeld);
      CHECK(VerifyBackup(prefix+L"-current") && VerifyBackup(prefix+L"-previous"));
      UpgradeRecord after;
      CHECK(ReadUpgradeJournal(journal+L"\\upgrade.journal",&after) && after.phase==phase &&
            after.attempt==record.attempt);
    }
  }
  std::puts("PASS interrupted recovery at backup-verified and importing, journal unchanged");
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
  CHECK(PrepareProductionRollback(root.wstring(),prefix,true)==RollbackPreparation::kPreparedHeld);
  const auto offline=std::filesystem::path(prefix+L"-previous")/"offline";
  CHECK(!RollbackHoldAbsent(offline.wstring()));
  CHECK(DiscoverSignedInUpgrade(offline.wstring()));
  CHECK(!std::filesystem::exists(offline/"Phi/users/synthetic_startup/sync/device_key.dat"));
  CHECK(std::filesystem::exists(sync/"device_key.dat"));
  CHECK(VerifyBackup(backup) && VerifyBackup(prefix+L"-current") && VerifyBackup(prefix+L"-previous"));
  std::ifstream m(offline/"Phi/users/synthetic_startup/sync/marker.json");
  std::string marker((std::istreambuf_iterator<char>(m)),{});
  CHECK(marker.find("requiresReconfiguration")!=std::string::npos && marker.find("fixture")!=std::string::npos);
  std::ifstream session(offline/"PhiAuth.dat",std::ios::binary);
  std::string bytes((std::istreambuf_iterator<char>(session)),{});
  DATA_BLOB protected_blob{static_cast<DWORD>(bytes.size()),reinterpret_cast<BYTE*>(bytes.data())},clear{};
  CHECK(CryptUnprotectData(&protected_blob,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&clear));
  std::string encoded(reinterpret_cast<char*>(clear.pbData),clear.cbData);
  LocalFree(clear.pbData);
  CHECK(encoded.find("refreshToken")==std::string::npos && encoded.find("reauthRequired")!=std::string::npos);
  CHECK(PrepareProductionRollback(root.wstring(),prefix,true)==RollbackPreparation::kBlocked);
  std::puts("PASS offline snapshot: identity retained, token and device key excluded, sync latched, repeat refused");
  Write(root/"synthetic-work.txt","further work after preparation");
  CHECK(PrepareProductionRollback(root.wstring(),prefix)==RollbackPreparation::kBlocked);
  CHECK(VerifyBackup(prefix+L"-current") && VerifyBackup(prefix+L"-previous"));
  std::ifstream current(std::filesystem::path(prefix+L"-current")/"payload/synthetic-work.txt");
  std::string saved((std::istreambuf_iterator<char>(current)),{});CHECK(saved=="current core-era work");
  std::ifstream previous(std::filesystem::path(prefix+L"-previous")/"payload/synthetic-work.txt");
  std::string old((std::istreambuf_iterator<char>(previous)),{});CHECK(old=="before upgrade");
  Identity(root,true,true);
  const auto later=root/"Phi/users/synthetic_late";
  std::filesystem::create_directories(later/"defaults");
  Write(later/"defaults/account_defaults.json",R"({"loginPhase":6})");
  CHECK(!CanOfferOfflineRecovery(root.wstring()));
  const auto core=defaults.parent_path()/"dataCore";
  CHECK(std::filesystem::create_directory(core));
  Write(core/"retained","sibling");
  const auto supplement=journal+L"\\account-synthetic_late";
  CHECK(CreateVerifiedBackup(root.wstring(),supplement));
  CHECK(!CanOfferOfflineRecovery(root.wstring()));
  CHECK(EnsureControlDirectory(journal+L"\\first-synthetic_late"));
  CHECK(CanOfferOfflineRecovery(root.wstring()));
  const auto fresh=(root.parent_path()/"late").wstring();
  CHECK(PrepareProductionRollback(root.wstring(),fresh,true)==RollbackPreparation::kPreparedHeld);
  const auto view=std::filesystem::path(fresh+L"-previous")/"offline";
  auto selected=DiscoverSignedInUpgrade(view.wstring());
  CHECK(selected && selected->request.account_storage_id=="synthetic|late");
  CHECK(!std::filesystem::exists(view/"Phi/users/synthetic_startup/dataCore"));
  CHECK(std::filesystem::exists(core/"retained") && VerifyBackup(backup) && VerifyBackup(supplement));
  Write(std::filesystem::path(supplement)/"payload/synthetic-work.txt","drift");
  CHECK(!CanOfferOfflineRecovery(root.wstring()));
  std::puts("PASS supplemental recovery identity, quarantine and damaged seal refusal");
  std::puts("PASS read-only startup discovery: DPAPI subject, reauthentication, finished-account selection, exact account paths, missing/corrupt/onboarding refusal, no backup/control writes, shipping gate closed");
  std::puts("PASS pre-Chrome rollback preparation: writer exclusion, verified old/current copies, held previous generation, identical resume and newer-source refusal; no online authorization");
}
