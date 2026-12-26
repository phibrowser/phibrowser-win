#!/usr/bin/env python3
"""Reproduce the reviewed core patch without staging or committing any work."""
import difflib
from pathlib import Path
import subprocess

NEW_FILES = (
    'crates/phi-ffi/src/windows_import.rs',
    'include/phi_windows_import.h',
    'crates/phi-store/src/windows_account.rs',
    'crates/phi-store/src/durability.rs',
    'crates/phi-store/examples/windows_stage.rs',
    'crates/phi-store/examples/rollback_settlement.rs',
    'crates/phi-store/examples/synthetic_space_diagnostic.rs',
    'crates/phi-store/src/data_rollback.rs',
    'crates/phi-store/src/windows_export.rs',
    'crates/phi-store/src/windows_legacy.rs',
    'crates/phi-store/src/windows_plan.rs',
    'crates/phi-store/src/windows_sync.rs',
    'crates/phi-store/src/windows_verify.rs',
)

def source_patch(source):
    unknown = subprocess.check_output(
        ['git', 'ls-files', '--others', '--exclude-standard'], cwd=source, text=True).splitlines()
    if set(unknown) != set(NEW_FILES):
        raise ValueError('unexpected untracked source files; preserve and review them before packaging')
    patch = subprocess.check_output(['git', 'diff', '--binary', 'HEAD'], cwd=source)
    for name in NEW_FILES:
        data = (source / name).read_text().splitlines(keepends=True)
        patch += (f'diff --git a/{name} b/{name}\nnew file mode 100644\n' + ''.join(
            difflib.unified_diff([], data, fromfile='/dev/null', tofile='b/' + name))).encode()
    return patch

if __name__ == '__main__':
    import argparse
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    a = p.parse_args()
    a.out.write_bytes(source_patch(a.source))
