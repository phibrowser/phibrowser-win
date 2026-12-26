#!/usr/bin/env python3
"""Offline downgrade witness using full real native profile copies; no sync hold release."""
import base64,hashlib,subprocess,sys
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root=sys.argv[1];assert root.startswith('C:\\phi-cu-native-downgrade-') and all(c.isalnum() or c in ':\\-_' for c in root)
box=sys.argv[2] if len(sys.argv)>2 else 'gmk';assert box in ('gmk','nuc')
host='jdxin@192.168.100.'+('170' if box=='gmk' else '228');owner='phi-downgrade-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=180)
def stop():ps("Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Test-Path '"+root+"'){throw 'preserve prior fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 for source,name in [(out/'older-browser-pinned-bundle.zip','bundle.zip'),(out/'phi-cu-core-integration-20261226-v9-stopped-user.zip','user.zip'),(out/'reverse-v9-tests-v2/complete/LocalStore.sqlite','reversed.sqlite'),(out/'rollback-control-20261225.mjs','rollback-control-20261225.mjs'),(repo/'test/data_core/native_downgrade.mjs','native_downgrade.mjs')]:
  subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(source),host+':'+root.replace('\\','/')+'/'+name],check=True,timeout=300)
  digest=hashlib.sha256(source.read_bytes()).hexdigest();ps("if((Get-FileHash '"+root+"\\"+name+"').Hash -ne '"+digest+"'){throw 'input checksum'}")
 ps("Expand-Archive '"+root+"\\bundle.zip' '"+root+"\\app';Expand-Archive '"+root+"\\user.zip' '"+root+"';$db='"+root+"\\user\\Phi\\users\\synthetic_user\\localDB\\LocalStore.sqlite';Move-Item $db ($db+'.before-reverse');Copy-Item '"+root+"\\reversed.sqlite' $db;[IO.File]::WriteAllText('"+root+"\\user\\ONLINE-REJOIN-NOT-AUTHORIZED','Offline native downgrade witness only')")
 if box=='nuc':
  # DPAPI is machine-bound. Keep the original synthetic auth blob and seal
  # only the same reauthentication-required test identity on this host. Native
  # profile files and Local State are intentionally not rewritten.
  ps("Add-Type -AssemblyName System.Security;$a='"+root+"\\user\\PhiAuth.dat';Move-Item $a ($a+'.gmk-copy');$plain=[Text.Encoding]::UTF8.GetBytes('{\"refreshToken\":\"\",\"reauthRequired\":true,\"user\":{\"sub\":\"synthetic|user\",\"name\":\"Synthetic downgrade\"}}');[IO.File]::WriteAllBytes($a,[Security.Cryptography.ProtectedData]::Protect($plain,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser))")
 for mode in ['first','restart']:
  ps("$env:PHI_ACCESS_TOKEN='';$env:PHI_AUTH0_DOMAIN='migration.invalid';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_URL='http://127.0.0.1:9';$env:PHI_APPCAST_URL='http://127.0.0.1:9';$p=Start-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking','--disable-component-update') -PassThru;$env:PHI_USER_DATA_DIR='"+root+"\\user';& node '"+root+"\\native_downgrade.mjs';if($LASTEXITCODE -ne 0){throw 'downgrade witness failed'}")
  stop()
 print('PASS offline older-browser downgrade and restart; online rejoin remains held')
finally:
 try:stop()
 finally:ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt;Write-Output 'fixture retained; lock released'")
