#!/usr/bin/env python3
"""A bounded synthetic core -> older-browser fixture, NOT a rollback installer.
All original files remain untouched. Only the reviewed two-profile/three-Space,
two bookmark-root fixture is supported; arbitrary rows/held work are not handed
off. The complete core evidence and production online-rejoin hold are retained.
"""
from pathlib import Path
import base64,hashlib,json,os,shutil,sqlite3,struct,sys,zipfile
from export_rejoin_checkpoint import export
source,legacy,out=map(Path,sys.argv[1:])
assert not out.exists() and not out.with_suffix('.zip').exists()
checkpoint=out.with_name(out.name+'-checkpoint');export(source,checkpoint)
manifest=json.loads((checkpoint/'checkpoint-manifest.json').read_text())
def read(path):return json.loads(path.read_text())
def write(path,value):path.parent.mkdir(parents=True,exist_ok=True);path.write_text(json.dumps(value,ensure_ascii=False,indent=2))
def db(path):
 c=sqlite3.connect(path.resolve().as_uri()+'?mode=ro',uri=True);c.row_factory=sqlite3.Row;return c
core=db(source/'data.sqlite');old=db(legacy/'Phi/users/synthetic_user/localDB/LocalStore.sqlite')
assert {r['local_id'] for r in core.execute('select * from profiles')}=={r['profileId'] for r in old.execute('select * from profile')}
assert core.execute('select count(*) from tab_rows').fetchone()[0]==old.execute('select count(*) from tab').fetchone()[0]==2
# This witness retains unchanged bookmark roots. Never silently omit active
# bookmarks, Pins, rules, deletions or new profile directories it cannot map.
columns={'local_id':'guid','source_type':'type','title':'title','url':'url','profile_id':'profileId','space_id':'spaceId','parent_id':'parentGuid','icon':'icon','local_index':'idx'}
for row in core.execute('select * from tab_rows'):
 before=old.execute('select * from tab where guid=?',(row['local_id'],)).fetchone()
 assert before and row['row_kind']==2 and row['sync_uuid'] is None and row['content_intent'] is None
 for k,v in columns.items():assert row[k]==before[v],(k,row['local_id'])
assert core.execute('select count(*) from url_rules').fetchone()[0]==0
old.close()
shutil.copytree(legacy,out)
(out/'ONLINE-REJOIN-NOT-AUTHORIZED').write_text('Synthetic browser witness only. Production rollback, held remote data and full mapping remain unverified.\n')
local=read(checkpoint/'local.json');account=out/'Phi/users/synthetic_user'
def date(value):
 assert len(value)==10 and value[:2]==b'\x01\x01';return struct.unpack('>q',value[2:])[0]
with sqlite3.connect(account/'localDB/LocalStore.sqlite') as target:
 for row in core.execute('select * from spaces'):
  assert row['visibility']==0
  result=target.execute('update space set name=?,profileId=?,colorHex=?,iconName=?,sortOrder=?,createdDate=?,updatedDate=? where spaceId=?',
   (row['name'],row['profile_id'],row['color_hex'],row['icon_name'],row['sort_order'],date(row['created_at']),date(row['updated_at']),row['local_id']))
  assert result.rowcount==1
 assert target.execute('pragma integrity_check').fetchone()[0]=='ok'
keys=read(account/'sync/key_state.json');keys['sync.profileGlobalUuids']=local['profiles'];keys['sync.spaceGlobalUuids']={k:v for k,v in local['spaces'].items() if k!='default-space'}
write(account/'sync/key_state.json',keys)
for file in ['marker.json','spaces.json']:shutil.copyfile(checkpoint/file,account/'sync'/file)
shutil.copyfile(checkpoint/'state.json',out/'Phi/syncstate/synthetic_user.json')
defaults=read(account/'defaults/account_defaults.json')
default=core.execute('select default_space_uuid from data_settings').fetchone()[0].decode()
defaults['defaultSpaceId']=next(k for k,v in local['spaces'].items() if v==default)
defaults['loginPhase']=6
write(account/'defaults/account_defaults.json',defaults)
prefs=read(out/'PhiPreferences.json');sidecars=read(out/'PhiSyncSidecars.json')
expected={'PhiCurrentThemeId','PhiDefaultSpaceUuid','PhiPinnedTabScope','PhiSelectionTintEnabled','PhiUserAppearanceChoice','alwaysShowBookmarkBar','alwaysShowURLPath','autoPictureInPictureMode','layoutMode','newTabsAtTop','openNewTabPageOnCmdT','showBookmarkBarOnNewTabPage','suppressCloseIncognitoSpaceWarning'}
values=list(core.execute('select * from setting_values'));assert {r['key'] for r in values}==expected
for r in values:
 assert r['value_kind'] in [1,2,3] and r['pending_intent'] is None and r['held_remote'] is None
 value={1:r['bool_value'],2:r['integer_value'],3:r['text_value']}[r['value_kind']]
 if r['value_kind']==1:value=bool(value)
 if r['key']=='PhiDefaultSpaceUuid':sidecars['PhiDefaultSpaceUuid.mirror']=value
 else:prefs[r['key']]=value
 sidecars[r['key']+'.phiSyncTs']=str(r['stamp'])
 sidecars[r['key']+'.phiSyncVal']=base64.b64encode(r['stamped_signature']).decode()
 if r['key']=='PhiCurrentThemeId' and value=='default':
  prefs[r['key']]='pure';sidecars[r['key']+'.phiSyncHeld']='default';sidecars[r['key']+'.phiSyncHeldLocal']='pure'
for name in ['PhiCDPAgentAccessEnabled','PhiAgentUserSpaceOperationsEnabled','testRig','PhiDeveloperModeEnabled','skipOnboarding']:prefs[name]=True
prefs['appLanguagePreference']='en';prefs['analyticsEnabled']=False
write(out/'PhiPreferences.json',prefs);write(out/'PhiSyncSidecars.json',sidecars)
core.close()
write(out/'synthetic-rejoin-manifest.json',{'production_rejoin_allowed':False,'checkpoint':manifest,'rows':{'spaces':3,'profiles':2,'unchanged_bookmark_roots':2},'active_edit':'Interrupted account edit'})
for p in out.rglob('*'):
 if p.is_file():
  with p.open('rb') as f:os.fsync(f.fileno())
with zipfile.ZipFile(out.with_suffix('.zip'),'x',zipfile.ZIP_DEFLATED) as archive:
 for p in out.rglob('*'):
  if p.is_file():archive.write(p,p.relative_to(out))
print('Prepared held synthetic older-browser tree with active-core Space edit, settings, mappings and clock; originals untouched')
