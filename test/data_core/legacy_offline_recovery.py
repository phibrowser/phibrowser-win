"""Produce an offline, held shared profile for the pre-migration Windows reader.

Only closed synthetic pairs are supported. The authenticated original and
both exact settings baselines stay in the source, outside the launch tree.
"""
import json
import os
from pathlib import Path
import sys
import zipfile

from shared_rejoin import combine, digest, encode, GLOBAL, HOLD, STATE, SUBJECTS, sync_directory


def legacy_sidecars(values):
    # Only clocks may diverge. A common lower bound cannot beat either
    # settled value on the first LWW merge. This alone cannot make a live
    # switch safe: ApplySettings replaces the shared clock on every pull.
    result, other = values
    if result.keys() != other.keys():
        raise ValueError('inconsistent settings keys')
    result = dict(result)
    for key, value in other.items():
        if key.endswith('.phiSyncTs'):
            stamps = (result[key], value)
            if any(not isinstance(v,str) or not v.isascii() or not v.isdecimal()
                   or str(int(v)) != v or int(v) >= 2**63 for v in stamps):
                raise ValueError('invalid clock')
            result[key] = str(min(map(int, stamps)))
        elif encode(result[key]) != encode(value):
            raise ValueError('incompatible shared setting')
    return result


def recover(pair, output, edits=None, *, selected=None):
    # The reviewed pair is synthetic. One root per subject avoids replacing
    # divergent account clocks with a shared approximation in the old reader.
    if not __debug__ or (selected is not None and selected not in SUBJECTS):
        raise ValueError('unverified account or disabled fixture checks')
    output.mkdir(exist_ok=False)
    combine(pair,output/'preserved')
    source = output/'preserved/shared-held.zip'
    before = digest(source)
    pending = output/'offline.pending'
    with zipfile.ZipFile(source) as z, zipfile.ZipFile(pending,'x',zipfile.ZIP_DEFLATED) as dst:
        values = []
        skip = {'user/PhiAuth.dat','user/CDPAgentSocket','user/chrome_debug.log',
                'user/core-runtime-witness.log','user/Last Browser'}
        dst.writestr(HOLD,z.read(HOLD))
        dst.writestr('ONLINE-REJOIN-NOT-AUTHORIZED',z.read('ONLINE-REJOIN-NOT-AUTHORIZED'))
        for folder, subject in SUBJECTS.items():
            if selected is not None and folder != selected:
                continue
            if edits is not None:
                from offline_local_edits import local_rows
                db = 'user/Phi/users/'+folder+'/localDB/LocalStore.sqlite'
                if any(name.startswith(db+'-') for name in z.namelist()):
                    raise ValueError('legacy database has sidecars')
                dst.writestr(db,local_rows(pair, edits, output, z, folder))
                skip.add(db)
            side = json.loads(z.read(STATE+'sidecars-v1/'+folder+'.json'))
            state = json.loads(z.read(STATE+folder+'.json'))
            if side.get('phi.rollback.subject') != subject:
                raise ValueError('wrong sidecar owner')
            for key in ('phi.rollback.subject','phi.rollback.store'):
                assert side.pop(key) == state.pop(key)
            assert state == json.loads(z.read(folder+'/state.json'))
            dst.writestr(STATE+folder+'.json',z.read(folder+'/state.json') if selected else encode(state))
            values.append(side)
            prefix = 'user/Phi/users/'+folder+'/sync/'
            marker = json.loads(z.read(prefix+'marker.json'))
            assert marker == json.loads(z.read(folder+'/marker.json'))
            assert marker['formatVersion']==1 and marker['marker'] and marker['storeBirthday']
            assert not marker.get('removalPending') and not marker.get('resetOperationId')
            marker['requiresReconfiguration'] = True
            dst.writestr(prefix+'marker.json',encode(marker))
            skip.update({prefix+'marker.json',prefix+'device_key.dat'})
        if selected is None:
            dst.writestr(GLOBAL,encode(legacy_sidecars(values)))
        else:
            with zipfile.ZipFile(pair/(selected+'.zip')) as original:
                raw = original.read(GLOBAL)
                if encode(json.loads(raw)) != encode(values[0]):
                    raise ValueError('settings changed after verification')
                dst.writestr(GLOBAL,raw)
        for name in z.namelist():
            if not name.startswith('user/') or name.startswith(STATE) or name in skip:
                continue
            if selected is not None and name.startswith('user/Phi/users/') and not name.startswith(
                    'user/Phi/users/'+selected+'/'):
                continue
            if '/dataCore/' in name or name.endswith(('.before-general-rejoin','-witness')):
                continue
            if name.endswith('/device_key.dat') or name == GLOBAL:
                raise ValueError('unexpected legacy sync material')
            dst.writestr(name,z.read(name))
        assert len(set(dst.namelist())) == len(dst.namelist())
    with zipfile.ZipFile(pending) as candidate:
        assert candidate.testzip() is None
        assert not json.loads(candidate.read(HOLD))['production_rejoin_allowed']
    with pending.open('rb') as f:
        os.fsync(f.fileno())
    assert before == digest(source)
    os.rename(pending, output/'legacy-offline.zip')
    sync_directory(output)
    sync_directory(output.parent)
    print('PASS held native recovery, protected originals, no saved login or device keys')


if __name__ == '__main__':
    recover(*map(Path,sys.argv[1:]))
