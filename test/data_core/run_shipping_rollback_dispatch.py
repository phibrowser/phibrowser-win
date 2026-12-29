"""Actual release Phi.exe pre-Chrome recovery dispatch on one stopped synthetic tree.
No token, tunnel, network sync, profile switch or old-browser launch. A private
app copy owns the dialog; only its PID can be acknowledged. Current and original
payloads are compared independently before/after two identical CLI invocations.
"""
import base64, hashlib, json, subprocess, sys
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root,tag=sys.argv[1:3];archive=Path(sys.argv[3]).resolve();remote_archive=sys.argv[4]
assert root.startswith('C:\\phi-cu-core-integration-') and all(c.isalnum() or c in ':\\-_' for c in root)
assert tag.isalnum() and archive.parent==out.resolve() and '..' not in remote_archive and ':' not in remote_archive
local=out/('shipping-rollback-'+tag);local.mkdir();remote=root+'\\shipping-rollback-'+tag
owner='shipping-rollback-'+tag;host='jdxin@192.168.100.170';task='PhiShippingRollback'+tag
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(code,timeout=300):
 code="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+code
 subprocess.run(ssh+['powershell -NoProfile -ExecutionPolicy Bypass -EncodedCommand '+base64.b64encode(code.encode('utf-16le')).decode()],check=True,timeout=timeout)
