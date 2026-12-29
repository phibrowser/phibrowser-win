"""Combine two held synthetic views for an account-aware reader only."""
from contextlib import ExitStack
import base64
import json
import os
from pathlib import Path
import sys
import zipfile

from dual_rejoin_test import digest
from export_rejoin_checkpoint import sync_directory
from materialize_general_rejoin import SUBJECTS

STATE = 'user/Phi/syncstate/'
GLOBAL = 'user/PhiSyncSidecars.json'
HOLD = 'user.data-core-rejoin/hold.json'


def encode(value):
    return json.dumps(value, sort_keys=True, allow_nan=False).encode()


def combine(pair, output):
    record = json.loads((pair/'offline-pair.json').read_bytes())
    assert record['production_rejoin_allowed'] is False
    assert set(record['views']) == set(SUBJECTS)
    assert (pair/'ONLINE-REJOIN-NOT-AUTHORIZED').is_file()
    output.mkdir(exist_ok=False)
    pending = output/'shared.pending'
    with ExitStack() as stack:
        views = {}
        stores = {}
        for folder, subject in SUBJECTS.items():
            path = pair/(folder+'.zip')
            entry = record['views'][folder]
            assert digest(path) == entry['archive']
            z = views[folder] = stack.enter_context(zipfile.ZipFile(path))
            assert len(set(z.namelist())) == len(z.namelist())
            hold = json.loads(z.read(HOLD))
            assert hold['production_rejoin_allowed'] is False
            assert hold['native_archive_sha256'] == record['source']
            m = json.loads(z.read('checkpoint/checkpoint-manifest.json'))
            assert m['account'] == subject and m['store'] == entry['store']
            assert m['production_rejoin_allowed'] is False
            stores[subject] = m['store']
        assert len(set(stores.values())) == len(stores)
        # Never choose a winner for conflicting device-wide preferences or
        # unexpected shared files. The original device sidecar stays archived.
        def shared(z):
            return {n for n in z.namelist() if n.startswith('user/')
                    and not n.startswith(STATE) and n != GLOBAL
                    and n != 'user/rollback-browser-witness.json'
                    and not any(n.startswith('user/Phi/users/'+k+'/') for k in SUBJECTS)}
        a,b = views.values()
        assert shared(a) == shared(b)
        result = stack.enter_context(zipfile.ZipFile(pending,'x',zipfile.ZIP_DEFLATED))
        result.writestr(HOLD, a.read(HOLD))
        result.writestr('ONLINE-REJOIN-NOT-AUTHORIZED', a.read('ONLINE-REJOIN-NOT-AUTHORIZED'))
        for name in sorted(shared(a)):
            data = a.read(name)
            assert data == b.read(name), 'incompatible shared files'
            result.writestr(name,data)
        allowed = {STATE+k+'.json'+suffix for k in SUBJECTS
                   for suffix in ('','.before-general-rejoin')}
        for folder, z in views.items():
            assert all(n in allowed for n in z.namelist() if n.startswith(STATE))
            prefix = 'user/Phi/users/'+folder+'/'
            for name in z.namelist():
                if name.startswith(prefix):
                    result.writestr(name,z.read(name))
                if name.startswith('checkpoint/'):
                    result.writestr(folder+'/'+name[11:],z.read(name))
            assert z.read(prefix+'localDB/LocalStore.sqlite') == z.read('checkpoint/LocalStore.sqlite')
            state = STATE+folder+'.json'
            assert z.read(state) == z.read('checkpoint/state.json')
            result.writestr(state+'.before-general-rejoin',z.read(state+'.before-general-rejoin'))
            values = json.loads(z.read(GLOBAL))
            for row in json.loads(z.read('checkpoint/settings-local.json')):
                key = row['key']
                assert values[key+'.phiSyncTs'] == str(row['stamp'])
                assert base64.b64decode(values[key+'.phiSyncVal'],validate=True).hex() == row['stamped_signature']
            subject = SUBJECTS[folder]
            binding = {'phi.rollback.subject': subject, 'phi.rollback.store': stores[subject]}
            cursor = json.loads(z.read(state))
            assert not binding.keys() & (values.keys() | cursor.keys())
            result.writestr(state,encode(cursor | binding))
            result.writestr(STATE+'sidecars-v1/'+folder+'.json',encode(values | binding))
        result.writestr(STATE+'sidecars-v1.json',encode(dict(schema=1,stores=stores)))
        assert len(set(result.namelist())) == len(result.namelist())
    with pending.open('rb') as f:
        os.fsync(f.fileno())
    # Export only offline synthetic test inputs, never native login data.
    with zipfile.ZipFile(pending) as z, zipfile.ZipFile(output/'witness.zip','x',zipfile.ZIP_DEFLATED) as w:
        assert z.testzip() is None
        for name in z.namelist():
            if name.startswith(STATE) or name.startswith(tuple(k+'/' for k in SUBJECTS)):
                w.writestr(name,z.read(name))
    os.rename(pending,output/'shared-held.zip')
    sync_directory(output)
    sync_directory(output.parent)
    print('PASS combined held views with isolated state and sidecars')


if __name__=='__main__':
    combine(*map(Path,sys.argv[1:]))
