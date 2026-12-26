from pathlib import Path
import re,subprocess
root=Path(__file__).resolve().parents[2];out=root/'out/data-core-migration/profile-ui-route';out.mkdir(exist_ok=True)
s=(root/'client/compat/chrome/browser/phinomenon/phi_framework/phi_framework_api.h').read_text().split('class PHI_ABI_INTERFACE PhiFramework {',1)[1].split('\n};',1)[0]
s=re.sub(r'//[^\n]*','',s)
methods=re.findall(r'virtual\s+([^;{]+?)\s*=\s*0;',s,re.S)
assert len(methods)==190
mock=['#include "chrome/browser/phinomenon/phi_framework/phi_framework_api.h"','namespace phi_framework { class MockFramework: public PhiFramework {public: int calls=0;']
for m in methods:mock.append(m+' override {++calls;'+('return;' if m.strip().startswith('void ') else 'return {};')+'}')
mock.append('}; }');(out/'mock_framework.h').write_text('\n'.join(mock))
cmd=['/home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin/clang-cl','/nologo','/std:c++20','/MT','/EHsc','/DNOMINMAX','/DUNICODE','/D_UNICODE','-fuse-ld=lld','/winsysroot/home/jx/Phi/chromuim/src/third_party/depot_tools/win_toolchain/vs_files/phi-vs18-sdk28000','/I.','/Iclient/compat','/Iphi-client-core/core/client/compat','/Iphi-client-core/core','/Iout/data-core-migration/data_core_generated','/I'+str(out),'test/data_core/profile_ui_route_test.cc','client/phi_profile_service.cc','client/phi_data_core_store.cc','client/phi_data_core_profile_work.cc','client/phi_data_core_command_work.cc','client/phi_data_core_ui_session.cc','out/data-core-migration/legacy-codec-witness/client-objects.lib','/Fo:'+str(out)+'/','/Fe:'+str(out/'profile_ui_route_test.exe'),'/link','bcrypt.lib','advapi32.lib','ws2_32.lib','crypt32.lib','user32.lib','shell32.lib','ole32.lib','dwmapi.lib','shlwapi.lib','comctl32.lib','uxtheme.lib','gdi32.lib','winhttp.lib','version.lib','dbghelp.lib','winmm.lib','propsys.lib','oleaut32.lib','dwrite.lib','d2d1.lib','imm32.lib']
subprocess.run(cmd,cwd=root,check=True)
