"""Build the production manager against the pinned Windows host test archive."""
from pathlib import Path
import ast,subprocess
root=Path(__file__).resolve().parents[2]
# Keep the common ABI mock and compiler flags identical to the profile witness.
ns={};tree=ast.parse((root/'test/data_core/build_profile_ui_test.py').read_text())
for node in tree.body:
 if isinstance(node,ast.Expr) and isinstance(node.value,ast.Call) and isinstance(node.value.func,ast.Attribute) and node.value.func.attr=='run':break
 exec(compile(ast.Module(body=[node],type_ignores=[]),str(root/'test/data_core/build_profile_ui_test.py'),'exec'),{'__file__':str(root/'test/data_core/build_profile_ui_test.py'),**ns},ns)
cmd=ns['cmd'];out=root/'out/data-core-migration/startup-discovery';out.mkdir(exist_ok=True)
import shutil
archive=out/'support.lib';shutil.copyfile(root/'out/data-core-migration/legacy-codec-witness/client-objects.lib',archive)
subprocess.run(['/home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin/llvm-ar','d',str(archive),'phi_data_core_migration.obj','phi_data_core_linked_package.obj','phi_auth.obj'],check=True)
cmd=[str(archive) if x=='out/data-core-migration/legacy-codec-witness/client-objects.lib' else x for x in cmd]
cmd=[x for x in cmd if x not in ('client/phi_profile_service.cc','client/phi_data_core_store.cc','client/phi_data_core_profile_work.cc','client/phi_data_core_command_work.cc','client/phi_data_core_ui_session.cc')]
cmd=[('test/data_core/startup_discovery_test.cc' if x=='test/data_core/profile_ui_route_test.cc' else x) for x in cmd]
cmd=[('/Fo:'+str(out)+'/' if x.startswith('/Fo:') else '/Fe:'+str(out/'startup_discovery_test.exe') if x.startswith('/Fe:') else x) for x in cmd]
cmd[cmd.index('/link'):cmd.index('/link')]=['client/phi_data_core_guest_merge.cc','client/phi_data_core_startup.cc','client/phi_data_core_startup_fence.cc','client/phi_data_core_migration.cc','client/phi_data_core_linked_package.cc']
subprocess.run(cmd,cwd=root,check=True)
