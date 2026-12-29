"""Full v9 native copy -> old browser; isolated authenticated replay + crash.
Never releases a shipping hold; stores stay synthetic under a machine lock.
"""
import base64,hashlib,ipaddress,json,subprocess,sys,time
from pathlib import Path
from interrupt_sync_proxy import InterruptedSync
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root=sys.argv[1];assert root.startswith('C:\\phi-cu-general-rejoin-') and all(c.isalnum() or c in ':\\-_' for c in root)
fixture=Path(sys.argv[2]).resolve() if len(sys.argv)>2 else out/'general-rejoin-v9-native-v2.zip'
assert fixture.parent==out.resolve() and fixture.is_file()
name=root.split('\\')[-1];host='jdxin@192.168.100.170';owner='general-rejoin-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=240)
def upload(source,name):
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(source),host+':'+root.replace('\\','/')+'/'+name],check=True,timeout=300)
 ps("if((Get-FileHash '"+root+"\\"+name+"').Hash -ne '"+hashlib.sha256(source.read_bytes()).hexdigest()+"'){throw 'input digest'}")
def stop():ps("Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
tunnel=proxy=None
record=out/(name+'-transport.json');assert not record.exists()
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like 'C:\\phi-cu-*\\app\\*'}){throw 'another synthetic sync writer is active'};if(Test-Path '"+root+"'){throw 'preserve occupied fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 for source,n in [(out/'older-browser-pinned-bundle.zip','bundle.zip'),(fixture,'fixture.zip'),(out/'general-rejoin-projection/general_rejoin_projection_test.exe','verify.exe'),(out/'composite-space-ui/composite_space_ui_test.exe','composite-test.exe'),(out/'older-client-dev-build/phi_client.dll','old-client-token-hook.dll'),(out/'older-client-source-bfa1bebe/source-provenance.json','token-hook-provenance.json'),(out/'rollback-control-20261225.mjs','rollback-control-20261225.mjs'),(repo/'test/data_core/general_older_rejoin.mjs','general_older_rejoin.mjs'),(out/'enrolled-sync/account.jwt','account.jwt')]:upload(source,n)
 ps("Expand-Archive '"+root+"\\bundle.zip' '"+root+"\\app';Expand-Archive '"+root+"\\fixture.zip' '"+root+"';Move-Item '"+root+"\\app\\phi_client.dll' '"+root+"\\app\\phi_client.dll.before-token-hook';Copy-Item '"+root+"\\old-client-token-hook.dll' '"+root+"\\app\\phi_client.dll'; & '"+root+"\\composite-test.exe';if($LASTEXITCODE -ne 0){throw 'composite unit test'};if((Get-FileHash '"+root+"\\checkpoint\\LocalStore.sqlite').Hash -ne (Get-FileHash '"+root+"\\user\\Phi\\users\\synthetic_user\\localDB\\LocalStore.sqlite').Hash){throw 'projection differs from browser data'}; & '"+root+"\\verify.exe' '"+root+"\\checkpoint';if($LASTEXITCODE -ne 0){throw 'independent projection verifier'}")
 def launch(mode):
  port='9' if mode=='offline' else '18089'
  ps("$env:PHI_ACCESS_TOKEN="+("''" if mode=='offline' else "[IO.File]::ReadAllText('"+root+"\\account.jwt').Trim()")+";$env:PHI_AUTH0_DOMAIN='migration.invalid';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_BASE_URL='http://127.0.0.1:"+port+"';$env:PHI_SYNC_URL='http://127.0.0.1:9';$env:PHI_APPCAST_URL='http://127.0.0.1:9';Start-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking','--disable-component-update');$env:PHI_USER_DATA_DIR='"+root+"\\user';& node '"+root+"\\general_older_rejoin.mjs' "+mode+";if($LASTEXITCODE -ne 0){throw 'native older rejoin witness failed'}")
 launch('offline');stop()
 # Retain the converted marker and force a full isolated replay, exercising
 # the old engine's handling of all encrypted entities and retained cursors.
 ps("$p='"+root+"\\user\\Phi\\users\\synthetic_user\\sync\\marker.json';Copy-Item $p ($p+'.before-replay');$m=Get-Content $p -Raw|ConvertFrom-Json;$m.PSObject.Properties.Remove('marker');[IO.File]::WriteAllText($p,($m|ConvertTo-Json))")
 ip=subprocess.check_output(['docker','inspect','-f','{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}','phi-migration-enrolled-service-1'],text=True).strip();assert ipaddress.ip_address(ip).is_private
 proxy=InterruptedSync(ip,(out/'enrolled-sync/account.jwt').read_text().strip(),stop);proxy.armed=False
 port=proxy.start();tunnel=subprocess.Popen(ssh[:-1]+['-o','ExitOnForwardFailure=yes','-N','-R','127.0.0.1:18089:127.0.0.1:'+str(port),host],stdout=subprocess.DEVNULL)
 time.sleep(2);assert tunnel.poll() is None
 launch('online');stop();assert proxy.error is None and any(r['kind']==2 and r['status']==200 for r in proxy.records)
 assert not any(r['kind']==1 for r in proxy.records), 'rollback/replay unexpectedly published a mutation'
 print('PASS full encrypted replay without any commit')
 proxy.armed=True
 try:launch('interrupt')
 except subprocess.CalledProcessError:
  assert proxy.crashed.wait(15) and proxy.accepted.is_set() and proxy.error is None
 else:raise RuntimeError('expected dropped accepted response')
 before=len(proxy.records);assert sum(r['kind']==1 for r in proxy.records)==1
 launch('recover');stop();launch('restart');stop()
 assert not any(r['kind']==1 for r in proxy.records[before:]), 'recovery repeated a commit'
 print('PASS full native rollback: active-core edits, encrypted full replay, accepted edit interrupted before delivery, recovery and restart with no duplicate commit')
finally:
 try:
  stop();ps("if(Test-Path '"+root+"\\account.jwt'){Remove-Item '"+root+"\\account.jwt'}")
 finally:
  try:
   if tunnel is not None:tunnel.terminate();tunnel.wait(timeout=15)
   if proxy is not None:
    proxy.close()
    with record.open('x') as f:json.dump({'accepted_before_crash':proxy.accepted.is_set(),'crashed':proxy.crashed.is_set(),'error':proxy.error,'requests':proxy.records,'cutover_enabled':False},f,indent=2)
  finally:ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt;Write-Output 'all fixtures and backups retained; lock released'")
