#!/usr/bin/env python3
"""Prepared offline migration -> worker mount witness, in a new synthetic root."""
import base64,hashlib,subprocess,sys
from pathlib import Path
exe,fixture=map(Path,sys.argv[1:3]);root=sys.argv[3]
assert root.startswith('C:\\phi-cu-prepared-') and all(c.isalnum() or c in ':\\-_' for c in root)
host='jdxin@192.168.100.170';owner='phi-prepared-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(body):
 body="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+body
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(body.encode('utf-16le')).decode()],check=True,timeout=150)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Test-Path '"+root+"'){throw 'preserve fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 for path,name in [(exe,'test.exe'),(fixture,'fixture.zip')]:
  remote=root+'\\'+name;digest=hashlib.sha256(path.read_bytes()).hexdigest()
  subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-O',str(path),host+':'+remote.replace('\\','/')],check=True,timeout=90)
  ps("if((Get-FileHash '"+remote+"').Hash -ne '"+digest+"'){throw 'checksum'}")
 ps("Expand-Archive '"+root+"\\fixture.zip' '"+root+"\\live';$p=New-Object Diagnostics.Process;$p.StartInfo.FileName='"+root+"\\test.exe';$p.StartInfo.Arguments='"+root+" prepared';$p.StartInfo.UseShellExecute=$false;$p.StartInfo.RedirectStandardOutput=$true;$p.StartInfo.RedirectStandardError=$true;[void]$p.Start();$o=$p.StandardOutput.ReadToEndAsync();$e=$p.StandardError.ReadToEndAsync();if(!$p.WaitForExit(90000)){$p.Kill();throw 'timeout'};[IO.File]::WriteAllText('"+root+"\\stdout.txt',$o.Result);[IO.File]::WriteAllText('"+root+"\\stderr.txt',$e.Result);Write-Output $o.Result;Write-Output $e.Result;if($p.ExitCode -ne 0){throw ('test exit '+$p.ExitCode)}")
finally:
 ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt")
