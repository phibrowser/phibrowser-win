"""Fault injection into disposable copies of a held synthetic pair."""
import json
from pathlib import Path
import sys
import zipfile

from shared_rejoin import combine, digest, GLOBAL, HOLD, STATE

pair, root = map(Path,sys.argv[1:])
root.mkdir(exist_ok=False)
manifest = (pair/'offline-pair.json').read_bytes()
original = json.loads(manifest)
for case, target in (
    ('wrong-store', 'checkpoint/checkpoint-manifest.json'),
    ('missing-hold', HOLD),
    ('changed-preference', 'user/PhiPreferences.json'),
    ('wrong-stamp', GLOBAL),
    ('swapped-cursor', STATE+'synthetic_second.json'),
    ('unexpected-state', STATE+'unexpected.json'),
    ('mixed-source', HOLD),
):
    work = root/case
    work.mkdir()
    (work/'ONLINE-REJOIN-NOT-AUTHORIZED').touch()
    (work/'synthetic_user.zip').symlink_to((pair/'synthetic_user.zip').resolve())
    changed = work/'synthetic_second.zip'
    with zipfile.ZipFile(pair/changed.name) as src, zipfile.ZipFile(changed,'x') as dst:
        for name in src.namelist():
            data = src.read(name)
            if name == target:
                if case == 'missing-hold':
                    continue
                obj = json.loads(data)
                if case == 'wrong-store':
                    obj['store'] = original['views']['synthetic_user']['store']
                elif case == 'wrong-stamp':
                    for key in obj:
                        if key.endswith('.phiSyncTs'):
                            obj[key] = '-1'
                elif case == 'mixed-source':
                    obj['native_archive_sha256'] = '0'*64
                else:
                    obj['changed'] = True
                data = json.dumps(obj).encode()
            dst.writestr(name,data)
        if case == 'unexpected-state':
            dst.writestr(target,b'{}')
    record = json.loads(manifest)
    record['views']['synthetic_second']['archive'] = digest(changed)
    (work/'offline-pair.json').write_text(json.dumps(record))
    try:
        combine(work,work/'test')
    except (AssertionError,KeyError,ValueError):
        assert not (work/'test/shared-held.zip').exists()
        print('PASS refused',case)
    else:
        raise AssertionError(case)
assert (pair/'offline-pair.json').read_bytes() == manifest
for folder, record in original['views'].items():
    assert digest(pair/(folder+'.zip')) == record['archive']
