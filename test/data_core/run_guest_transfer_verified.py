"""Run the new guest-transfer recovery test in a retained, locked gmk fixture."""
import base64
import hashlib
import subprocess
from pathlib import Path

host = 'jdxin@192.168.100.170'
ssh = ['ssh', '-F', '/dev/null', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8', host]
root = r'C:\phi-guest-transfer-verified-20261226r'
owner = 'phi-guest-transfer-verified-20261226r'
exe = Path('out/data-core-migration/guest-transfer-verified-v2/guest_transfer_journal_test.exe')
def ps(script):
    encoded = base64.b64encode(("$ErrorActionPreference='Stop';" + script).encode('utf-16le')).decode()
    subprocess.run(ssh + ['powershell -NoProfile -EncodedCommand ' + encoded], check=True, timeout=120)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
    ps("if(Test-Path '"+root+"'){throw 'preserve existing fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
    subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-O',str(exe),host+':'+root.replace('\\','/')+'/test.exe'], check=True, timeout=120)
    digest=hashlib.sha256(exe.read_bytes()).hexdigest()
    ps("if((Get-FileHash '"+root+"\\test.exe').Hash -ne '"+digest+"'){throw 'hash mismatch'};Set-Location '"+root+"';& .\\test.exe;if($LASTEXITCODE -ne 0){throw 'test failed'}")
finally:
    ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'fixture retained; lock released'")
