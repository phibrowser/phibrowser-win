#!/usr/bin/env python3
"""Run one bounded synthetic test executable in a create-new task directory."""
import base64,hashlib,subprocess,sys
from pathlib import Path
exe=Path(sys.argv[1]).resolve();root=sys.argv[2];box=sys.argv[3] if len(sys.argv)>3 else 'gmk'
client=Path(sys.argv[4]).resolve() if len(sys.argv)>4 else None
if client:assert client.is_file() and client.name=='phi_client.dll'
assert exe.is_file() and exe.suffix=='.exe' and box in ('gmk','nuc')
assert root.startswith('C:\\phi-cu-') and all(c.isalnum() or c in ':\\-_' for c in root)
host='jdxin@192.168.100.'+('170' if box=='gmk' else '228');digest=hashlib.sha256(exe.read_bytes()).hexdigest();owner='phi-test-'+digest[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(body):
 text="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+body
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(text.encode('utf-16le')).decode()],check=True,timeout=90)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Test-Path '"+root+"'){throw 'preserve existing evidence'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 if client:
  client_digest=hashlib.sha256(client.read_bytes()).hexdigest();client_remote=root+'\\phi_client.dll'
  subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(client),host+':'+client_remote.replace('\\','/')],check=True,timeout=90)
  ps("if((Get-FileHash '"+client_remote+"').Hash -ne '"+client_digest+"'){throw 'client checksum'};Write-Output 'client SHA256 "+client_digest+"'")
 remote=root+'\\test.exe'
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(exe),host+':'+remote.replace('\\','/')],check=True,timeout=60)
 ps("if((Get-FileHash '"+remote+"').Hash -ne '"+digest+"'){throw 'test checksum'};$p=New-Object Diagnostics.Process;$p.StartInfo.FileName='"+remote+"';$p.StartInfo.WorkingDirectory='"+root+"';$p.StartInfo.UseShellExecute=$false;$p.StartInfo.RedirectStandardOutput=$true;$p.StartInfo.RedirectStandardError=$true;[void]$p.Start();$stdout=$p.StandardOutput.ReadToEndAsync();$stderr=$p.StandardError.ReadToEndAsync();if(!$p.WaitForExit(60000)){$p.Kill();throw 'test timeout'};[IO.File]::WriteAllText('"+root+"\\stdout.txt',$stdout.Result);[IO.File]::WriteAllText('"+root+"\\stderr.txt',$stderr.Result);Write-Output $stdout.Result;Write-Output $stderr.Result;if($p.ExitCode -ne 0){throw ('test exit '+$p.ExitCode)}")
finally:
 ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt")
