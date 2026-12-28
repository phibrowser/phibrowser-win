"""Compare stopped old browser evidence against the isolated recovery image."""
import json
from pathlib import Path
import sqlite3
import sys
from tempfile import TemporaryDirectory
import zipfile

from legacy_offline_recovery import GLOBAL, SUBJECTS


def verify(image, evidence):
    queries = [
        'select profileId,guid,displayName,bookmarkRootGuid,syncId from profile order by profileId',
        'select spaceId,name,profileId,colorHex,iconName,sortOrder,bookmarkRootGuid from space order by spaceId',
        'select guid,type,title,idx,url,spaceId,profileId,parentGuid,overrideTitle,pinLineageId,syncId,splitPartnerGuid,splitExtraPanes,layout from tab order by guid',
        'select * from browser_data_settings order by id',
        'select * from space_url_rule order by 1',
    ]
    with zipfile.ZipFile(image) as src, zipfile.ZipFile(evidence) as after:
        entries = {n.replace('\\','/'):n for n in after.namelist()}
        assert len(entries) == len(after.namelist())
        assert json.loads(src.read(GLOBAL)) == json.loads(after.read('PhiSyncSidecars.json'))
        profiles = json.loads(src.read('user/Local State'))['profile']['info_cache']
        for folder in SUBJECTS:
            base = 'user/Phi/users/'+folder+'/'
            marker = json.loads(after.read(entries[folder+'/marker.json']))
            assert marker['requiresReconfiguration'] is True
            assert marker == json.loads(src.read(base+'sync/marker.json'))
            with TemporaryDirectory(dir=evidence.parent) as tmp:
                path = Path(tmp)/'LocalStore.sqlite'
                for suffix in ('','-shm','-wal','-journal'):
                    name = folder+'/'+path.name+suffix
                    if name in entries:
                        assert suffix != '-journal'
                        Path(str(path)+suffix).write_bytes(after.read(entries[name]))
                a = sqlite3.connect(':memory:')
                a.deserialize(src.read(base+'localDB/LocalStore.sqlite'))
                b = sqlite3.connect(path.resolve().as_uri()+'?mode=ro',uri=True)
                try:
                    assert b.execute('pragma integrity_check').fetchall()==[('ok',)]
                    counts = []
                    for query in queries:
                        x,y = (db.execute(query).fetchall() for db in (a,b))
                        # Old Phi mirrors a missing display name from Chromium
                        # on first open. Never tolerate replacing a stored name.
                        if query == queries[0]:
                            x = [(pid, guid, name if name is not None else profiles[pid]['name'], root, sid)
                                 for pid,guid,name,root,sid in x]
                        assert x==y, (folder,query,len(x),len(y))
                        counts.append(len(x))
                    print('PASS',folder,'profiles, Spaces, tabs, settings, rules',counts)
                finally:
                    a.close()
                    b.close()
        print('PASS unchanged global settings metadata and reconfiguration markers')


if __name__ == '__main__':
    verify(*map(Path,sys.argv[1:]))
