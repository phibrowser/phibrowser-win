// Synthetic stopped core stores only.
#include "client/phi_data_core_guest_merge.h"
#include "client/phi_data_core_migration.h"
#include <cstdio>
using namespace phi_client::data_core;
#define CHECK(x) do { if (!(x)) {std::fprintf(stderr,"FAIL %d %s\n",__LINE__,#x);return 1;} } while(0)
int wmain(int argc,wchar_t** argv) {
  CHECK(argc==2);
  std::wstring root=argv[1];
  CHECK(root.starts_with(L"C:\\phi-cu-general-rejoin-"));
  root+=L"\\live";
  std::map<std::string,std::string> rows;
  auto merge=[&]{return MergeStoppedGuest(root,"backend","account",L"account","Imported",&rows);};
  {AccountWriterLease writer;CHECK(writer.Acquire(root));CHECK(!merge());}
  CHECK(merge());
  CHECK(rows.contains("pin") && rows.contains("a") && rows.at("a")!="a");
  const auto saved=rows; rows.clear();
  CHECK(VerifyBackup(root+L".data-core-guest-v1\\before"));
  CHECK(!MergeStoppedGuest(root,"backend","wrong",L"account","Imported"));
  CHECK(merge());
  CHECK(rows==saved);
  std::puts("PASS guest merge, writer exclusion, backup, identity refusal, durable resume");
}
