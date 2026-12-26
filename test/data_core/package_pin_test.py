from pathlib import Path
import json,sys,tempfile,shutil
root=Path(__file__).resolve().parents[2];sys.path.insert(0,str(root))
from tools.data_core_package import verify_package
package=root/'out/data-core-migration/windows-preview-isolated-read'
verify_package(root,package,'x64')
with tempfile.TemporaryDirectory(prefix='package-pin-',dir=root/'out/data-core-migration') as scratch:
 p=Path(scratch);shutil.copyfile(package/'candidate-manifest.json',p/'candidate-manifest.json')
 manifest=json.loads((p/'candidate-manifest.json').read_text())
 for name in manifest['files']:
  if name=='phi_ffi.lib':(p/name).write_bytes(b'wrong package member')
  else:(p/name).symlink_to(package/name)
 try:verify_package(root,p,'x64')
 except ValueError as e:assert 'member differs' in str(e)
 else:raise AssertionError('modified library accepted')
 (p/'candidate-manifest.json').write_text('{}')
 try:verify_package(root,p,'x64')
 except ValueError as e:assert 'manifest differs' in str(e)
 else:raise AssertionError('modified manifest accepted')
try:verify_package(root,package,'arm64')
except ValueError:pass
else:raise AssertionError('wrong architecture accepted')
print('PASS package pin: exact library/contracts, altered library/manifest and wrong architecture refusal')
