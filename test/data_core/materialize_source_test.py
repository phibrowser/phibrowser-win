"""Closed native/core copy correlation, before writing rollback output."""
from pathlib import Path
import shutil,subprocess,sys,zipfile
from materialize_general_rejoin import verify_archive_source
root=Path(sys.argv[1]);root.mkdir(exist_ok=False)
source=root/'source';source.mkdir()
prefix='user/Phi/users/synthetic_user/dataCore/'
files={'data.sqlite':b'data','control.sqlite':b'control','data.sqlite-wal':b'wal'}
for name,data in files.items():(source/name).write_bytes(data)
def archive(name,values):
 p=root/(name+'.zip')
 with zipfile.ZipFile(p,'x') as z:
  for n,v in values:z.writestr(prefix+n,v)
 return p
valid=archive('valid',files.items());verify_archive_source(valid,source)
windows_dirs=root/'windows-directories.zip'
with zipfile.ZipFile(windows_dirs,'x') as z:
 z.writestr('user\\',b'')
 z.writestr('user\\Phi\\',b'')
 for n,v in files.items():z.writestr((prefix+n).replace('/','\\'),v)
verify_archive_source(windows_dirs,source)
cases={
 'core-journal':list(files.items())+[('control.sqlite-journal',b'hot')],
 'legacy-journal':list(files.items())+[('LocalStore.SQLITE-JOURNAL',b'hot')],
 'different-database':[(n,b'other' if n=='data.sqlite' else v) for n,v in files.items()],
 'different-wal':[(n,b'other' if n=='data.sqlite-wal' else v) for n,v in files.items()],
 'missing-wal':[(n,v) for n,v in files.items() if n!='data.sqlite-wal'],
 'extra-wal':list(files.items())+[('control.sqlite-wal',b'other')],
 'missing-database':[(n,v) for n,v in files.items() if n!='control.sqlite'],
 'case-collision':list(files.items())+[('DATA.SQLITE',b'data')],
 'trailing-dot':list(files.items())+[('data.sqlite.',b'other')],
 'trailing-space':list(files.items())+[('data.sqlite ',b'other')],
 'alternate-stream':list(files.items())+[('data.sqlite:stream',b'other')],
 'reserved-device':list(files.items())+[('CON.txt',b'other')],
 'reserved-superscript':list(files.items())+[('COM¹.txt',b'other')],
 'reserved-console':list(files.items())+[('CONIN$',b'other')],
 'parent-component':list(files.items())+[('../escape',b'other')],
 'invalid-character':list(files.items())+[('bad?name',b'other')],
 'empty-component':list(files.items())+[('sub//item',b'other')],
 'file-as-parent':list(files.items())+[('parent',b'file'),('parent/child',b'other')],
}
for name,values in cases.items():
 try:verify_archive_source(archive(name,values),source)
 except (AssertionError, ValueError):print('PASS refused',name)
 else:raise AssertionError('accepted '+name)
archive_link=root/'archive-symlink.zip'
with zipfile.ZipFile(archive_link,'x') as z:
 for n,v in files.items():z.writestr(prefix+n,v)
 link=zipfile.ZipInfo('user/link');link.create_system=3;link.external_attr=0o120777<<16
 z.writestr(link,'outside')
try:verify_archive_source(archive_link,source)
except AssertionError:print('PASS refused archive symlink')
else:raise AssertionError('accepted archive symlink')
links=root/'symlink-source';links.mkdir()
for n in files:(links/n).symlink_to((source/n).resolve())
try:verify_archive_source(valid,links)
except AssertionError:print('PASS refused symlink source')
else:raise AssertionError('accepted symlink')
assert {n:(source/n).read_bytes() for n in files}==files
for module in ('materialize_general_rejoin','export_rejoin_checkpoint','reverse_local_rows'):
 result=subprocess.run([sys.executable,'-O','-c','import '+module],cwd=Path(__file__).resolve().parent,capture_output=True,text=True)
 assert result.returncode!=0 and 'safety checks require Python assertions' in result.stderr, module
print('PASS optimized Python execution refused for rollback safety modules')
print('PASS exact closed checkpoint correlation and unsafe copy and Windows path combinations; source preserved')
