#!/usr/bin/env python3
"""Isolated production-coordinator witness; preserves every fixture and backup."""
import base64,hashlib,ipaddress,json,subprocess,time,sys
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
host='jdxin@192.168.100.170';root='';owner=''
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=480)
def upload(source,name):
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(source),host+':'+root.replace('\\','/')+'/'+name],check=True,timeout=300)
def stop():
 ps("Get-CimInstance Win32_Process |Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
tunnel=None
root=sys.argv[2];bundle=Path(sys.argv[1])
script=Path(sys.argv[3]) if len(sys.argv)>3 else repo/'test/data_core/core_browser_integration.mjs'
auth=Path(sys.argv[4]) if len(sys.argv)>4 else out/'enrolled-sync'
service=sys.argv[5] if len(sys.argv)>5 else 'phi-migration-enrolled-service-1'
assert auth.resolve().parent==out.resolve() and service.startswith('phi-') and all(c.isalnum() or c=='-' for c in service)
assert script.resolve().parent==repo/'test/data_core'
assert root.startswith('C:\\phi-cu-core-integration-') and all(c.isalnum() or c in ':\\-_' for c in root)
owner='phi-core-integration-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like 'C:\\phi-cu-*\\app\\*'}){throw 'another synthetic writer active'};if(Test-Path '"+root+"'){throw 'preserve prior fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 files=[(bundle,'bundle.zip'),(out/'core-browser-synthetic-fixture-ready.zip','fixture.zip'),(out/'rollback-control-20261225.mjs','rollback-control-20261225.mjs'),(script,'core_browser_integration.mjs'),(auth/'account.jwt','account.jwt')]
 if script.name=='core_browser_composite.mjs':files.extend([(out/'composite-space-ui/composite_space_ui_test.exe','composite-test.exe'),(out/'rollback-startup-hold/migration-test.exe','migration-test.exe')])
 if script.name=='core_browser_composite.mjs':files.append((out/'tab-reader/tab_reader_test.exe','tab-reader-test.exe'))
 for source,name in files:
  upload(source,name);digest=hashlib.sha256(source.read_bytes()).hexdigest()
  ps("if((Get-FileHash '"+root+"\\"+name+"').Hash -ne '"+digest+"'){throw 'input checksum'}")
 ps("Expand-Archive '"+root+"\\bundle.zip' '"+root+"\\app';Expand-Archive '"+root+"\\fixture.zip' '"+root+"\\user';Add-Type -AssemblyName System.Security;$plain=[Text.Encoding]::UTF8.GetBytes('{\"refreshToken\":\"\",\"reauthRequired\":true,\"user\":{\"sub\":\"synthetic|user\",\"name\":\"Synthetic native core\"}}');[IO.File]::WriteAllBytes('"+root+"\\user\\PhiAuth.dat',[Security.Cryptography.ProtectedData]::Protect($plain,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser));$key=[byte[]](1..32);[IO.File]::WriteAllBytes('"+root+"\\user\\Phi\\users\\synthetic_user\\sync\\device_key.dat',[Security.Cryptography.ProtectedData]::Protect($key,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser));[IO.File]::WriteAllText('"+root+"\\user\\Local State','{\"password_manager\":{\"os_password_last_changed\":\"13600000000000000\",\"os_password_blank\":false},\"profile\":{\"info_cache\":{\"Default\":{\"name\":\"Main 主账号\",\"is_using_default_name\":false},\"Profile 1\":{\"name\":\"Personal\",\"is_using_default_name\":false}}}}');New-Item -ItemType Directory '"+root+"\\user\\Profile 1'|Out-Null;[IO.File]::WriteAllText('"+root+"\\user\\Profile 1\\Preferences','{\"profile\":{\"name\":\"Personal\"}}')")
 if script.name=='core_browser_composite.mjs':ps("& '"+root+"\\composite-test.exe';if($LASTEXITCODE -ne 0){throw 'composite receipt test failed'}")
 if script.name=='core_browser_composite.mjs':ps("& '"+root+"\\tab-reader-test.exe';if($LASTEXITCODE -ne 0){throw 'tab reader routing test failed'}")
 if script.name=='core_browser_composite.mjs':ps("& '"+root+"\\migration-test.exe' '"+root+"\\migration-safety';if($LASTEXITCODE -ne 0){throw 'migration hold/backup test failed'}")
 ip=subprocess.check_output(['docker','inspect','-f','{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}',service],text=True).strip();assert ipaddress.ip_address(ip).is_private
 tunnel=subprocess.Popen(ssh[:-1]+['-o','ExitOnForwardFailure=yes','-N','-R','127.0.0.1:18089:'+ip+':8080',host],stdout=subprocess.DEVNULL)
 time.sleep(2);assert tunnel.poll() is None
 for mode in ['edit','restart']:
  ps("$env:PHI_ACCESS_TOKEN=[IO.File]::ReadAllText('"+root+"\\account.jwt').Trim();$env:PHI_AUTH0_DOMAIN='migration.invalid';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_BASE_URL='http://127.0.0.1:18089';$env:PHI_SYNC_URL='http://127.0.0.1:9';$env:PHI_APPCAST_URL='http://127.0.0.1:9';$p=Start-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking','--disable-component-update') -PassThru;$env:PHI_USER_DATA_DIR='"+root+"\\user';& node '"+root+"\\core_browser_integration.mjs' "+mode+";if($LASTEXITCODE -ne 0){throw 'core browser witness failed'}")
  stop()
 ps("Write-Output 'PASS native production coordinator: automatic synthetic upgrade, core UI edits, authenticated encrypted sync and restart; backup retained'")
finally:
 try:
  try:
   ps("if(Test-Path '"+root+"\\user\\core-runtime-witness.log'){Get-Content '"+root+"\\user\\core-runtime-witness.log' -Tail 100}")
  finally:
   stop()
  # Retain a closed, complete native/core tree for independent reverse-export
  # and older-browser verification. Neither input nor an earlier archive is
  # overwritten. Credentials in it are synthetic and DPAPI sealed.
  evidence=out/(root.split('\\')[-1]+'-stopped-user.zip')
  if evidence.exists():raise RuntimeError('preserve local evidence archive')
  ps("if(Test-Path '"+root+"\\stopped-user.zip'){throw 'preserve remote evidence archive'};Compress-Archive -Path '"+root+"\\user' -DestinationPath '"+root+"\\stopped-user.zip'")
  subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',host+':'+root.replace('\\','/')+'/stopped-user.zip',str(evidence)],check=True,timeout=300)
  digest=hashlib.sha256(evidence.read_bytes()).hexdigest()
  ps("if((Get-FileHash '"+root+"\\stopped-user.zip').Hash -ne '"+digest+"'){throw 'evidence checksum'};Write-Output 'closed synthetic user tree SHA256 "+digest+"'")
 finally:
  try:
   ps("if(Test-Path '"+root+"\\account.jwt'){Remove-Item '"+root+"\\account.jwt'}")
  finally:
   if tunnel is not None:tunnel.terminate();tunnel.wait(timeout=15)
   ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt;Write-Output 'fixture and backups retained; lock released'")
