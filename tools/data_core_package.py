"""Verify the pinned Windows distribution before static client linkage.
A package selection does not enable migration: build validation remains a C++
constant independent of the library capabilities.
"""
import hashlib
import json
import re
from pathlib import Path


def verify_package(repository, package, arch):
    repository, package = Path(repository), Path(package).resolve()
    if arch != 'x64':
        raise ValueError('the pinned data-core candidate supports Windows x64 only')
    pin = json.loads((repository / 'data-core-windows-package.lock.json').read_text())
    if pin.get('package_format') == 'windows-host-v1':
        return verify_host_package(repository, package, pin)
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


def verify_host_package(repository, package, pin):
    """Check the reviewed upstream distribution without granting cutover."""
    path = package / 'manifest.json'
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != pin['manifest_sha256']:
        raise ValueError('host manifest differs from pin')
    manifest = json.loads(raw)
    if pin.get('cutover_enabled') is not False or not re.fullmatch('[a-f0-9]{40}', pin['core_revision']):
        raise ValueError('invalid Windows host pin')
    expected = dict(format=1, platform='windows', architecture='x86_64',
                    target='x86_64-pc-windows-msvc', deployment_target='msvc', crt='static',
                    core_revision=pin['core_revision'], core_tree_clean=True,
                    abi_major=1, abi_minor=70, host_schema=1, data_schema=13,
                    windows_legacy_import_supported=True, windows_import_bridge_abi=1,
                    windows_guest_merge_abi=1, windows_guest_visit_abi=1)
    for key, value in expected.items():
        if type(manifest.get(key)) is not type(value) or manifest[key] != value:
            raise ValueError('incompatible host package: ' + key)
    contracts = {'phi_core.h', 'phi_windows_import.h', 'phi_windows_guest.h', 'phi_host.proto'}
    files = contracts | {'phi_ffi.lib', 'module.modulemap', 'Cargo.lock',
                         'baseline.json', 'LICENSE', 'NOTICE'}
    if set(manifest['files']) != files or manifest['source_baseline'] != manifest['files']['baseline.json']:
        raise ValueError('unexpected Windows package inventory or baseline')
    for name in files:
        member = package / name
        if member.is_symlink() or hashlib.sha256(member.read_bytes()).hexdigest() != manifest['files'][name]:
            raise ValueError('host package member differs: ' + name)
        if name in contracts and member.read_bytes() != (repository / 'third_party/phi_data_core' / name).read_bytes():
            raise ValueError('host contract differs: ' + name)
    return package / 'phi_ffi.lib', pin['manifest_sha256']
