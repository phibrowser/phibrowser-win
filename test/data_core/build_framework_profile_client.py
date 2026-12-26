"""Build the isolated real-browser test client without replacing prior evidence."""
from pathlib import Path
import subprocess
root=Path(__file__).resolve().parents[2];out=root/'out/data-core-migration/native-framework-startup-client';out.mkdir(exist_ok=True)
cmd=['/home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin/clang-cl','/nologo','/std:c++20','/MT','/EHsc','/LD','/DNOMINMAX','/DUNICODE','/D_UNICODE','-fuse-ld=lld','/winsysroot/home/jx/Phi/chromuim/src/third_party/depot_tools/win_toolchain/vs_files/phi-vs18-sdk28000','/I.','/Iclient/compat','test/data_core/framework_profile_client.cc','client/phi_data_core_startup_fence.cc','/Fo:'+str(out)+'/', '/Fe:'+str(out/'phi_client.dll'),'/link','user32.lib']
subprocess.run(cmd,cwd=root,check=True)
