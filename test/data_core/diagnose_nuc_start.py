"""Report a retained fixture's Windows process-start error under the machine lock."""
import base64
import subprocess

script = r"""
$ErrorActionPreference='Stop'
$lock='C:\phi-agent-lock.txt'; $owner='phi-nuc-start-diagnosis-20261226'
$f=[IO.File]::Open($lock,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
$w=New-Object IO.StreamWriter($f); $w.WriteLine($owner); $w.Dispose()
try {
  try {
    $p=Start-Process -FilePath 'C:\phi-cu-client-load-terra20261226p\startup_fence_test.exe' -WorkingDirectory 'C:\phi-cu-client-load-terra20261226p\startup_fence_test' -Wait -PassThru -ErrorAction Stop
    Write-Output ('exit='+$p.ExitCode)
  } catch {
    $e=$_.Exception
    while ($e) { Write-Output ('type='+$e.GetType().FullName+' hresult='+$e.HResult+' native='+$e.NativeErrorCode+' message64='+[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($e.Message))); $e=$e.InnerException }
  }
} finally {
  if ((Get-Content $lock -Raw).Trim() -eq $owner) { Remove-Item $lock; Write-Output 'lock released' }
}
"""
encoded = base64.b64encode(script.encode('utf-16le')).decode()
subprocess.run(['ssh', '-F', '/dev/null', '-o', 'BatchMode=yes', '-o',
                'ConnectTimeout=8', 'jdxin@192.168.100.228',
                'powershell -NoProfile -EncodedCommand ' + encoded], check=True, timeout=120)
