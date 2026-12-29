#!/usr/bin/env python3
"""Test-only identity handoff witness, NOT an online rollback implementation.
Read a disposable copy of the sealed successful synthetic core DB and produce
another fixture from the original legacy ZIP with current identity mappings.
Never changes either backup; does not release any rollback hold or copy cursors.
"""
import json,sqlite3,sys,zipfile
from pathlib import Path
source,database,output=map(Path,sys.argv[1:])
assert not output.exists()
db=sqlite3.connect('file:'+str(database.resolve())+'?mode=ro',uri=True)
profiles={local:identity.decode() for local,identity in db.execute('select local_id,global_uuid from profile_mappings')}
spaces={local:identity.decode() for kind,local,identity in db.execute('select local_ref_kind,local_ref_id,global_uuid from space_mappings') if kind==1}
assert set(profiles)=={'Default','Profile 1'} and set(spaces)=={'work','personal'}
assert profiles['Default']=='11111111-1111-4111-8111-111111111111'
with zipfile.ZipFile(source) as src,zipfile.ZipFile(output,'x',compression=zipfile.ZIP_DEFLATED) as dst:
 for name in src.namelist():
  data=src.read(name)
  if name=='Phi/users/synthetic_user/sync/key_state.json':
   state=json.loads(data);state['sync.profileGlobalUuids']=profiles;state['sync.spaceGlobalUuids']=spaces
   data=json.dumps(state,ensure_ascii=False).encode()
  dst.writestr(name,data)
print('Created synthetic identity-preserving replay fixture; old backup unchanged, no sync permission granted')
