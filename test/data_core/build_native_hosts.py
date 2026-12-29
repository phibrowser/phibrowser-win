#!/usr/bin/env python3
"""Build real-ABI Windows host tests from the pinned experimental package."""
from pathlib import Path
import argparse,json,hashlib,subprocess
p=argparse.ArgumentParser();p.add_argument('--clang',type=Path,required=True);p.add_argument('--winsysroot',type=Path,required=True);p.add_argument('--package',type=Path,required=True);p.add_argument('--generated',type=Path,required=True);p.add_argument('--out',type=Path,required=True)
p.add_argument('--test',choices=['kernel_bridge_test','browser_host_test','migration_test','native_profiles_test','guest_merge_win_test'],action='append')
p.add_argument('--isolated-service',action='store_true')
a=p.parse_args();root=Path(__file__).resolve().parents[2]
manifest=json.loads((a.package/'candidate-manifest.json').read_text())
assert manifest['cutover_enabled'] is False and manifest['windows_import_bridge_abi']==1
for name,digest in manifest['files'].items():assert hashlib.sha256((a.package/name).read_bytes()).hexdigest()==digest,name
for test in a.test or ['kernel_bridge_test','browser_host_test','migration_test']:
 dest=(a.out/test).resolve();dest.mkdir(parents=True,exist_ok=True)
 sources=['client/phi_data_core_migration.cc']
 if test=='native_profiles_test':sources+=['client/phi_data_core_native_profiles.cc','client/phi_data_core_effects.cc']
 if test not in ['migration_test','native_profiles_test','guest_merge_win_test']:sources+=['client/phi_data_core_runtime.cc','client/phi_data_core_effects.cc','client/phi_data_core_kernel_bridge.cc','datacore/codec/wire.cc',str(a.generated/'datacore/codec/host_v1.cc')]
 if test=='browser_host_test':sources+=['client/phi_data_core_native_profiles.cc','client/phi_data_core_browser_host.cc','client/phi_data_core_signed_in.cc','client/phi_data_core_store.cc',*[str(p) for p in (root/'datacore/model').glob('*.cc')]]
 command=[str(a.clang),'/nologo','/std:c++20','/MT','/EHsc','/utf-8','/DNOMINMAX','/DUNICODE','/D_UNICODE','-fuse-ld=lld','/winsysroot'+str(a.winsysroot),'/I.','/I'+str(a.generated),'test/data_core/'+test+'.cc',*sources,str(a.package/'phi_ffi.lib'),'/Fe:'+str(dest/(test+'.exe')),'/Fo:'+str(dest)+'/', '/link','bcrypt.lib','ntdll.lib','userenv.lib','ws2_32.lib','advapi32.lib','crypt32.lib']
 if test=='guest_merge_win_test':
  assert manifest['windows_guest_merge_abi']==1
  command[1:1]=['/DPHI_DATA_CORE_LINKED=1','client/phi_data_core_guest_merge.cc','client/phi_data_core_kernel_bridge.cc',
                'client/phi_data_core_guest_transfer_win.cc','client/phi_data_core_startup_fence.cc']
  command.append('user32.lib')
 if a.isolated_service:
  assert test=='browser_host_test'
  command.insert(1,'/DPHI_ISOLATED_SYNC_TEST');command.append('winhttp.lib')
 subprocess.run(command,cwd=root,check=True)
 print(dest/(test+'.exe'),flush=True)
