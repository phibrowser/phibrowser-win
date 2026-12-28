"""Verify the pinned Windows candidate before static client linkage.
A package selection does not enable migration: build validation remains a C++
constant, and this candidate's manifest is explicitly non-cutover.
"""
import hashlib
import json
from pathlib import Path


def verify_package(repository, package, arch):
    repository, package = Path(repository), Path(package).resolve()
    if arch != 'x64':
        raise ValueError('the pinned data-core candidate supports Windows x64 only')
    pin = json.loads((repository / 'data-core-windows-package.lock.json').read_text())
    manifest_path = package / 'candidate-manifest.json'
    digest = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    if digest(manifest_path) != pin['manifest_sha256']:
        raise ValueError('data-core package manifest differs from the inspected pin')
    manifest = json.loads(manifest_path.read_text())
    if (manifest['target'] != 'x86_64-pc-windows-msvc' or
            manifest['crt'] != 'static' or manifest['cutover_enabled'] is not False):
        raise ValueError('unsupported data-core target, CRT or cutover manifest')
    for name, expected in manifest['files'].items():
        if Path(name).name != name or '/' in name or '\\' in name:
            raise ValueError('invalid package member path')
        if digest(package / name) != expected:
            raise ValueError('data-core package member differs: ' + name)
    candidate = json.loads((repository / pin['candidate_lock']).read_text())
    if (pin['cutover_enabled'] is not False or manifest.get('windows_guest_merge_abi') != 1
            or any(manifest.get(k) != v for k, v in candidate.items())
            or manifest['files'].get('source.patch') != digest(repository / candidate['source_patch'])):
        raise ValueError('inconsistent guest migration candidate')
    for name in ['phi_core.h', 'phi_windows_import.h', 'phi_windows_guest.h', 'phi_host.proto']:
        if digest(repository / 'third_party/phi_data_core' / name) != manifest['files'][name]:
            raise ValueError('client contract differs from package: ' + name)
    return package / 'phi_ffi.lib', pin['manifest_sha256']
