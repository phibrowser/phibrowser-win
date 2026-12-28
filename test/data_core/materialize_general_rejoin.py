"""Synthetic closed-copy rollback. Output remains held, never a live installer."""
import hashlib,json,os,shutil,sqlite3,sys,zipfile,base64,re
from pathlib import Path,PurePosixPath
if not __debug__:
 raise RuntimeError('synthetic rollback safety checks require Python assertions')
from export_rejoin_checkpoint import export,sync_directory
from reverse_local_rows import project
from rejoin_settings import check_settings_keys

SUBJECTS = {'synthetic_user':'synthetic|user', 'synthetic_second':'synthetic|second'}

def verify_archive_source(archive,source,*,folder='synthetic_user'):
 assert folder in SUBJECTS
 # The closed native tree and the independently verified core databases must
 # be the same incarnation and checkpoint, including uncheckpointed WALs.
 prefix=f'user/Phi/users/{folder}/dataCore/'
 with zipfile.ZipFile(archive) as z:
  entries={}
  for info in z.infolist():
   name=info.filename.replace('\\','/')
   is_directory=name.endswith('/')
   parts=(name[:-1] if is_directory else name).split('/')
   assert parts[0]=='user' and all(parts), 'invalid archive path'
   for part in parts:
    assert part not in ('.','..') and part[-1] not in ' .', 'ambiguous Windows path'
    assert not any(ord(c)<32 or c in '<>:"|?*' for c in part), 'invalid Windows path'
    assert not re.fullmatch(r'(?:CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|COM[1-9¹²³]|LPT[1-9¹²³])(?:\..*)?',part,re.IGNORECASE), 'reserved Windows path'
   assert (info.external_attr>>16)&0o170000!=0o120000, 'archive symlink'
   key='/'.join(parts).casefold()
   # A stale rollback journal can be replayed over the replacement DB.
   if key.endswith('.sqlite-journal'):
    raise ValueError('unresolved SQLite journal in native archive')
   assert key not in entries, 'ambiguous archive path'
   entries[key]=(info,is_directory)
  for key in entries:
   pieces=key.split('/')
   for end in range(1,len(pieces)):
    parent=entries.get('/'.join(pieces[:end]))
    assert parent is None or parent[1], 'file used as archive directory'
  for name in ('data.sqlite','control.sqlite','data.sqlite-wal','control.sqlite-wal'):
   entry=entries.get((prefix+name).casefold());info=entry[0] if entry else None;local=source/name
   if name.endswith('.sqlite'):assert info is not None and local.is_file(), 'required database missing: '+name
   assert (info is not None)==local.is_file(), 'archive/checkpoint file set differs: '+name
   if info is None:continue
   assert not entry[1], 'database archive entry is a directory'
   assert not local.is_symlink(), 'checkpoint symlink'
   with z.open(info) as archived,local.open('rb') as supplied:
    assert hashlib.file_digest(archived,'sha256').digest()==hashlib.file_digest(supplied,'sha256').digest(), 'archive/checkpoint bytes differ: '+name

