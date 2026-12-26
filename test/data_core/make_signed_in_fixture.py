#!/usr/bin/env python3
"""Synthetic enrolled Windows v13 account. No real credentials or service calls."""
import argparse, json, sqlite3, zipfile, re
from pathlib import Path
p=argparse.ArgumentParser(); p.add_argument('--core',type=Path,required=True); p.add_argument('--out',type=Path,required=True); p.add_argument('--matching-device-key',action='store_true'); p.add_argument('--legacy-store-source',type=Path,default=Path(__file__).resolve().parents[2]/'phi-client-core/core/client/phi_local_store.cc')
a=p.parse_args(); a.out.mkdir(parents=True,exist_ok=False)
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
with zipfile.ZipFile(str(a.out)+'.zip','x',compression=zipfile.ZIP_DEFLATED) as z:
    for path in sorted(a.out.rglob('*')):
        if path.is_file(): z.write(path,path.relative_to(a.out))
print(str(a.out)+'.zip')
