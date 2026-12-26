from pathlib import Path
import subprocess
root=Path(__file__).resolve().parents[2];out=root/'out/data-core-migration/sqlite-coexistence';out.mkdir(exist_ok=True)
client=root/'out/data-core-migration/ui-session-release-client';package=root/'out/data-core-migration/windows-preview-isolated-read'
sources=['test/data_core/sqlite_coexistence_test.cc','client/phi_data_core_runtime.cc','client/phi_data_core_effects.cc','client/phi_data_core_migration.cc','datacore/codec/wire.cc',str(client/'data_core_generated/datacore/codec/host_v1.cc')]
cmd=['/home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin/clang-cl','/nologo','/std:c++20','/MT','/EHsc','/utf-8','/DNOMINMAX','-fuse-ld=lld','/winsysroot/home/jx/Phi/chromuim/src/third_party/depot_tools/win_toolchain/vs_files/phi-vs18-sdk28000','/I.','/I'+str(client/'data_core_generated'),'/FI'+str(client/'data_core_generated/phi_legacy_sqlite_namespace.h'),*sources,str(client/'client_obj/sqlite3.obj'),str(package/'phi_ffi.lib'),'/Fo:'+str(out)+'/', '/Fe:'+str(out/'sqlite_coexistence_test.exe'),'/link','bcrypt.lib','ntdll.lib','userenv.lib','ws2_32.lib','advapi32.lib','crypt32.lib']
subprocess.run(cmd,cwd=root,check=True)
