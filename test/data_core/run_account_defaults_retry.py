"""Run the defaults retry test in a fresh gmk fixture, with its machine lock."""
import base64
import hashlib
import subprocess
import sys
from pathlib import Path

host = 'jdxin@192.168.100.170'
ssh = ['ssh', '-F', '/dev/null', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8', host]
mode = sys.argv[1] if len(sys.argv) > 1 else 'defaults'
assert mode in ('defaults', 'restore', 'durability', 'durablehold', 'durablefault', 'evidence')
owner = {'defaults': 'phi-account-defaults-retry-20261226z',
         'restore': 'phi-archive-restore-settlement-20261226ac',
         'durability': 'phi-archive-durability-20261226ae',
         'durablehold': 'phi-archive-durable-hold-20261226ag',
         'durablefault': 'phi-archive-durable-fault-20261226ak',
         'evidence': 'phi-archive-hold-evidence-20261226am'}[mode]
root = 'C:\\' + owner
exe = Path({'defaults': 'out/data-core-migration/account-defaults-retry-test/account_defaults_retry_test.exe',
            'restore': 'out/data-core-migration/archive-restore-settlement/test.exe',
            'durability': 'out/data-core-migration/archive-durability-test/test.exe',
            'durablehold': 'out/data-core-migration/archive-durable-hold-test/test.exe',
            'durablefault': 'out/data-core-migration/archive-durable-hold-fault-test/test.exe',
            'evidence': 'out/data-core-migration/archive-hold-evidence-test/test.exe'}[mode])
def ps(script):
    encoded = base64.b64encode(("$ErrorActionPreference='Stop';" + script).encode('utf-16le')).decode()
    subprocess.run(ssh + ['powershell -NoProfile -EncodedCommand ' + encoded], check=True, timeout=120)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
    ps("if(Test-Path '"+root+"'){throw 'preserve existing fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
    subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-O',str(exe),host+':'+root.replace('\\','/')+'/test.exe'], check=True, timeout=120)
    digest = hashlib.sha256(exe.read_bytes()).hexdigest()
    ps("if((Get-FileHash '"+root+"\\test.exe').Hash -ne '"+digest+"'){throw 'hash mismatch'};Set-Location '"+root+"';& .\\test.exe;if($LASTEXITCODE -ne 0){throw 'test failed'}")
finally:
    ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'fixture retained; lock released'")
