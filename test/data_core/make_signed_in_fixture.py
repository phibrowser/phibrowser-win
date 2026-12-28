#!/usr/bin/env python3
"""Synthetic enrolled Windows v13 account. No real credentials or service calls."""
import argparse, json, sqlite3, zipfile, re
from pathlib import Path
p=argparse.ArgumentParser(); p.add_argument('--core',type=Path,required=True); p.add_argument('--out',type=Path,required=True); p.add_argument('--matching-device-key',action='store_true'); p.add_argument('--legacy-store-source',type=Path,default=Path(__file__).resolve().parents[2]/'phi-client-core/core/client/phi_local_store.cc')
p.add_argument('--two-accounts',action='store_true',
               help='emit a live/ tree for browser_host_test remount')
p.add_argument('--interactive', action='store_true',
               help='emit two completed synthetic accounts and a separate legacy guest overlay')
a=p.parse_args()
if a.interactive:
    a.two_accounts=True
a.out.mkdir(parents=True,exist_ok=False)
u=a.out/'Phi/users/synthetic_user'; (u/'localDB').mkdir(parents=True); (u/'sync').mkdir()
f=json.loads((a.core/'compatibility/store/windows-v13.json').read_text())[4]['snapshot']
def quote(s): return '"'+s.replace('"','""')+'"'
def value(v):
    if v is None: return None
    k,x=next(iter(v.items()))
    return {'integer':int,'real':float,'text':str,'blob':bytes.fromhex}[k](x)
with sqlite3.connect(u/'localDB/LocalStore.sqlite') as db:
    schema=re.search(r'constexpr char kSchema\[\] = R"sql\((.*?)\)sql";',a.legacy_store_source.read_text(),re.S)
    assert schema, 'review changed legacy schema before generating fixtures'
    db.executescript(schema.group(1)); db.execute('PRAGMA user_version=13')
    for name,t in f['tables'].items():
        db.executemany('INSERT INTO '+quote(name)+'('+','.join(map(quote,t['columns']))+') VALUES ('+','.join('?' for _ in t['columns'])+')', [[value(v) for v in row] for row in t['rows']])
def write(path,data):
    path.parent.mkdir(parents=True,exist_ok=True); path.write_text(json.dumps(data),encoding='utf-8')
write(u/'sync/key_state.json',{'sync.pairingEnrollment':{'version':1,'deviceKeyID':('qqj_9wO1CyKX9PbhNQj3JA' if a.matching_device_key else 'AAAAAAAAAAAAAAAAAAAAAA'),'paired':True,'recoveryConfirmationRequired':False},'sync.profileGlobalUuids':{'Default':'11111111-1111-4111-8111-111111111111'},'sync.spaceGlobalUuids':{}})
write(a.out/'Phi/syncstate/synthetic_user.json',{'phi.sync.hlcMax':'42','phi.sync.hasAdopted':'1'})
write(a.out/'PhiPreferences.json',{'alwaysShowURLPath':True,'layoutMode':'comfortable','restoreLastSession':True})
write(a.out/'PhiSyncSidecars.json',{'alwaysShowURLPath.phiSyncTs':'50','alwaysShowURLPath.phiSyncVal':'EAE='})
write(u/'defaults/account_defaults.json',{'defaultSpaceId':'work','spaceThemeIds':{'work':'pure'},'spaceOverlayOpacities':{'work':{'light':0.25,'dark':0.75}},'winSpaceSaturations':{'work':73}})
if a.interactive:
    # The real Chromium inventory must contain both native profile IDs
    # before sync observes them. A database row alone cannot create one.
    profiles={'Default':'Main 主账号', 'Profile 1':'Personal'}
    write(a.out/'Local State',{'profile':{'info_cache':{
        key:{'name':name,'is_using_default_name':False} for key,name in profiles.items()}}})
    write(a.out/'Profile 1/Preferences',{'profile':{'name':profiles['Profile 1']}})
with zipfile.ZipFile(str(a.out)+'.zip' ,'x',compression=zipfile.ZIP_DEFLATED) as z:
    for path in sorted(a.out.rglob('*')):
        if not path.is_file():
            continue
        name = path.relative_to(a.out).as_posix()
        if a.two_accounts:
            name = 'live/' + name
            if a.interactive and name.endswith('/defaults/account_defaults.json'):
                for account, marker in [('synthetic_user','A'), ('synthetic_second','B')]:
                    data=dict(json.loads(path.read_text()), loginPhase=6, witness=marker)
                    z.writestr(name.replace('synthetic_user',account),json.dumps(data))
                continue
            if 'synthetic_user' in name:
                z.write(path, name.replace('synthetic_user', 'synthetic_second'))
        z.write(path, name)
print(str(a.out)+'.zip')

if a.interactive:
    # Install this overlay only after both signed-in accounts are staged.
    with sqlite3.connect(':memory:') as db:
        db.deserialize((u/'localDB/LocalStore.sqlite').read_bytes())
        db.executescript('''
            CREATE TEMP TABLE added AS SELECT * FROM tab WHERE spaceId='work' AND type=3;
            UPDATE added SET parentGuid=guid,guid='00000000-0000-4000-8000-000000000009',
                type=2,title='Guest bookmark',url='https://guest.invalid/';
            INSERT INTO tab SELECT * FROM added;
        ''')
        assert db.execute('SELECT count(*) FROM added').fetchone()==(1,)
        prefs=dict(json.loads((a.out/'PhiPreferences.json').read_text()),guestModeEnabled=True)
        overlay=str(a.out)+'-guest.zip'
        with zipfile.ZipFile(overlay,'x',compression=zipfile.ZIP_DEFLATED) as z:
            z.writestr('live/Phi/users/default-account-id/localDB/LocalStore.sqlite',db.serialize())
            z.writestr('live/PhiPreferences.json',json.dumps(prefs))
        print(overlay)