def materialize(archive,source,template,out,expected_archive_sha256=None, *, sparse_reader=False, folder='synthetic_user', verifier=None):
 expected_account=SUBJECTS[folder]
 archive,source,template,out=map(Path,(archive,source,template,out))
 assert not out.exists() and not out.with_suffix('.zip').exists()
 digest=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
 before=digest(archive);expected_archive_sha256=expected_archive_sha256 or '19837b971bc1a2cdd92d73c5d824fed00a763abadec019b9d1d6fa840bc83393'
 assert len(expected_archive_sha256)==64 and before==expected_archive_sha256, 'explicit closed native archive digest required'
 verify_archive_source(archive,source,folder=folder)
 out.mkdir();(out/'ONLINE-REJOIN-NOT-AUTHORIZED').write_text('Synthetic isolated rejoin witness; production rollback remains held.\n')
 with (out/'ONLINE-REJOIN-NOT-AUTHORIZED').open('rb') as f:os.fsync(f.fileno())
 sync_directory(out);sync_directory(out.parent)
 # Use the same external reservation the new Windows startup checks, before
 # any native payload can appear. The old executable still requires the
 # isolated runner's exclusive writer fence; it does not understand this hold.
 hold=out/'user.data-core-rejoin';hold.mkdir()
 with (hold/'hold.json').open('x') as f:
  json.dump({'native_archive_sha256':before,'production_rejoin_allowed':False},f);f.flush();os.fsync(f.fileno())
 sync_directory(hold);sync_directory(out)
 checkpoint=out/'checkpoint';export(source,checkpoint,verifier,expected_account=expected_account)
 missing = check_settings_keys(checkpoint, sparse_reader=sparse_reader)
 rows=project(source/'data.sqlite',template,out/'local-projection',expected_account=expected_account);shutil.copyfile(out/'local-projection/LocalStore.sqlite',checkpoint/'LocalStore.sqlite')
 with zipfile.ZipFile(archive) as z:
  names=set()
  for i in z.infolist():
   p=PurePosixPath(i.filename.replace('\\','/'));assert p.parts[0]=='user' and '..' not in p.parts and not p.is_absolute()
   assert str(p).lower() not in names;names.add(str(p).lower());assert (i.external_attr>>16)&0o170000!=0o120000
   target=out.joinpath(*p.parts)
   if i.filename.replace("\\","/").endswith("/"):target.mkdir(parents=True,exist_ok=True)
   else:
    target.parent.mkdir(parents=True,exist_ok=True)
    with target.open('xb') as f:f.write(z.read(i))
 user=out/'user';account=user/'Phi/users'/folder;sync=account/'sync'
 shutil.copyfile(out/'ONLINE-REJOIN-NOT-AUTHORIZED',user/'ONLINE-REJOIN-NOT-AUTHORIZED')
 def read(p):return json.loads(p.read_text())
 def replace(p,v):
  if p.exists():shutil.copyfile(p,p.with_name(p.name+'.before-general-rejoin'))
  p.parent.mkdir(parents=True,exist_ok=True)
  with p.open('w') as f:json.dump(v,f,ensure_ascii=False,indent=2)
 db=account/'localDB/LocalStore.sqlite'
 for suffix in ('','-wal','-shm'):
  p=Path(str(db)+suffix)
  if p.exists():p.rename(p.with_name(p.name+'.before-general-rejoin'))
 shutil.copyfile(checkpoint/'LocalStore.sqlite',db)
 local=read(checkpoint/'local.json');keys=read(sync/'key_state.json')
 keys['sync.profileGlobalUuids']=local['profiles'];keys['sync.spaceGlobalUuids']={k:v for k,v in local['spaces'].items() if k!='default-space'};replace(sync/'key_state.json',keys)
 for n in ['marker.json','spaces.json','bookmarks-cursors.json','pins-cursors.json','urlrules-cursors.json']:replace(sync/n,read(checkpoint/n))
 state=read(checkpoint/'state.json')
 if missing:
  state['phi.sync.sparseRollbackV1']='1'
  (checkpoint/'projected-state.json').write_text(json.dumps(state))
 replace(user/'Phi/syncstate'/(folder+'.json'),state)
 prefs=read(user/'PhiPreferences.json');sidecars=read(user/'PhiSyncSidecars.json');defaults=read(account/'defaults/account_defaults.json')
 for r in read(checkpoint/'settings-local.json'):
  assert r['value_kind'] in (1,2,3) and r['pending_intent'] is None and r['held_remote'] is None
  value={1:r['bool_value'],2:r['integer_value'],3:r['text_value']}[r['value_kind']]
  if r['value_kind']==1:value=bool(value)
  key=r['key'];signature=bytes.fromhex(r['stamped_signature'])
  if key=='PhiDefaultSpaceUuid':
   assert value in local['spaces'].values();defaults['defaultSpaceId']=next(k for k,v in local['spaces'].items() if v==value);sidecars[key+'.mirror']=value
  else:prefs[key]=value
  sidecars[key+'.phiSyncTs']=str(r['stamp']);sidecars[key+'.phiSyncVal']=base64.b64encode(signature).decode()
  for suffix in ('.phiSyncHeld','.phiSyncHeldLocal'):sidecars.pop(key+suffix,None)
  if key=='PhiCurrentThemeId' and value=='default':
   prefs[key]='pure';sidecars[key+'.phiSyncHeld']='default';sidecars[key+'.phiSyncHeldLocal']='pure'
 appearance=read(checkpoint/'space-preferences.json')
 defaults['spaceThemeIds']={k:v['theme'] for k,v in appearance.items() if 'theme' in v}
 defaults['spaceOverlayOpacities']={k:{name:v['opacity.'+name] for name in ('light','dark') if 'opacity.'+name in v} for k,v in appearance.items() if any('opacity.'+name in v for name in ('light','dark'))}
 # Local presentation keys need independent mappings before any broader input
 # can pass. Export already refuses unknown space_preferences keys.
 defaults['loginPhase']=6;replace(account/'defaults/account_defaults.json',defaults)
 replace(user/'PhiPreferences.json',prefs);replace(user/'PhiSyncSidecars.json',sidecars)
 # Native UI expectations come from this exact closed tree and checkpoint,
 # not fixed fixture counts or names. Independent legacy projection runs first.
 native=read(user/'Local State')['profile']['info_cache']
 expected_profiles={pid:native[pid]['name'] for pid in local['profiles']}
 query='?mode=ro' if (source/'data.sqlite-wal').exists() else '?mode=ro&immutable=1'
 with sqlite3.connect((source/'data.sqlite').resolve().as_uri()+query,uri=True) as db:
  db.row_factory=sqlite3.Row
  bookmarks=[dict(r) for r in db.execute("select local_id as guid,case when space_ref_kind=0 then 'default-space' else space_id end as space,title,url from tab_rows where source_type=2")]
  pins=[dict(r) for r in db.execute("select local_id as guid,profile_id as profile,case when space_ref_kind=0 then 'default-space' else space_id end as space,title,url from tab_rows where source_type=1 and pin_dormant=0")]
  rules=[dict(r) for r in db.execute("select local_id as id,case target_kind when 0 then 'default-space' when 1 then space_id when 2 then '__phi_kiosk__' when 3 then 'space.incognito' end as spaceId,host,path_prefix as pathPrefix,ask from url_rules where deleted_at is null")]
  pin_scope=db.execute('select actual_pin_scope from data_settings').fetchone()[0]
 edit_space='work' if folder=='synthetic_user' else next(k for k in local['spaces'] if k!='default-space')
 assert edit_space in local['spaces']
 witness={'profiles':expected_profiles,'spaces':local['rows'],'bookmarks':bookmarks,'pins':pins,'pin_scope':pin_scope,'rules':rules,'edit_space':edit_space,'edit_name':'Rollback verified edit '+before[:12]}
 assert all(r['name']!=witness['edit_name'] for r in witness['spaces'])
 replace(user/'rollback-browser-witness.json',witness)
 assert before==digest(archive)
 verify_archive_source(archive,source,folder=folder)
 manifest={'production_rejoin_allowed':False,'native_archive_sha256':before,'rows':rows,'checkpoint':read(checkpoint/'checkpoint-manifest.json')}
 with (out/'materialization-manifest.pending').open('x') as f:json.dump(manifest,f,indent=2);f.flush();os.fsync(f.fileno())
 for p in out.rglob('*'):
  if p.is_file():
   with p.open('rb') as f:os.fsync(f.fileno())
 for p in sorted((p for p in out.rglob('*') if p.is_dir()),key=lambda p:len(p.parts),reverse=True):sync_directory(p)
 os.rename(out/'materialization-manifest.pending',out/'materialization-manifest.json');sync_directory(out)
 with zipfile.ZipFile(out.with_suffix('.zip'),'x',zipfile.ZIP_DEFLATED) as z:
  for p in out.rglob('*'):
   if p.is_file():z.write(p,p.relative_to(out))
 print('PASS held full-native synthetic rollback materialization:',rows['counts'])
if __name__=='__main__':materialize(*sys.argv[1:])
