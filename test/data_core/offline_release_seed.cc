// Synthetic offline-only source for the non-dev release reader. The backend
// string is an identity field. This executable never starts a sync runtime.
#include "client/phi_data_core_kernel_bridge.h"
#include "third_party/sqlite/sqlite3.h"
#include <windows.h>
#include <bcrypt.h>
using namespace phi_client::data_core;
int wmain(int argc,wchar_t** argv) {
  if(argc==3 && std::wstring(argv[1])==L"--verify"){
    sqlite3* db=nullptr;
    std::wstring file=argv[2];
    std::string ascii(file.begin(),file.end());
    if(sqlite3_open_v2(ascii.c_str(),&db,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK)return 10;
    sqlite3_stmt* stmt=nullptr;
    bool ok=sqlite3_prepare_v2(db,"SELECT count(*) FROM space WHERE spaceId='work' AND name='Post-upgrade fixture' "
        "AND EXISTS(SELECT 1 FROM tab WHERE hex(favicon)='0000FFFF' AND faviconWidth=1 AND faviconHeight=1) "
        "AND NOT EXISTS(SELECT 1 FROM space WHERE spaceId='retired') "
        "AND NOT EXISTS(SELECT 1 FROM profile WHERE profileId='Unbound') "
        "AND (SELECT count(*) FROM tab WHERE type=1 AND title IN ('JPEG','GIF','BMP','ICO') "
        "AND faviconWidth=CASE title WHEN 'ICO' THEN 16 ELSE 1 END AND faviconHeight=faviconWidth "
        "AND length(favicon)=4*faviconWidth*faviconHeight AND replace(hex(favicon),'FFFFFFFF','')='')=4 "
        "AND EXISTS(SELECT 1 FROM space_url_rule WHERE host='migration.invalid' AND spaceId='work' AND pendingLocalEdit=1)",-1,&stmt,nullptr)==SQLITE_OK &&
        sqlite3_step(stmt)==SQLITE_ROW && sqlite3_column_int(stmt,0)==1;
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return ok?0:11;
  }
  const bool sibling = argc==3 && std::wstring(argv[2])==L"--sibling";
  if(argc!=2 && !sibling)return 1;
  std::wstring root=argv[1];
  if(!root.starts_with(L"C:\\phi-cu-core-integration-") || !root.ends_with(L"\\live") ||
     root.substr(27,root.size()-32).find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789")!=std::wstring::npos ||
     root.find(L"..")!=std::wstring::npos || !LegacyStartupAllowed(root))return 2;
  std::array<unsigned char,16> target{};
  if(BCryptGenRandom(nullptr,target.data(),16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return 3;
  auto path=root+L"\\Phi\\users\\synthetic_user\\dataCore";
  WindowsKernelBridge kernel(&phi_windows_import_abi_version_v1,&phi_windows_import_v1,
      "https://sync.phibrowser.com","synthetic|user",std::string(path.begin(),path.end()),
      target,[]{return true;},[](auto){return true;});
  {
    WindowsUpgradeHost host(root,root+L".data-core-backup-v1",kernel);
    if(RunUpgrade(host)!=UpgradeResult::kReady)return 4;
  }
  if (sibling) {
    if (BCryptGenRandom(nullptr,target.data(),16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return 7;
    path=root+L"\\Phi\\users\\synthetic_second\\dataCore";
    WindowsKernelBridge second(&phi_windows_import_abi_version_v1,&phi_windows_import_v1,
        "https://sync.phibrowser.com","synthetic|second",std::string(path.begin(),path.end()),
        target,[]{return true;},[](auto){return true;});
    WindowsUpgradeHost host(root,root+L".data-core-backup-v1",second);
    if (!host.RemountActive(L"synthetic_second",true)) return 8;
  }
  // Only the brand-new disposable store created above is writable here.
  sqlite3* db=nullptr;
  auto file=path+L"\\data.sqlite";
  std::string ascii(file.begin(),file.end());
  if(sqlite3_open_v2(ascii.c_str(),&db,SQLITE_OPEN_READWRITE,nullptr)!=SQLITE_OK)return 5;
  bool ok=sqlite3_exec(db,"BEGIN;"
       // White JPEG, GIF, BMP and 16x16 PNG-in-ICO fixtures.
       R"sql(
INSERT INTO profiles VALUES('Unbound','unbound-native',NULL,NULL,NULL,0,0,0);
INSERT INTO spaces SELECT 'retired','Default','Retired',color_hex,icon_name,50,50,created_at,updated_at,1,revision FROM spaces LIMIT 1;
INSERT INTO tab_rows(local_id,row_kind,source_type,title,url,local_index,created_at,updated_at,source,icon,is_opened,created_by_chromium,needs_metadata,profile_id,pin_lineage,pin_dormant,content_stamp,location_stamp,pin_owner_kind,pin_owner_id,revision,content_intent)
 SELECT 'ee000000-0000-4000-8000-000000000000',3,1,'JPEG','https://fixture.invalid/',0,created_at,updated_at,0,'default',0,0,0,'Default',CAST('cc000000-0000-4000-8000-000000000000' AS BLOB),0,42,0,1,'Default',1,x'01010100000008082a1a044a504547' FROM tab_rows LIMIT 1;
INSERT INTO tab_assets VALUES('ee000000-0000-4000-8000-000000000000',0,0,x'ffd8ffe000104a46494600010100000100010000ffdb004300080606070605080707070909080a0c140d0c0b0b0c1912130f141d1a1f1e1d1a1c1c20242e2720222c231c1c2837292c30313434341f27393d38323c2e333432ffdb0043010909090c0b0c180d0d1832211c213232323232323232323232323232323232323232323232323232323232323232323232323232323232323232323232323232ffc00011080001000103012200021101031101ffc4001500010100000000000000000000000000000007ffc40014100100000000000000000000000000000000ffc40014010100000000000000000000000000000000ffc40014110100000000000000000000000000000000ffda000c03010002110311003f00bf800fffd9',NULL,NULL);
INSERT INTO tab_rows(local_id,row_kind,source_type,title,url,local_index,created_at,updated_at,source,icon,is_opened,created_by_chromium,needs_metadata,profile_id,pin_lineage,pin_dormant,content_stamp,location_stamp,pin_owner_kind,pin_owner_id,revision,content_intent)
 SELECT 'ee000000-0000-4000-8000-000000000001',3,1,'GIF','https://fixture.invalid/',1,created_at,updated_at,0,'default',0,0,0,'Default',CAST('cc000000-0000-4000-8000-000000000001' AS BLOB),0,42,0,1,'Default',1,x'01010100000007082a1a03474946' FROM tab_rows LIMIT 1;
INSERT INTO tab_assets VALUES('ee000000-0000-4000-8000-000000000001',0,0,x'47494638376101000100810000ffffff0000000000000000002c000000000100010000080400010404003b',NULL,NULL);
INSERT INTO tab_rows(local_id,row_kind,source_type,title,url,local_index,created_at,updated_at,source,icon,is_opened,created_by_chromium,needs_metadata,profile_id,pin_lineage,pin_dormant,content_stamp,location_stamp,pin_owner_kind,pin_owner_id,revision,content_intent)
 SELECT 'ee000000-0000-4000-8000-000000000002',3,1,'BMP','https://fixture.invalid/',2,created_at,updated_at,0,'default',0,0,0,'Default',CAST('cc000000-0000-4000-8000-000000000002' AS BLOB),0,42,0,1,'Default',1,x'01010100000007082a1a03424d50' FROM tab_rows LIMIT 1;
INSERT INTO tab_assets VALUES('ee000000-0000-4000-8000-000000000002',0,0,x'424d3a0000000000000036000000280000000100000001000000010018000000000004000000c40e0000c40e00000000000000000000ffffff00',NULL,NULL);
INSERT INTO tab_rows(local_id,row_kind,source_type,title,url,local_index,created_at,updated_at,source,icon,is_opened,created_by_chromium,needs_metadata,profile_id,pin_lineage,pin_dormant,content_stamp,location_stamp,pin_owner_kind,pin_owner_id,revision,content_intent)
 SELECT 'ee000000-0000-4000-8000-000000000003',3,1,'ICO','https://fixture.invalid/',3,created_at,updated_at,0,'default',0,0,0,'Default',CAST('cc000000-0000-4000-8000-000000000003' AS BLOB),0,42,0,1,'Default',1,x'01010100000007082a1a0349434f' FROM tab_rows LIMIT 1;
INSERT INTO tab_assets VALUES('ee000000-0000-4000-8000-000000000003',0,0,x'0000010001001010000000002000560000001600000089504e470d0a1a0a0000000d49484452000000100000001008060000001ff3ff610000001d49444154789c63fcffffff7f060a0013259a470d183560d480c16400006bca041ccbba67490000000049454e44ae426082',NULL,NULL);
)sql"
       "INSERT INTO tab_assets SELECT local_id,0,0,x'89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d49444154789c63f8cfc0f01f00050001ff89993d1d0000000049454e44ae426082',NULL,NULL FROM tab_rows WHERE row_kind!=3 LIMIT 1;"
       "INSERT INTO url_rules(local_id,host,target_kind,space_id,ask,sort_order,created_at,content_stamp,target_stamp,pending_local_edit,revision) "
       "SELECT 'ee000000-0000-4000-8000-000000000010','migration.invalid',1,'work',1,0,created_at,0,0,1,1 FROM tab_rows LIMIT 1;"
       "UPDATE spaces SET name='Post-upgrade fixture' WHERE local_id='work';COMMIT",
                       nullptr,nullptr,nullptr)==SQLITE_OK && sqlite3_changes(db)==1;
  return sqlite3_close(db)==SQLITE_OK && ok?0:6;
}
