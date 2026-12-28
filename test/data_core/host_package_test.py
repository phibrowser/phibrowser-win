"""Check the reviewed Windows distribution against an isolated proposed pin."""
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.data_core_package import verify_package

source = Path(sys.argv[1])
revision = sys.argv[2]
with tempfile.TemporaryDirectory(dir=source.parent) as work:
    root = Path(work)
    package = root / 'package'
    shutil.copytree(source, package)
    contracts = root / 'third_party/phi_data_core'
    contracts.mkdir(parents=True)
    for name in ('phi_core.h', 'phi_windows_import.h', 'phi_windows_guest.h', 'phi_host.proto'):
        shutil.copyfile(source/name, contracts/name)
    manifest = package / 'manifest.json'
    original = json.loads(manifest.read_bytes())

    def pin():
        lock = dict(package_format='windows-host-v1', core_revision=revision, cutover_enabled=False,
                    manifest_sha256=hashlib.sha256(manifest.read_bytes()).hexdigest())
        (root/'data-core-windows-package.lock.json').write_text(json.dumps(lock))

    def reject(case):
        try:
            verify_package(root, package, 'x64')
        except ValueError:
            return
        raise AssertionError('accepted ' + case)

    pin()
    verify_package(root, package, 'x64')
    for key, value in [('core_revision', '0'*40), ('windows_import_bridge_abi', True),
                       ('windows_guest_merge_abi', 2), ('windows_guest_visit_abi', 0),
                       ('windows_legacy_import_supported', False), ('core_tree_clean', False),
                       ('crt', 'dynamic'), ('architecture', 'arm64'), ('data_schema', 12)]:
        manifest.write_text(json.dumps({**original, key:value}))
        pin()
        reject(key)
    shutil.copyfile(source/'manifest.json', manifest)
    reject('changed manifest')
    pin()
    header = contracts/'phi_windows_guest.h'
    header.write_text('different')
    reject('mismatched header')
    shutil.copyfile(source/header.name, header)
    (package/'phi_ffi.lib').write_bytes(b'wrong')
    reject('modified library')
print('PASS pinned host package and 12 rejection cases')
