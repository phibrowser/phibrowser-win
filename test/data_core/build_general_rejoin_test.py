from pathlib import Path
import argparse
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('--shared', action='store_true', help='build the account-sidecar test')
parser.add_argument('--out', type=Path)
args = parser.parse_args()
name = 'shared_sidecar_test' if args.shared else 'general_rejoin_projection_test'

root=Path(__file__).resolve().parents[2];out=args.out.resolve() if args.out else root/'out/data-core-migration/general-rejoin-projection';out.mkdir(exist_ok=True)
cmd=['/home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin/clang-cl','/nologo','/std:c++20','/MT','/EHsc','/DNOMINMAX','/DUNICODE','/D_UNICODE','-fuse-ld=lld','/winsysroot/home/jx/Phi/chromuim/src/third_party/depot_tools/win_toolchain/vs_files/phi-vs18-sdk28000','/I.','/Iclient/compat','/Iphi-client-core/core/client/compat','/Iphi-client-core/core','/Iout/data-core-migration/data_core_generated','/I'+str(out),f'test/data_core/{name}.cc','out/data-core-migration/legacy-codec-witness/client-objects.lib','/Fo:'+str(out)+'/','/Fe:'+str(out/(name+'.exe')),'/link','bcrypt.lib','advapi32.lib','ws2_32.lib','crypt32.lib','user32.lib','shell32.lib','ole32.lib','dwmapi.lib','shlwapi.lib','comctl32.lib','uxtheme.lib','gdi32.lib','winhttp.lib','version.lib','dbghelp.lib','winmm.lib','propsys.lib','oleaut32.lib','dwrite.lib','d2d1.lib','imm32.lib']
subprocess.run(cmd,cwd=root,check=True)
