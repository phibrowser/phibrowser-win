"""Offline projection of renamed owners and routing rules into a held pair."""
from contextlib import closing
from pathlib import Path
import shutil, sqlite3, subprocess, sys, zipfile

source, exe, work = map(Path, sys.argv[1:])
work.mkdir()
images = {}
for folder in ('synthetic_user','synthetic_second'):
    core = work/(folder+'.sqlite')
    shutil.copyfile(source/folder/'data.sqlite',core)
    with closing(sqlite3.connect(core)) as db, db:
        sub,key = db.execute('SELECT account_storage_id,hex(migration_uuid) FROM store_meta').fetchone()
        db.execute("UPDATE profiles SET local_id='Renamed' WHERE local_id='Profile 1'")
        for table in ('profile_mappings','profile_local_state'):
            db.execute("UPDATE "+table+" SET local_id='Renamed' WHERE local_id='Profile 1'")
        for table in ('spaces','tab_rows','bookmark_roots'):
            db.execute("UPDATE "+table+" SET profile_id='Renamed' WHERE profile_id='Profile 1'")
        db.execute("UPDATE tab_rows SET pin_owner_id='Renamed' WHERE pin_owner_kind=1")
        for kind in range(4):
            db.execute("""INSERT INTO url_rules(local_id,host,path_prefix,target_kind,space_id,ask,sort_order,
                         created_at,content_stamp,target_stamp,pending_local_edit,revision)
                         SELECT ?,?,'/work',?,?,1,?,created_at,0,0,1,1 FROM tab_rows LIMIT 1""",
                       ('ee000000-0000-4000-8000-00000000000'+str(kind),
                        'route'+str(kind)+'.invalid',kind,'personal' if kind==1 else None,kind))
        db.execute("INSERT INTO profiles VALUES('Unbound','unbound-native',NULL,NULL,NULL,0,0,0)")
        db.execute("""INSERT INTO spaces SELECT 'retired','Default','Retired',color_hex,icon_name,
                    50,50,created_at,updated_at,1,revision FROM spaces LIMIT 1""")
        # v1 Pin intent with canonical SettingValue string fields stamped at 42.
        def edit(field,text):
            value=bytes([8,42,26,len(text)])+text
            return bytes([field])+len(value).to_bytes(4,'big')+value
        intent=bytes([1,2])+edit(1,b'Edited Pin')+edit(2,b'https://pin.invalid/')
        db.execute("UPDATE tab_rows SET content_stamp=42,content_intent=? WHERE row_kind=3",(intent,))
        assert not db.execute('PRAGMA foreign_key_check').fetchall()
    def project(case, expected, sql=None):
        target = work/(folder+case+'.sqlite')
        shutil.copyfile(source/'held'/(folder+'.template'),target)
        if sql:
            with closing(sqlite3.connect(target)) as db,db:
                db.executescript(sql)
        saved = target.read_bytes()
        assert subprocess.run([exe,target,core,sub,key]).returncode==expected
        if expected:
            assert target.read_bytes()==saved
        return target
    project('default-conflict',1,"UPDATE profile SET profileId='Wrong' WHERE profileId='Default'")
    project('missing',1,"DELETE FROM profile WHERE profileId='Profile 1'")
    project('conflict',1,"UPDATE profile SET guid='different' WHERE profileId='Profile 1'")
    project('duplicate',1,"INSERT INTO profile(profileId,guid) SELECT 'Other',guid FROM profile WHERE profileId='Profile 1'")
    for case,mutation in [
        ('pending-host',"""INSERT INTO host_effects VALUES(zeroblob(16),zeroblob(16),5,1,
                          CAST('retired' AS BLOB),0,0,0,NULL,NULL,2,x'01',0,1,NULL)"""),
        ('stale-url',"UPDATE tab_rows SET url='https://conflict.invalid/' WHERE row_kind=3"),
        ('hidden-content',"UPDATE spaces SET visibility=1 WHERE local_id='personal'"),
        ('unknown-state',"UPDATE spaces SET visibility=2 WHERE local_id='retired'"),
        ('live-rule',"UPDATE url_rules SET space_id='retired' WHERE target_kind=1"),
        ('unmatched-work',"UPDATE profiles SET display_name='New work' WHERE local_id='Unbound'"),
        ('intent-conflict',"UPDATE tab_rows SET title='Other' WHERE row_kind=3"),
        ('intent-clock',"UPDATE tab_rows SET content_stamp=41 WHERE row_kind=3"),
        ('intent-truncated',"UPDATE tab_rows SET content_intent=x'010101' WHERE row_kind=3"),
        ('intent-unknown',"UPDATE tab_rows SET content_intent=x'01010700000005082a1a0178' WHERE row_kind=3")]:
        isolated=work/(folder+case+'-core.sqlite')
        shutil.copyfile(core,isolated)
        with closing(sqlite3.connect(isolated)) as db,db:
            assert db.execute(mutation).rowcount
        original,core=core,isolated
        project(case,1)
        core=original
    # Only UUID hex case may differ for a renamed data-bearing profile.
    original=core
    core=work/(folder+'-owner.sqlite')
    shutil.copyfile(original,core)
    def owner(guid):
        with closing(sqlite3.connect(core)) as db, db:
            db.execute("UPDATE profiles SET guid=? WHERE local_id='Renamed'",(guid,))
    uuid='abcdefff-0000-4000-8000-000000000003'
    owner(uuid)
    change="UPDATE profile SET guid='%s' WHERE profileId='Profile 1'"
    mapped=project('uuid-case',0,change%uuid.upper())
    with closing(sqlite3.connect(mapped)) as db:
        assert db.execute("SELECT guid FROM profile WHERE profileId='Profile 1'").fetchone()==(uuid.upper(),)
        assert db.execute("SELECT profileId FROM tab WHERE type=1").fetchone()==('Profile 1',)
        assert db.execute("SELECT profileId FROM space WHERE spaceId='personal'").fetchone()==('Profile 1',)
    project('case-duplicate',1,change%uuid.upper()+";INSERT INTO profile(profileId,guid) VALUES('Other','%s')"%uuid)
    owner('opaque-id')
    project('opaque-case',1,change%'OPAQUE-ID')
    owner('z'+uuid[1:])
    project('invalid-uuid',1,change%('Z'+uuid[1:].upper()))
    core=original
    unmatched=project('cache',0,"INSERT INTO profile(profileId,guid,displayName) VALUES('Snapshot','cache-guid','Keep')")
    with closing(sqlite3.connect(unmatched)) as db:
        assert db.execute("SELECT displayName FROM profile WHERE guid='cache-guid'").fetchone()==('Keep',)
    out = project('valid',0,"INSERT INTO space SELECT 'retired','Default','Old',colorHex,iconName,50,createdDate,updatedDate,NULL FROM space LIMIT 1")
    with closing(sqlite3.connect(out)) as db:
        assert not db.execute("SELECT 1 FROM space WHERE spaceId='retired'").fetchone()
        assert not db.execute("SELECT 1 FROM profile WHERE profileId='Unbound'").fetchone()
        assert db.execute("SELECT title,url FROM tab WHERE type=1").fetchone()==('Edited Pin','https://pin.invalid/')
    print('PASS',folder,'cache preservation, deletion shell, canonical Pin edits UUID owner and thirteen refusal cases')
    with closing(sqlite3.connect(out)) as db:
        assert db.execute('SELECT spaceId FROM space_url_rule ORDER BY sortOrder').fetchall()==[
            ('default-space',),('personal',),('__phi_kiosk__',),('space.incognito',)]
        assert db.execute("SELECT profileId FROM tab WHERE type=1").fetchall()==[('Profile 1',)]
        assert db.execute("SELECT profileId FROM space WHERE spaceId='personal'").fetchone()==('Profile 1',)
        assert not db.execute("SELECT 1 FROM profile WHERE profileId='Renamed'").fetchone()
    images['user/Phi/users/'+folder+'/localDB/LocalStore.sqlite'] = out.read_bytes()
    with closing(sqlite3.connect(core)) as db,db:
        db.execute("UPDATE data_settings SET actual_pin_scope=2,desired_pin_scope=2")
        db.execute("UPDATE tab_rows SET pin_dormant=1 WHERE row_kind=3")
    project('invalid-dormant',1)
    with closing(sqlite3.connect(core)) as db,db:
        db.execute("INSERT INTO profiles VALUES('NoSpace','unique-fixture',NULL,NULL,NULL,0,0,0)")
        db.execute("UPDATE tab_rows SET pin_owner_id='NoSpace',profile_id='NoSpace' WHERE row_kind=3")
    extra = "INSERT INTO profile(profileId,guid) VALUES('Empty','unique-fixture')"
    dormant = project('dormant',0,extra)
    with closing(sqlite3.connect(dormant)) as db:
        assert db.execute('SELECT profileId,isPinnedTabDormant FROM tab WHERE type=1').fetchall()==[('Empty',1)]
    with closing(sqlite3.connect(core)) as db,db:
        db.execute("INSERT INTO tab_assets SELECT local_id,0,0,x'001122',NULL,NULL FROM tab_rows LIMIT 1")
    project('invalid-asset',1,extra)
    print('PASS',folder,'dormant owner, invalid dormancy and invalid asset refusal')
    print('PASS',folder,'renamed owner, four URL targets, missing/conflicting/duplicate refusal')
with zipfile.ZipFile(source/'held/legacy-offline.zip') as src,zipfile.ZipFile(work/'legacy-offline.zip','x',zipfile.ZIP_DEFLATED) as dst:
    for name in src.namelist():
        dst.writestr(name,images.get(name,src.read(name)))
