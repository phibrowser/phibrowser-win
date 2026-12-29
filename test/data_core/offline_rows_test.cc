#include "client/phi_data_core_offline_rows.h"
#include <cstdio>
int main(int argc,char**argv){
 if(argc!=5 || std::string(argv[4]).size()!=32) return 2;
 unsigned char key[16];
 for(int i=0;i<16;i++)if(sscanf(argv[4]+2*i,"%2hhx",&key[i])!=1)return 3;
 return !phi_client::data_core::offline::Project(argv[1],argv[2],argv[3],"http://127.0.0.1:18089",key);
}
