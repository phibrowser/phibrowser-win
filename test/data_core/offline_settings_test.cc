#include "client/phi_data_core_offline_settings.h"
#include <cassert>
#include <cstdio>

int main(int argc, char** argv) {
  sqlite3 *source=nullptr,*db=nullptr;
  assert(argc==2 && sqlite3_open_v2(argv[1],&source,SQLITE_OPEN_READONLY,nullptr)==SQLITE_OK);
  assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
  auto* copy=sqlite3_backup_init(db,"main",source,"main");
  assert(copy && sqlite3_backup_step(copy,-1)==SQLITE_DONE && sqlite3_backup_finish(copy)==SQLITE_OK);
  sqlite3_close(source);
  auto check=[&] {
    return phi_client::data_core::offline::ReadSettings(db,[](const auto&,const auto&){return true;});
  };
  auto sql=[&](const char* s){assert(sqlite3_exec(db,s,nullptr,nullptr,nullptr)==SQLITE_OK);};
  assert(check());
  for (auto bad : {
         "UPDATE setting_values SET stamp=stamp+1 WHERE key='alwaysShowURLPath'",
         "UPDATE setting_values SET bool_value=0 WHERE key='alwaysShowURLPath'",
         "UPDATE setting_values SET stamped_signature=x'1000' WHERE key='alwaysShowURLPath'",
         "UPDATE setting_values SET held_remote=x'01' WHERE key='layoutMode'",
         "UPDATE setting_values SET pending_intent=x'0100' WHERE key='layoutMode'",
         "DELETE FROM setting_values WHERE key='layoutMode'",
         "UPDATE setting_values SET key='unknown' WHERE key='layoutMode'"}) {
    sql("BEGIN");
    sql(bad);
    assert(sqlite3_changes(db)==1 && !check());
    sql("ROLLBACK");
  }
  assert(check());
  sqlite3_close(db);
  puts("PASS verified baseline and seven conflicting, incomplete or unsupported settings");
}
