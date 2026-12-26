#!/usr/bin/env python3
"""Generate the Windows host codec from the exact pinned schema and corpus."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent

def generate(output):
    lock = json.loads((ROOT / 'data-core-windows-preview.lock.json').read_text())
    source = ROOT / 'third_party/phi_data_core'
    proto = source / 'phi_host.proto'
    if hashlib.sha256(proto.read_bytes()).hexdigest() != lock['host_proto_sha256']:
        raise SystemExit('Windows host schema differs from the pinned digest')
    subprocess.run([sys.executable, str(ROOT / 'datacore/tools/gen_host_codec.py'),
                    '--proto', str(proto), '--corpus', str(source / 'host_corpus'),
                    '--corpus-sha256', lock['host_corpus_sha256'],
                    '--out-dir', str(Path(output) / 'datacore/codec')], check=True)

if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: generate-data-core-codec.py <generated-include-root>')
    generate(sys.argv[1])
