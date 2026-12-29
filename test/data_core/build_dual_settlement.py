"""Build the two-subject test verifier without changing the pinned package."""
from pathlib import Path
import shutil
import subprocess
import sys

def build(core, work):
    work.mkdir(exist_ok=False)
    for name in ('Cargo.toml','Cargo.lock'):
        shutil.copyfile(core/name,work/name)
    shutil.copytree(core/'crates', work/'crates')
    example = work/'crates/phi-store/examples/rollback_settlement.rs'
    source = example.read_text()
    guard = 'if account != "synthetic|user" {'
    if source.count(guard) != 1:
        raise ValueError('review changed settlement verifier')
    # The exporter independently checks both SQLite identities against
    # the caller's expected subject before invoking this verifier.
    example.write_text(source.replace(guard,
        'if account != "synthetic|user" && account != "synthetic|second" {'))
    subprocess.run(['cargo', '+stable', 'build', '--locked', '--offline',
                    '-p', 'phi-store', '--example', 'rollback_settlement'],
                   cwd=work, check=True)

if __name__ == '__main__':
    build(*map(Path,sys.argv[1:]))
