"""Retain a stopped older-browser result and its rollback hold after verification."""
import base64,hashlib,subprocess,sys
from pathlib import Path
root=sys.argv[1];assert root.startswith('C:\\phi-cu-general-rejoin-') and all(c.isalnum() or c in ':\\-_' for c in root)
out=Path(__file__).resolve().parents[2]/'out/data-core-migration'
archive=out/(root.split('\\')[-1]+'-stopped-user.zip');assert not archive.exists()
host='jdxin@192.168.100.170';owner='archive-rollback-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=180)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("$r='"+root+"';if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like ($r+'\\app\\*')}){throw 'writer running'};if(Test-Path ($r+'\\stopped-user.zip')){throw 'preserve archive'};if(!(Test-Path ($r+'\\user.data-core-rejoin\\hold.json'))){throw 'rollback hold missing'};Compress-Archive -Path @(($r+'\\user'),($r+'\\user.data-core-rejoin')) -DestinationPath ($r+'\\stopped-user.zip')")
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',host+':'+root.replace('\\','/')+'/stopped-user.zip',str(archive)],check=True,timeout=180)
 digest=hashlib.sha256(archive.read_bytes()).hexdigest()
 ps("if((Get-FileHash '"+root+"\\stopped-user.zip').Hash -ne '"+digest+"'){throw 'archive digest mismatch'};Write-Output 'PASS retained complete older-browser user tree and hold SHA256 "+digest+"'")
finally:
 ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'lock released'")
