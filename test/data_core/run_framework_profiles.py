#!/usr/bin/env python3
"""Real Chromium create/observe/rename/restart witness on a fresh synthetic root.
Usage: run_framework_profiles.py BUNDLE.zip NEW_ROOT [gmk|nuc]
Uses a machine lock; does not touch the installed browser or existing fixtures.
"""
import base64,hashlib,subprocess,sys
from pathlib import Path
bundle=Path(sys.argv[1]).resolve();root=sys.argv[2]
box=sys.argv[3] if len(sys.argv)>3 else 'gmk'
assert box in ['gmk','nuc'] and root.startswith('C:\\phi-cu-native-framework-')
assert all(c.isalnum() or c in ':\\-_' for c in root) and bundle.is_file()
host='jdxin@192.168.100.'+('170' if box=='gmk' else '228')
owner='phi-native-framework-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(body):
 text="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+body
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(text.encode('utf-16le')).decode()],check=True,timeout=180)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Test-Path '"+root+"'){throw 'preserve existing fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 remote=root+'\\bundle.zip'
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(bundle),host+':'+remote.replace('\\','/')],check=True,timeout=300)
 digest=hashlib.sha256(bundle.read_bytes()).hexdigest()
 ps("if((Get-FileHash '"+remote+"' -Algorithm SHA256).Hash -ne '"+digest+"'){throw 'bundle checksum'};Expand-Archive '"+remote+"' '"+root+"\\app';New-Item -ItemType Directory '"+root+"\\user'|Out-Null;[IO.File]::WriteAllText('"+root+"\\user\\Local State','{\"password_manager\":{\"os_password_last_changed\":\"13600000000000000\",\"os_password_blank\":false}}')")
 def run(phase,code):
  ps("$env:PHI_NATIVE_TEST_PHASE='"+phase+"';$p=New-Object Diagnostics.Process;$p.StartInfo.FileName='"+root+"\\app\\Phi.exe';$p.StartInfo.Arguments='--user-data-dir="+root+"\\user --no-first-run --disable-background-networking --disable-component-update --disable-sync';$p.StartInfo.UseShellExecute=$false;[void]$p.Start();if(!$p.WaitForExit(60000)){$p.Kill();throw 'native test timeout'};if($p.ExitCode -ne "+str(code)+"){Get-Content '"+root+"\\user\\native-test.log' -ErrorAction SilentlyContinue;throw ('unexpected browser exit '+$p.ExitCode)};Write-Output 'PASS phase "+phase+" exit "+str(code)+"'")
 for phase,code in [('create',77),('rename',78),('replay',0)]:run(phase,code)
 ps("$s=Get-Content '"+root+"\\user\\Local State' -Raw|ConvertFrom-Json;$p=$s.profile.info_cache.'Profile Core cccccccccccccccccccccccccccccccc';if($p.name -ne 'Renamed synthetic'){throw 'name not durable'};$paths=@(Get-ChildItem '"+root+"\\user' -Directory|Where-Object{$_.Name -like 'Profile Core *'});if($paths.Count -ne 1){throw 'duplicate native profile'};Get-Content '"+root+"\\user\\native-test.log';Write-Output 'PASS independent Local State: one native profile and persisted rename'")
 # Retain the good receipt, then prove a torn receipt cannot authorize another
 # mutation or be silently overwritten by a lookup.
 receipt=root+'\\user\\Phi Data Core Native\\cccccccccccccccccccccccccccccccc.receipt'
 ps("Copy-Item '"+receipt+"' '"+receipt+".verified-evidence';[IO.File]::WriteAllText('"+receipt+"','{torn')")
 run('replay',83)
 ps("if([IO.File]::ReadAllText('"+receipt+"') -ne '{torn'){throw 'torn receipt overwritten'};Write-Output 'PASS torn receipt held without redispatch; verified receipt retained'")
finally:
 # Only this staged executable path is ours, including child processes that
 # survive the deliberate ExitProcess boundaries. No installed Phi is touched.
 ps("Get-CimInstance Win32_Process | Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'} | ForEach-Object {Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue};if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock owner changed'};Remove-Item C:\\phi-agent-lock.txt;Write-Output 'machine lock released; fixture and evidence retained'")
