from pathlib import Path
import ast,subprocess
root=Path(__file__).resolve().parents[2];ns={}
for node in ast.parse((root/'test/data_core/build_profile_ui_test.py').read_text()).body:
 if isinstance(node,ast.Expr) and isinstance(node.value,ast.Call) and isinstance(node.value.func,ast.Attribute) and node.value.func.attr=='run':break
 exec(compile(ast.Module(body=[node],type_ignores=[]),str(root/'test/data_core/build_profile_ui_test.py'),'exec'),{'__file__':str(root/'test/data_core/build_profile_ui_test.py'),**ns},ns)
cmd=ns['cmd'];out=root/'out/data-core-migration/url-router-core';out.mkdir(exist_ok=True)
cmd=[x for x in cmd if x!='client/phi_profile_service.cc']
cmd=[('test/data_core/url_router_core_test.cc' if x=='test/data_core/profile_ui_route_test.cc' else x) for x in cmd]
cmd=[('/Fo:'+str(out)+'/' if x.startswith('/Fo:') else '/Fe:'+str(out/'url_router_core_test.exe') if x.startswith('/Fe:') else x) for x in cmd]
cmd.insert(cmd.index('client/phi_data_core_store.cc'),'client/phi_url_router.cc')
subprocess.run(cmd,cwd=root,check=True)
