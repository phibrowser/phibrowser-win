#!/usr/bin/env python3
"""Isolated older-browser witness only; preserves every fixture and backup."""
import base64,hashlib,ipaddress,json,subprocess,time,sys
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
host='jdxin@192.168.100.170';root=r'C:\phi-cu-older-rejoin-20261225b';owner='phi-older-browser-rejoin-20261225b'
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=240)
def upload(source,name):
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(source),host+':'+root.replace('\\','/')+'/'+name],check=True,timeout=300)
def stop():
 ps("Get-CimInstance Win32_Process |Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
tunnel=None;proxy=None
resume='--resume' in sys.argv
interrupt='--interrupt' in sys.argv
if interrupt and not resume:raise RuntimeError('interrupt must resume the verified synthetic fixture')
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 if not resume:
  ps("if(Test-Path '"+root+"'){throw 'preserve occupied fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
  for file,name in [(out/'older-browser-pinned-bundle.zip','bundle.zip'),(out/'older-browser-rejoin-fixture.zip','fixture.zip'),(out/'rollback-control-20261225.mjs','rollback-control-20261225.mjs'),(repo/'test/data_core/older_browser_rejoin.mjs','older_browser_rejoin.mjs'),(out/'enrolled-sync/account.jwt','account.jwt')]:upload(file,name)
  ps("Expand-Archive '"+root+"\\bundle.zip' '"+root+"\\app';Expand-Archive '"+root+"\\fixture.zip' '"+root+"\\user';Add-Type -AssemblyName System.Security;$plain=[Text.Encoding]::UTF8.GetBytes('{\"refreshToken\":\"\",\"reauthRequired\":true,\"user\":{\"sub\":\"synthetic|user\",\"name\":\"Synthetic rejoin\",\"email\":\"\",\"picture\":\"\"}}');[IO.File]::WriteAllBytes('"+root+"\\user\\PhiAuth.dat',[Security.Cryptography.ProtectedData]::Protect($plain,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser));$key=[byte[]](1..32);[IO.File]::WriteAllBytes('"+root+"\\user\\Phi\\users\\synthetic_user\\sync\\device_key.dat',[Security.Cryptography.ProtectedData]::Protect($key,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser));[IO.File]::WriteAllText('"+root+"\\user\\Local State','{\"password_manager\":{\"os_password_last_changed\":\"13600000000000000\",\"os_password_blank\":false},\"profile\":{\"info_cache\":{\"Default\":{\"name\":\"Main 主账号\",\"is_using_default_name\":false},\"Profile 1\":{\"name\":\"Personal\",\"is_using_default_name\":false}}}}');New-Item -ItemType Directory '"+root+"\\user\\Profile 1'|Out-Null;[IO.File]::WriteAllText('"+root+"\\user\\Profile 1\\Preferences','{\"profile\":{\"name\":\"Personal\"}}')")
 else:
  ps("if(!(Test-Path '"+root+"\\user\\ONLINE-REJOIN-NOT-AUTHORIZED')){throw 'missing synthetic hold'}")
  upload(repo/'test/data_core/older_browser_rejoin.mjs','older_browser_rejoin.mjs');upload(out/'enrolled-sync/account.jwt','account.jwt')
 if '--token-hook' in sys.argv:
  stop()
  source=out/'older-client-dev-build/phi_client.dll'
  upload(source,'phi_client-token-hook.dll')
  upload(out/'older-client-source-bfa1bebe/source-provenance.json','token-hook-provenance.json')
  digest=hashlib.sha256(source.read_bytes()).hexdigest()
  ps("if((Get-FileHash '"+root+"\\phi_client-token-hook.dll').Hash -ne '"+digest+"'){throw 'client digest'};if(Test-Path '"+root+"\\app\\phi_client.dll.before-token-hook'){throw 'prior hook patch retained; do not repeat'};Move-Item '"+root+"\\app\\phi_client.dll' '"+root+"\\app\\phi_client.dll.before-token-hook';Copy-Item '"+root+"\\phi_client-token-hook.dll' '"+root+"\\app\\phi_client.dll'")
 def launch(mode):
  port='9' if mode=='offline' else '18089'
  ps("$env:PHI_ACCESS_TOKEN=[IO.File]::ReadAllText('"+root+"\\account.jwt').Trim();$env:PHI_AUTH0_DOMAIN='migration.invalid';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_BASE_URL='http://127.0.0.1:"+port+"';$env:PHI_SYNC_URL='http://127.0.0.1:9';$env:PHI_APPCAST_URL='http://127.0.0.1:9';$p=Start-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking') -PassThru;$env:PHI_USER_DATA_DIR='"+root+"\\user';& node '"+root+"\\older_browser_rejoin.mjs' "+mode+";if($LASTEXITCODE -ne 0){throw 'older browser witness failed'}")
 if not resume:launch('offline');stop()
 ip=subprocess.check_output(['docker','inspect','-f','{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}','phi-migration-enrolled-service-1'],text=True).strip();assert ipaddress.ip_address(ip).is_private
 endpoint=ip+':8080'
 if interrupt:
  from interrupt_sync_proxy import InterruptedSync
  if (out/'older-browser-interrupted-transport.json').exists():raise RuntimeError('preserve prior interrupted witness')
  proxy=InterruptedSync(ip,(out/'enrolled-sync/account.jwt').read_text().strip(),stop)
  endpoint='127.0.0.1:'+str(proxy.start())
 tunnel=subprocess.Popen(ssh[:-1]+['-o','ExitOnForwardFailure=yes','-N','-R','127.0.0.1:18089:'+endpoint,host],stdout=subprocess.DEVNULL)
 time.sleep(2);assert tunnel.poll() is None
 if interrupt:
  try:launch('interrupt')
  except subprocess.CalledProcessError:
   if not proxy.crashed.wait(15):raise
  else:raise RuntimeError('expected browser disconnect after accepted commit')
  assert proxy.accepted.is_set() and proxy.error is None
  assert sum(r['kind']==1 for r in proxy.records)==1
  before=len(proxy.records)
  launch('recover');stop()
  assert proxy.error is None and not any(r['kind']==1 for r in proxy.records[before:]), 'recovery repeated a commit'
  ps("Write-Output 'PASS older browser interrupted after service HTTP 200 before response delivery; same-root authenticated recovery without repeated commit'")
 else:
  launch('online');stop();launch('restart');stop()
  ps("Write-Output 'PASS older browser: active edit visible, authenticated replay, UI edit, restart rejoin; synthetic profile retained'")
finally:
 try:
  stop()
  ps("if(Test-Path '"+root+"\\account.jwt'){Remove-Item '"+root+"\\account.jwt'}")
 finally:
  try:
   if tunnel is not None:tunnel.terminate();tunnel.wait(timeout=15)
   if proxy is not None:
    proxy.close()
    with (out/'older-browser-interrupted-transport.json').open('x') as f:
     json.dump({'accepted_before_crash':proxy.accepted.is_set(),'crashed':proxy.crashed.is_set(),'error':proxy.error,'requests':proxy.records,'cutover_enabled':False},f,indent=2)
  finally:
   ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt")
