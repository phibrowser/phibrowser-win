"""Prepare separate held legacy views from one closed two-account archive.

The legacy preferences and sync sidecars are global. Never overlay the two
views or present a partial pair as ready for a browser launch.
"""
import hashlib
import json
import os
from pathlib import Path
import sys
import zipfile

from export_rejoin_checkpoint import export, sync_directory
from materialize_general_rejoin import SUBJECTS, materialize, verify_archive_source

def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

def prepare(archive, expected, verifier, output):
    assert digest(archive) == expected
    output.mkdir(exist_ok=False)
    hold = output/'ONLINE-REJOIN-NOT-AUTHORIZED'
    with hold.open('x') as f:
        f.write('Synthetic offline views only. Never install either view.\n')
        f.flush()
        os.fsync(f.fileno())
    sync_directory(output)
    sync_directory(output.parent)
    records = {}
    for folder, subject in SUBJECTS.items():
        source = output/(folder+'-input')
        source.mkdir()
        template = source/'LocalStore.sqlite'
        with zipfile.ZipFile(archive) as z:
            # Read only known names. materialize verifies all Windows paths.
            prefix = f'user/Phi/users/{folder}/'
            for item in z.infolist():
                name = item.filename.replace('\\','/')
                if name == prefix+'localDB/LocalStore.sqlite':
                    template.write_bytes(z.read(item))
                for db in ('data.sqlite','control.sqlite','data.sqlite-wal','control.sqlite-wal'):
                    if name == prefix+'dataCore/'+db:
                        (source/db).write_bytes(z.read(item))
        verify_archive_source(archive,source,folder=folder)
        other = next(k for k in SUBJECTS if k != folder)
        try:
            export(source,output/'wrong-subject',verifier,expected_account=SUBJECTS[other])
        except AssertionError:
            assert not (output/'wrong-subject').exists()
        else:
            raise AssertionError('accepted switched account')
        view = output/folder
        materialize(archive,source,template,view,expected,folder=folder,verifier=verifier)
        checkpoint = view/'checkpoint'
        manifest = json.loads((checkpoint/'checkpoint-manifest.json').read_bytes())
        assert manifest['account']==subject and manifest['production_rejoin_allowed'] is False
        assert (view/'user.data-core-rejoin/hold.json').is_file()
        user = view/'user'
        assert digest(user/'Phi/users'/folder/'localDB/LocalStore.sqlite') == digest(checkpoint/'LocalStore.sqlite')
        assert digest(user/'Phi/syncstate'/(folder+'.json')) == digest(checkpoint/'state.json')
        with zipfile.ZipFile(archive) as z:
            for item in z.infolist():
                name = item.filename.replace('\\','/')
                if name.startswith('user/Phi/users/'+other+'/') or name == 'user/Phi/syncstate/'+other+'.json':
                    if not name.endswith('/'):
                        assert digest(view/name) == hashlib.sha256(z.read(item)).hexdigest()
        records[folder] = dict(store=manifest['store'], archive=digest(view.with_suffix('.zip')))
        print('PASS subject binding, legacy projection and sibling preservation',folder)
    assert len(set(r['store'] for r in records.values()))==2
    assert digest(archive)==expected
    # The old reader has ONE device-wide sidecar. Matching preferences do
    # not imply matching stamps. Keep divergent views strictly separate.
    conflicts = {}
    for name in ('PhiPreferences.json','PhiSyncSidecars.json'):
        left, right = [json.loads((output/k/'user'/name).read_bytes()) for k in SUBJECTS]
        conflicts[name] = sum(k not in left or k not in right or
                              json.dumps(left[k],sort_keys=True)!=json.dumps(right[k],sort_keys=True)
                              for k in left.keys() | right.keys())
    print('Device-wide differences', conflicts)
    with zipfile.ZipFile(output/'offline-checkpoints.zip','x',zipfile.ZIP_DEFLATED) as z:
        for k in SUBJECTS:
            for p in (output/k/'checkpoint').iterdir():
                if p.is_file():
                    z.write(p,k+'/'+p.name)
            z.write(output/k/'user/PhiSyncSidecars.json',k+'/PhiSyncSidecars.json')
    with (output/'pair.pending').open('x') as f:
        json.dump(dict(views=records, source=expected, device_wide_differences=conflicts, shared_restore_allowed=False, production_rejoin_allowed=False),f)
        f.flush()
        os.fsync(f.fileno())
    os.rename(output/'pair.pending',output/'offline-pair.json')
    sync_directory(output)

if __name__=='__main__':
    archive, expected, verifier, output = sys.argv[1:]
    prepare(Path(archive),expected,Path(verifier),Path(output))
