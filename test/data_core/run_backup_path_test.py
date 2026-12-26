"""Run a new synthetic Windows backup safety fixture under the gmk lock."""
import base64
import hashlib
import subprocess
import sys
from pathlib import Path

exe = Path(sys.argv[1]).resolve()
tag = sys.argv[2]
assert exe.is_file() and tag.isalnum()
host = 'jdxin@192.168.100.170'
root = 'C:\\phi-cu-backup-path-' + tag
remote_exe = root + '.exe'
owner = 'phi-backup-path-' + tag
ssh = ['ssh', '-F', '/dev/null', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8', host]
def ps(script):
    script = "$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';" + script
    encoded = base64.b64encode(script.encode('utf-16le')).decode()
    subprocess.run(ssh + ['powershell -NoProfile -EncodedCommand ' + encoded], check=True, timeout=180)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('" + owner + "');$w.Dispose()")
try:
    ps("if((Test-Path '" + root + "') -or (Test-Path '" + remote_exe + "')){throw 'test path occupied'}")
    subprocess.run(['scp', '-F', '/dev/null', '-o', 'BatchMode=yes', '-O', str(exe), host + ':' + remote_exe.replace('\\', '/')], check=True, timeout=180)
    digest = hashlib.sha256(exe.read_bytes()).hexdigest()
    ps("if((Get-FileHash '" + remote_exe + "').Hash -ne '" + digest + "'){throw 'executable hash mismatch'};& '" + remote_exe + "' '" + root + "';if($LASTEXITCODE -ne 0){throw 'backup safety test failed'}")
finally:
    ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '" + owner + "'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'test fixtures retained; lock released'")
