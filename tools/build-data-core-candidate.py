#!/usr/bin/env python3
"""Build an experimental Windows package. Does NOT enable browser integration.

Requires a clean checkout or the exact explicitly pinned preview patch, the
Windows Rust target, clang-cl, llvm-lib and a Windows SDK sysroot. The output
manifest is deliberately not a production compatibility approval.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]

def run(args, **kwargs):
    return subprocess.check_output(args, text=True, **kwargs).strip()

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source', type=Path, required=True)
    p.add_argument('--lock', type=Path, default=ROOT / 'data-core-candidate.lock.json')
    p.add_argument('--clang-dir', type=Path, required=True)
    p.add_argument('--winsysroot', type=Path, required=True)
    p.add_argument('--llvm-lib', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    args = p.parse_args()
    pin = json.loads(args.lock.read_text())
    src = args.source.resolve()
    out = args.out.resolve()
    if out.exists():
        p.error("output already exists; preserve the previous candidate and choose a new directory")
    if run(['git', 'rev-parse', 'HEAD'], cwd=src) != pin['revision']:
        p.error('source revision differs from candidate pin')
    patch = None
    def check_source():
        if 'source_patch' in pin:
            spec = importlib.util.spec_from_file_location('core_patch', ROOT / 'tools/data-core-patch.py')
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            candidate = (ROOT / pin['source_patch']).read_bytes()
            if hashlib.sha256(candidate).hexdigest() != pin['source_patch_sha256']:
                p.error('patch digest differs from preview pin')
            if module.source_patch(src) != candidate:
                p.error('source changes differ from the exact pinned patch')
            return candidate
        if run(['git', 'status', '--porcelain'], cwd=src):
            p.error('source changes are not allowed without an explicit patch pin')
        return None
    patch = check_source()
    rust = run(['rustc', '+stable', '--version'])
    if rust != pin['candidate_rustc']:
        p.error('candidate compiler differs from pin; review and repin explicitly')
    env = os.environ.copy()
    # Ambient flags must not silently override the pinned CRT choice.
    env.pop("RUSTFLAGS", None)
    env.pop("CARGO_ENCODED_RUSTFLAGS", None)
    env.update({
        'CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS': '-C target-feature=+crt-static',
        'CC_x86_64_pc_windows_msvc': str(args.clang_dir.resolve() / 'clang-cl'),
        'AR_x86_64_pc_windows_msvc': str(args.llvm_lib.resolve()),
        'CFLAGS_x86_64_pc_windows_msvc': '/winsysroot' + str(args.winsysroot.resolve()),
    })
    subprocess.run(['cargo', '+stable', 'build', '--locked', '--offline', '--release',
                    '-p', 'phi-ffi', '--target', pin['target']], cwd=src, env=env, check=True)
    check_source()  # Refuse concurrent source edits during the build.
    out.mkdir(parents=True, exist_ok=False)
    files = {'phi_ffi.lib': src / 'target' / pin['target'] / 'release/phi_ffi.lib'}
    for name in ['phi_core.h', 'phi_host.proto', 'module.modulemap']:
        files[name] = src / 'include' / name
    for name in ['Cargo.lock', 'LICENSE', 'NOTICE']:
        files[name] = src / name
    if pin.get('windows_import_bridge_abi') == 1:
        files['phi_windows_import.h'] = src / 'include/phi_windows_import.h'
    if pin.get('windows_guest_merge_abi') == 1:
        files['phi_windows_guest.h'] = src / 'include/phi_windows_guest.h'
    files['baseline.json'] = src / 'compatibility/baseline.json'
    if patch is not None:
        files['source.patch'] = ROOT / pin['source_patch']
    hashes = {}
    for name, source in files.items():
        shutil.copyfile(source, out / name)
        hashes[name] = hashlib.sha256((out / name).read_bytes()).hexdigest()
    manifest = dict(pin, files=hashes, status='experimental-not-approved-for-cutover')
    (out / 'candidate-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(out)

if __name__ == '__main__':
    main()
