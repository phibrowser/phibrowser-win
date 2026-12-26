#!/usr/bin/env python3
"""Read-only authenticated replay witness for the fixed synthetic account.
Usage: verify_encrypted_service.py AUTH_DIR PRIVATE_IP PROBE_EXE NEW_OUTPUT
Only uses the synthetic issuer; refuses any other token subject/issuer.
"""
import base64,ipaddress,json,subprocess,sys,urllib.request,urllib.error
from pathlib import Path
root,address,probe,output=sys.argv[1:5]
expected=sys.argv[5:]
assert ipaddress.ip_address(address).is_private
out=Path(output);out.mkdir(exist_ok=False)
root=Path(root)
token=(root/'account.jwt').read_text()
claims=json.loads(base64.urlsafe_b64decode(token.split('.')[1]+'==='))
assert claims['iss']=='https://migration.invalid/' and claims['sub']=='synthetic|user'
origin='http://'+address+':8080/chromium-sync/phi/command/?client_id=qqj_9wO1CyKX9PbhNQj3JA'
def post(source,dest):
 req=urllib.request.Request(origin,data=source.read_bytes(),headers={'Authorization':'Bearer '+token,'Content-Type':'application/octet-stream'})
 with urllib.request.urlopen(req,timeout=10) as r:
  assert r.status==200
  body=r.read(16*1024*1024+1);assert len(body)<=16*1024*1024
  dest.write_bytes(body)
def run(*args):subprocess.run([probe,*map(str,args)],check=True)
run('request',out/'full-request.bin')
for name in ['first','replay']:
 post(out/'full-request.bin',out/(name+'.bin'))
 run('verify',out/name,out/(name+'.bin'),*expected)
first={p.name:p.read_bytes() for p in (out/'first').iterdir()}
second={p.name:p.read_bytes() for p in (out/'replay').iterdir()}
assert first==second, 'full replay changed identities, versions, plaintext or cursor'
post(out/'replay/next.bin',out/'delta.bin')
run('empty',out/'delta',out/'delta.bin')
print('PASS full replay identical; cursor delta empty; encrypted contents independently authenticated and decoded')
