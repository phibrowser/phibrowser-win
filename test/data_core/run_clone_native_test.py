"""Run the production tab/clone routing witness on gmk under its machine lock."""
import base64,hashlib,subprocess,sys
from pathlib import Path
repo=Path(__file__).resolve().parents[2]
exe=repo/'out/data-core-migration/tab-reader/tab_reader_test.exe'
tag=sys.argv[1] if len(sys.argv)>1 else 'v1'
assert tag.isalnum()
root='C:\\phi-cu-core-clone-routing-'+tag;owner='phi-core-clone-routing-'+tag
host='jdxin@192.168.100.170'
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(s):
 s="$ErrorActionPreference='Stop';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=60)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Test-Path '"+root+"'){throw 'preserve existing evidence'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-O',str(exe),host+':'+root.replace('\\','/')+'/test.exe'],check=True,timeout=90)
 ps("if((Get-FileHash '"+root+"\\test.exe').Hash -ne '"+hashlib.sha256(exe.read_bytes()).hexdigest()+"'){throw 'input digest'};& '"+root+"\\test.exe';if($LASTEXITCODE -ne 0){throw 'routing test failed'}")
finally:ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt;Write-Output 'test evidence retained; lock released'")
