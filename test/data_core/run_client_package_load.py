"""Load the newly built client in a fresh, isolated Windows directory."""
import base64
import hashlib
import subprocess
import sys
from pathlib import Path

build = Path(sys.argv[1]).resolve()
tag = sys.argv[2]
box = sys.argv[3] if len(sys.argv) > 3 else 'gmk'
assert tag.isalnum()
assert box in ('gmk', 'nuc')
root = 'C:\\phi-cu-client-load-' + tag
owner = 'phi-client-load-' + tag
host = 'jdxin@192.168.100.' + ('170' if box == 'gmk' else '228')
ssh = ['ssh', '-F', '/dev/null', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8', host]
def ps(script):
    script = "$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';" + script
    encoded = base64.b64encode(script.encode('utf-16le')).decode()
    subprocess.run(ssh + ['powershell -NoProfile -EncodedCommand ' + encoded], check=True, timeout=120)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('" + owner + "');$w.Dispose()")
try:
    ps("if(Test-Path '" + root + "'){throw 'preserve existing fixture'};New-Item -ItemType Directory '" + root + "'|Out-Null")
    out = Path(__file__).resolve().parents[2] / 'out/data-core-migration'
    executable = out / 'client-package-load/client_package_load_test.exe'
    fence = out / 'startup-fence/startup_fence_test.exe'
    discovery = out / 'startup-discovery/startup_discovery_test.exe'
    binding = out / 'session-binding/session_binding_test.exe'
    queue = out / 'ui-queue/ui_queue_test.exe'
    guest = out / 'guest-transfer-guard/guest_transfer_policy_test.exe'
    transfer = out / 'guest-transfer-journal/guest_transfer_journal_test.exe'
    inventory = out / 'guest-inventory/guest_inventory_test.exe'
    archive = out / 'archive-close-v1/archive_close_policy_test.exe'
    for source in (build / 'phi_client.dll', build / 'WinSparkle.dll', executable, fence, discovery, binding, queue, guest, transfer, inventory, archive):
        assert source.is_file()
        remote = root + '\\' + source.name
        subprocess.run(['scp', '-F', '/dev/null', '-o', 'BatchMode=yes', '-O', str(source), host + ':' + remote.replace('\\', '/')], check=True, timeout=180)
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        ps("if((Get-FileHash '" + remote + "').Hash -ne '" + digest + "'){throw 'input hash mismatch'}")
    ps("Set-Location '" + root + "';& .\\client_package_load_test.exe;if($LASTEXITCODE -ne 0){throw 'client startup preflight failed'}")
    for name in ('startup_fence_test', 'startup_discovery_test', 'session_binding_test', 'ui_queue_test', 'guest_transfer_policy_test', 'guest_transfer_journal_test', 'guest_inventory_test', 'archive_close_policy_test'):
        ps("New-Item -ItemType Directory '" + root + "\\" + name + "'|Out-Null;Set-Location '" + root + "\\" + name + "';& '..\\" + name + ".exe';if($LASTEXITCODE -ne 0){throw '" + name + " failed'}")
finally:
    ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '" + owner + "'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'test files retained; lock released'")
