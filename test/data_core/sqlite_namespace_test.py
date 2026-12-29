from pathlib import Path
import subprocess,sys
root=Path(__file__).resolve().parents[2];sys.path.insert(0,str(root))
from tools.generate_legacy_sqlite_namespace import generate
out=root/'out/data-core-migration/ui-session-release-client'
symbols=generate(root/'phi-client-core/third_party/sqlite/sqlite3.h',out/'data_core_generated/phi_legacy_sqlite_namespace.h')
nm='/home/jx/Phi/chromuim/src/third_party/llvm-build/Release+Asserts/bin/llvm-nm'
text=subprocess.check_output([nm,'--defined-only','--extern-only','--format=posix',str(out/'client_obj/sqlite3.obj')],text=True)
actual={line.split()[0] for line in text.splitlines() if line.split()}
assert not any(s.startswith('sqlite3') for s in actual),'unisolated SQLite export'
assert {'phi_legacy_sqlite3_open_v2','phi_legacy_sqlite3_prepare_v2','phi_legacy_sqlite3_close'}<=actual
assert {s.removeprefix('phi_legacy_') for s in actual if s.startswith('phi_legacy_')}<=symbols
print('PASS all legacy SQLite exports isolated; no unprefixed sqlite3 symbol; public API generated from pinned header')
