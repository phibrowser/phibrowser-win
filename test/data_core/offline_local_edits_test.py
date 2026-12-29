"""Construct closed SQL fixtures. Never apply fixture writes to an input."""
from contextlib import closing
from pathlib import Path
import json
from offline_local_edits import snapshot
import sqlite3
import sys
import zipfile

from legacy_offline_recovery import recover, SUBJECTS


def exercise(pair, root):
    root.mkdir()
    for index,folder in enumerate(SUBJECTS,1):
        dest=root/folder
        dest.mkdir()
        source=dest/'data.sqlite'
        with zipfile.ZipFile(pair/(folder+'.zip')) as z:
            snapshot(pair/(folder+'-input')/'data.sqlite',source,
                     json.loads(z.read('checkpoint/checkpoint-manifest.json'))['source'])
        with closing(sqlite3.connect(source)) as c, c:
            c.execute('UPDATE store_meta SET storage_commit_sequence=storage_commit_sequence+1,view_revision=view_revision+1')
            c.execute("UPDATE tab_rows SET override_title='Edited after upgrade' WHERE row_kind=1")
            c.execute("UPDATE spaces SET name='Edited Space' WHERE local_id=(SELECT min(local_id) FROM spaces)")
            c.execute("""INSERT INTO tab_rows(local_id,row_kind,source_type,title,url,local_index,created_at,updated_at,source,icon,is_opened,created_by_chromium,needs_metadata,profile_id,pin_lineage,pin_dormant,content_stamp,location_stamp,pin_owner_kind,pin_owner_id,revision)
                SELECT ?,3,1,'Edited Pin','https://pin.invalid/',0,created_at,updated_at,0,'default',0,0,0,'Profile 1',?,0,0,0,1,'Profile 1',1 FROM tab_rows LIMIT 1""",
                ('ee000000-0000-4000-8000-00000000000'+str(index),
                 ('ee000000-0000-4000-8000-00000000001'+str(index)).encode()))
    recover(pair,root/'held',root)
    with zipfile.ZipFile(root/'held/legacy-offline.zip') as z:
        for folder in SUBJECTS:
            with closing(sqlite3.connect(':memory:')) as c:
                c.deserialize(z.read('user/Phi/users/'+folder+'/localDB/LocalStore.sqlite'))
                assert c.execute("SELECT count(*) FROM tab WHERE type=1 AND profileId='Profile 1' AND spaceId IS NULL AND title='Edited Pin'").fetchone()==(1,)
                assert c.execute("SELECT count(*) FROM space WHERE name='Edited Space'").fetchone()==(1,)
                if folder=='synthetic_user':
                    assert c.execute("SELECT count(*) FROM tab WHERE overrideTitle='Edited after upgrade'").fetchone()==(1,)
    print('PASS held edited bookmark, two Space edits and two Profile Pins')
    for case, sql, error in [
            ('identity', "UPDATE store_meta SET store_uuid=randomblob(16)",'changed account'),
            ('revision', "UPDATE store_meta SET view_revision=1",'older store'),
            ('settings', "UPDATE setting_values SET revision=revision+1",'setting_values'),
            ('owner', "UPDATE tab_rows SET pin_owner_id='Default' WHERE row_kind=3",'Pin owner')]:
        import shutil
        damaged = root/case/'synthetic_user'
        damaged.mkdir(parents=True)
        scratch=damaged/'data.sqlite'
        shutil.copyfile(root/'synthetic_user'/'data.sqlite',scratch)
        with closing(sqlite3.connect(scratch)) as c, c:
            assert c.execute(sql).rowcount>0
        try:
            recover(pair,root/case/'held',root/case)
        except ValueError as exc:
            assert error in str(exc), str(exc)
        else:
            raise AssertionError('accepted '+case)
        assert not (root/case/'held/legacy-offline.zip').exists()
    print('PASS changed store, revision regression, settings drift and wrong Pin owner refused')


if __name__=='__main__':
    exercise(*map(Path,sys.argv[1:]))
