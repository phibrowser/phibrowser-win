"""Generate two independent offline roots for a reviewed synthetic pair."""
from pathlib import Path
import json
import os
import sys
import zipfile

from legacy_offline_recovery import recover
from shared_rejoin import GLOBAL, HOLD, STATE, SUBJECTS, digest, sync_directory

pair, out = map(Path, sys.argv[1:])
out.mkdir()
pending = out/'separate.pending'
baseline = {}
with zipfile.ZipFile(pending,'x',zipfile.ZIP_DEFLATED) as bundle:
    for folder in SUBJECTS:
        source = pair/(folder+'.zip')
        before = digest(source)
        recover(pair, out/folder, selected=folder)
        with zipfile.ZipFile(source) as original, zipfile.ZipFile(out/folder/'legacy-offline.zip') as view:
            assert view.read(GLOBAL) == original.read(GLOBAL)
            baseline[folder] = json.loads(view.read(GLOBAL))
            state = STATE+folder+'.json'
            prefix = 'user/Phi/users/'+folder+'/'
            assert view.read(state) == original.read('checkpoint/state.json')
            assert view.read(prefix+'localDB/LocalStore.sqlite') == original.read('checkpoint/LocalStore.sqlite')
            assert json.loads(view.read(prefix+'sync/marker.json'))['requiresReconfiguration']
            assert not json.loads(view.read(HOLD))['production_rejoin_allowed']
            for name in view.namelist():
                assert not name.startswith(STATE) or name == state
                assert not name.startswith('user/Phi/users/') or name.startswith(prefix)
                assert not name.endswith(('/device_key.dat','/PhiAuth.dat'))
                bundle.writestr(folder+'/'+name,view.read(name))
        assert digest(source) == before
a,b = baseline.values()
keys = [k for k in a if k.endswith('.phiSyncTs')]
assert set(a)==set(b) and any(a[k]!=b[k] for k in keys)
os.rename(pending,out/'separate.zip')
sync_directory(out)
print('PASS distinct clocks preserved',sum(a[k]!=b[k] for k in keys),'of',len(keys))
