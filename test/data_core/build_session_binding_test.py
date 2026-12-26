"""Build the session binding test with the pinned Windows host toolchain."""
from pathlib import Path
import ast, subprocess

root = Path(__file__).resolve().parents[2]
source = root / 'test/data_core/build_profile_ui_test.py'
ns = {}
for node in ast.parse(source.read_text()).body:
    if (isinstance(node, ast.Expr) and isinstance(node.value, ast.Call)
            and isinstance(node.value.func, ast.Attribute) and node.value.func.attr == 'run'):
        break
    exec(compile(ast.Module(body=[node], type_ignores=[]), str(source), 'exec'),
         {'__file__': str(source), **ns}, ns)
out = root / 'out/data-core-migration/session-binding'
out.mkdir(exist_ok=True)
cmd = [x for x in ns['cmd'] if x != 'client/phi_profile_service.cc']
cmd = [('test/data_core/session_binding_test.cc' if x == 'test/data_core/profile_ui_route_test.cc'
        else '/Fo:' + str(out) + '/' if x.startswith('/Fo:')
        else '/Fe:' + str(out / 'session_binding_test.exe') if x.startswith('/Fe:')
        else x) for x in cmd]
cmd.insert(cmd.index('/link'), 'client/phi_data_core_session_binding.cc')
subprocess.run(cmd, cwd=root, check=True)