def copy(p,name,download=False):
 target=host+':'+remote.replace('\\','/')+'/'+name
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O']+([target,str(p)] if download else [str(p),target]),check=True,timeout=180)
 if not download:ps("if((Get-FileHash '"+remote+'\\'+name+"').Hash -ne '"+hashlib.sha256(p.read_bytes()).hexdigest()+"'){throw 'input digest'}")
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like 'C:\\phi-cu-*\\app\\*'}){throw 'synthetic writer active'};if(Test-Path '"+remote+"'){throw 'preserve previous evidence'};New-Item -ItemType Directory '"+remote+"'|Out-Null;if((Get-FileHash '"+root+'\\'+remote_archive+"').Hash -ne '"+hashlib.sha256(archive.read_bytes()).hexdigest()+"'){throw 'archive digest'}")
 verify=(repo/'test/data_core/refresh_archived_core_browser.py').read_text().split("ps(r'''",1)[1].split("'''.replace",1)[0]
 ps(verify.replace('ROOT',root).replace('ARCHIVE',remote_archive))
 copy(out/'rollback-preparation-release-client/phi_client.dll','release-client.dll')
 # A separate executable tree: the migrated browser installation is untouched.
 ps("Copy-Item '"+root+"\\app' '"+remote+"\\app' -Recurse;Move-Item '"+remote+"\\app\\phi_client.dll' '"+remote+"\\phi_client.dll.before';Copy-Item '"+remote+"\\release-client.dll' '"+remote+"\\app\\phi_client.dll'")
 script=r'''
$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue'
$r='ROOT';$e='REMOTE';$prefix=$e+'\recovery'
Add-Type @'
using System;using System.Text;using System.Runtime.InteropServices;
public static class RecoveryDialog {
 public delegate bool Callback(IntPtr h,IntPtr p);
 [DllImport("user32.dll")]public static extern bool EnumWindows(Callback c,IntPtr p);
 [DllImport("user32.dll")]public static extern bool EnumChildWindows(IntPtr h,Callback c,IntPtr p);
 [DllImport("user32.dll")]public static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
 [DllImport("user32.dll")]public static extern IntPtr SendMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")]public static extern IntPtr GetDlgItem(IntPtr h,int id);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern int GetClassName(IntPtr h,StringBuilder s,int n);
 [DllImport("kernel32.dll",SetLastError=true)]public static extern bool GetExitCodeProcess(IntPtr h,out uint code);
 public static string Text(IntPtr h){var b=new StringBuilder(8192);GetWindowText(h,b,b.Capacity);return b.ToString();}
 public static IntPtr Find(int pid){IntPtr found=IntPtr.Zero;EnumWindows((h,p)=>{uint owner;GetWindowThreadProcessId(h,out owner);if(owner==pid&&Text(h)=="Phi Browser recovery")found=h;return true;},IntPtr.Zero);return found;}
 public static string Body(IntPtr h){var b=new StringBuilder();EnumChildWindows(h,(c,p)=>{b.AppendLine(Text(c));return true;},IntPtr.Zero);return b.ToString();}
 public static IntPtr Button(IntPtr h){IntPtr found=IntPtr.Zero;int count=0;EnumChildWindows(h,(c,p)=>{var b=new StringBuilder(256);GetClassName(c,b,b.Capacity);if(b.ToString()=="Button"){found=c;count++;}return true;},IntPtr.Zero);return count==1?found:IntPtr.Zero;}
}
'@
function Inventory($path){
 $map=@{};foreach($f in Get-ChildItem -LiteralPath $path -Recurse -Force){
  if($f.Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'reparse payload'}
  $key=$f.FullName.Substring($path.Length);if($map.ContainsKey($key)){throw 'duplicate payload path'}
  $map[$key]=if($f.PSIsContainer){'directory'}else{(Get-FileHash -LiteralPath $f.FullName).Hash}
 };return $map
}
function Equal($a,$b){if($a.Count -ne $b.Count){throw 'payload count changed'};foreach($k in $a.Keys){if(!$b.ContainsKey($k) -or $a[$k] -cne $b[$k]){throw ('payload changed '+$k)}}}
$current=Inventory ($r+'\user');$old=Inventory ($r+'\user.data-core-backup-v1')
$oldPayload=Inventory ($r+'\user.data-core-backup-v1\payload')
$journal=(Get-FileHash ($r+'\user.data-core-upgrade\upgrade.journal')).Hash
$env:PHI_SYNC_BASE_URL='http://127.0.0.1:18089';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_ACCESS_TOKEN=$null
$results=@()
foreach($attempt in 1,2){
 $p=Start-Process ($e+'\app\Phi.exe') -ArgumentList @('--user-data-dir='+$r+'\user','--phi-prepare-rollback='+$prefix,'--no-first-run','--disable-background-networking') -PassThru
 $processHandle=$p.Handle
 try{
  $deadline=(Get-Date).AddMinutes(3);$h=[IntPtr]::Zero
  while((Get-Date) -lt $deadline -and !$p.HasExited -and $h -eq [IntPtr]::Zero){$h=[RecoveryDialog]::Find($p.Id);Start-Sleep -Milliseconds 100;$p.Refresh()}
  if($h -eq [IntPtr]::Zero){throw 'shipping recovery dialog missing'}
  $body=[RecoveryDialog]::Body($h)
  if(!$body.Contains('Verified recovery copies are ready') -or !$body.Contains('Online rollback is still held')){throw ('unexpected recovery result: '+$body)}
  $button=[RecoveryDialog]::Button($h);if($button -eq [IntPtr]::Zero){throw 'single recovery button missing'}
  [RecoveryDialog]::SendMessage($button,0xf5,[IntPtr]::Zero,[IntPtr]::Zero)|Out-Null
  $exited=$p.WaitForExit(15000);[uint32]$exitCode=259
  $queried=[RecoveryDialog]::GetExitCodeProcess($processHandle,[ref]$exitCode)
  [IO.File]::WriteAllText($e+('\attempt-'+$attempt+'.json'),(@{exited=$exited;queried=$queried;exit_code=$exitCode;dialog=$body;dialog_remaining=([RecoveryDialog]::Find($p.Id) -ne [IntPtr]::Zero)}|ConvertTo-Json))
  if(!$exited -or !$queried -or $exitCode -ne 0){throw ('recovery exit status '+$exitCode)}
  Equal $current (Inventory ($r+'\user'));Equal $old (Inventory ($r+'\user.data-core-backup-v1'))
  Equal $current (Inventory ($prefix+'-current\payload'));Equal $oldPayload (Inventory ($prefix+'-previous\payload'))
  if(!(Test-Path ($prefix+'-current\backup.seal')) -or !(Test-Path ($prefix+'-previous\backup.seal')) -or !(Test-Path ($prefix+'-previous.data-core-rejoin'))){throw 'seal/hold missing'}
  if((Get-FileHash ($r+'\user.data-core-upgrade\upgrade.journal')).Hash -ne $journal){throw 'journal changed'}
  $results+=@{attempt=$attempt;exit_code=$exitCode;current_entries=$current.Count;old_entries=$oldPayload.Count;dialog=$body;current_seal=(Get-FileHash ($prefix+'-current\backup.seal')).Hash;previous_seal=(Get-FileHash ($prefix+'-previous\backup.seal')).Hash;cutover=$false}
 }finally{if(!$p.HasExited){Stop-Process -Id $p.Id -ErrorAction SilentlyContinue}}
}
[IO.File]::WriteAllText($e+'\result.json',($results|ConvertTo-Json -Depth 10))
Write-Output 'PASS shipping Phi.exe rollback dispatch and identical retry: release DLL, verified current/previous bytes, original backup/journal unchanged, hold retained, no browser runtime or sync'
'''.replace('ROOT',root).replace('REMOTE',remote)
 (local/'verify.ps1').write_text(script);copy(local/'verify.ps1','verify.ps1')
 # Run on the owner's interactive desktop, where the release recovery UI is
 # actually used. The dialog helper addresses only the spawned test PID.
 launch="$ErrorActionPreference='Stop'\ntry { & '"+remote+"\\verify.ps1' } catch { [IO.File]::WriteAllText('"+remote+"\\failed.json',($_|Out-String)) } finally { [IO.File]::WriteAllText('"+remote+"\\finished.json','{}') }\n"
 (local/'launch.ps1').write_text(launch);copy(local/'launch.ps1','launch.ps1')
 ps("if(Get-ScheduledTask|Where-Object {$_.TaskName -eq '"+task+"'}){throw 'task already exists'};$a=New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-STA -NoProfile -ExecutionPolicy Bypass -File \""+remote+"\\launch.ps1\"';$p=New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive;$s=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -MultipleInstances IgnoreNew -ExecutionTimeLimit (New-TimeSpan -Minutes 10);Register-ScheduledTask -TaskName '"+task+"' -Action $a -Principal $p -Settings $s|Out-Null;Start-ScheduledTask -TaskName '"+task+"';$end=(Get-Date).AddMinutes(7);while(!(Test-Path '"+remote+"\\finished.json') -and (Get-Date) -lt $end){Start-Sleep -Milliseconds 500};if(!(Test-Path '"+remote+"\\finished.json')){throw 'interactive dispatch timeout'};if(Test-Path '"+remote+"\\failed.json'){Get-Content '"+remote+"\\failed.json';throw 'interactive dispatch failed'}",450)
 copy(local/'result.json','result.json',True)
 ps(verify.replace('ROOT',root).replace('ARCHIVE',remote_archive))
finally:
 ps("Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+remote+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue};if(Get-ScheduledTask|Where-Object {$_.TaskName -eq '"+task+"'}){Stop-ScheduledTask -TaskName '"+task+"' -ErrorAction SilentlyContinue;Unregister-ScheduledTask -TaskName '"+task+"' -Confirm:$false};if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'shipping recovery copies and evidence retained; lock released'")
