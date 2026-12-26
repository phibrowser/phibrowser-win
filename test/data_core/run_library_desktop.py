"""Own a bounded interactive synthetic test on gmk; preserve all pre/post data.
Commands are workspace JSON files, replies/screenshots remain in the same
new evidence directory. A stop.json request, timeout, or error closes only
this test's processes and removes only its token/task/lock, retaining data.
"""
import base64,hashlib,ipaddress,json,subprocess,sys,time
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root,tag=sys.argv[1:3];archive=Path(sys.argv[3]).resolve()
assert root.startswith('C:\\phi-cu-core-integration-') and all(c.isalnum() or c in ':\\-_' for c in root)
assert tag.isalnum() and archive.parent==out.resolve()
local=out/('desktop-'+tag);local.mkdir();remote=root+'\\desktop'+tag
owner='phi-desktop-'+tag;task='PhiMigrationDesktop'+tag
host='jdxin@192.168.100.170';ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(s,timeout=120):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 result=subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],timeout=timeout,stdout=subprocess.PIPE)
 if result.returncode:print(result.stdout.decode('gb18030',errors='replace'),flush=True)
 result.check_returncode();return result.stdout.decode('utf-8',errors='replace')
def copy(p,n,download=False):
 args=[host+':'+remote.replace('\\','/')+'/'+n,str(p)] if download else [str(p),host+':'+remote.replace('\\','/')+'/'+n]
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O']+args,check=True,timeout=180)
 if not download:ps("if((Get-FileHash '"+remote+'\\'+n+"').Hash -ne '"+hashlib.sha256(p.read_bytes()).hexdigest()+"'){throw 'input digest'}")
def stop():ps("Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
tunnel=None;started=False
try:
 print(ps("if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like 'C:\\phi-cu-*\\app\\*'}){throw 'another synthetic browser active'};if(Test-Path '"+remote+"'){throw 'preserve prior desktop evidence'};if(Get-ScheduledTask|Where-Object {$_.TaskName -eq '"+task+"'}){throw 'task already exists'};New-Item -ItemType Directory '"+remote+"'|Out-Null;Write-Output 'private desktop directory created'"),flush=True)
 # Verify the stopped tree against its exact archive before updating the app.
 verify=(repo/'test/data_core/refresh_archived_core_browser.py').read_text().split("ps(r'''",1)[1].split("'''.replace",1)[0]
 name=root.split('\\')[-1];remote_archive=sys.argv[4] if len(sys.argv)>4 else archive.name[len(name)+1:]
 assert '..' not in remote_archive and ':' not in remote_archive
 ps("if((Get-FileHash '"+root+'\\'+remote_archive+"').Hash -ne '"+hashlib.sha256(archive.read_bytes()).hexdigest()+"'){throw 'archive mismatch'}")
 print(ps(verify.replace('ROOT',root).replace('ARCHIVE',remote_archive)),flush=True)
 # Scope both class discovery and explicit HWND actions to this test app.
 input_source=(repo.parent/'phibrowser-win-test/tests/lib/input.ps1').read_text()
 input_source=input_source.replace("Get-Process Phi -ErrorAction SilentlyContinue | ForEach-Object", "Get-Process Phi -ErrorAction SilentlyContinue | Where-Object {$_.Path -like '"+root+"\\app\\*'} | ForEach-Object")
 old="function Target($s) { if ($s -match '^\\d+$') { return (Hwnd $s) }; return (Visible $s) }"
 new="function Target($s) { $h=if($s -match '^\\d+$'){Hwnd $s}else{Visible $s};[uint32]$owner=0;[PhiInput]::GetWindowThreadProcessId($h,[ref]$owner)|Out-Null;if(!(Pids).Contains($owner)){throw 'window is outside synthetic test app'};return $h }"
 assert old in input_source;input_source=input_source.replace(old,new)
 # Never type into a different process after focus changes during a test.
 needle="  switch ($p[0]) {"
 assert needle in input_source
 input_source=input_source.replace(needle,"  if($p[0] -in @('key','chord','text','keydown','keyup','clipset')){[uint32]$owner=0;[PhiInput]::GetWindowThreadProcessId([PhiInput]::GetForegroundWindow(),[ref]$owner)|Out-Null;if(!(Pids).Contains($owner)){throw 'foreground outside synthetic test app'}}\n"+needle)
 (local/'input.ps1').write_text(input_source)
 for p,n in [(repo/'test/data_core/desktop_command.mjs','desktop_command.mjs'),(out/'rollback-control-20261225.mjs','rollback-control-20261225.mjs'),(out/'core-synthetic-browser-client/phi_client.dll','phi_client.dll'),(out/'enrolled-sync/account.jwt','account.jwt'),(local/'input.ps1','input.ps1')]:copy(p,n)
 ps("Move-Item '"+root+"\\app\\phi_client.dll' '"+remote+"\\phi_client.dll.before';Copy-Item '"+remote+"\\phi_client.dll' '"+root+"\\app\\phi_client.dll'")
 ps("if(Test-Path '"+root+"\\user\\CDPAgentSocket'){Move-Item '"+root+"\\user\\CDPAgentSocket' '"+remote+"\\CDPAgentSocket.before'}")
 ip=subprocess.check_output(['docker','inspect','-f','{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}','phi-migration-enrolled-service-1'],text=True).strip();assert ipaddress.ip_address(ip).is_private
 tunnel=subprocess.Popen(ssh[:-1]+['-o','ExitOnForwardFailure=yes','-N','-R','127.0.0.1:18089:'+ip+':8080',host],stdout=subprocess.DEVNULL);time.sleep(2);assert tunnel.poll() is None
 launch=local/'launch.ps1';launch.write_text("$ErrorActionPreference='Stop'\n$env:PHI_ACCESS_TOKEN=[IO.File]::ReadAllText('"+remote+"\\account.jwt').Trim()\n$env:PHI_AUTH0_DOMAIN='migration.invalid'\n$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9'\n$env:PHI_SYNC_BASE_URL='http://127.0.0.1:18089'\n$env:PHI_SYNC_URL='http://127.0.0.1:9'\n$env:PHI_APPCAST_URL='http://127.0.0.1:9'\nStart-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking','--disable-component-update')\n$env:PHI_ACCESS_TOKEN=$null\n& '"+remote+"\\input.ps1' -Dir '"+remote+"'\n")
 copy(launch,'launch.ps1')
 ps("$a=New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-STA -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File \""+remote+"\\launch.ps1\"';$p=New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive;$s=New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -MultipleInstances IgnoreNew -ExecutionTimeLimit (New-TimeSpan -Minutes 50);Register-ScheduledTask -TaskName '"+task+"' -Action $a -Principal $p -Settings $s|Out-Null;Start-ScheduledTask -TaskName '"+task+"'")
 started=True
 # The scheduled task returning only means Windows accepted the launch.  Do not
 # offer commands until the test browser has published its control endpoint.
 # The old pointer was moved aside above, so this must be from this launch.
 ready_deadline=time.monotonic()+120
 while time.monotonic()<ready_deadline:
  ready=ps("$p='"+root+"\\user\\CDPAgentSocket';if(Test-Path $p){$lines=@(Get-Content $p);if($lines.Count -ge 2 -and $lines[0] -and $lines[1] -and (Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'})){Write-Output 'READY'}}",15).strip()
  if ready=='READY':break
  time.sleep(1)
 else:raise TimeoutError('synthetic browser did not publish its control endpoint within 120 seconds')
 print('READY '+str(local),flush=True);(local/'ready.json').write_text(json.dumps({'root':root,'remote':remote,'task':task,'cutover':False}))
 deadline=time.monotonic()+2400;seen=set()
 while time.monotonic()<deadline and not (local/'stop.json').exists():
  for request in sorted(local.glob('request-*.json')):
   if request.name in seen:continue
   seen.add(request.name);copy(request,'command.json')
   try:ps("$env:PHI_USER_DATA_DIR='"+root+"\\user';$env:PHI_DESKTOP_DIR='"+remote+"';& node '"+remote+"\\desktop_command.mjs';exit 0",420)
   finally:
    reply=local/request.name.replace('request-','reply-');copy(reply,'reply.json',True)
    if json.loads(request.read_text()).get('capture') and json.loads(reply.read_text()).get('ok'):copy(local/request.name.replace('request-','capture-').replace('.json','.ppm'),'capture.ppm',True)
    print('completed '+request.name,flush=True)
  time.sleep(.5)
finally:
 try:
  if started:
   stop();ps("Stop-ScheduledTask -TaskName '"+task+"' -ErrorAction SilentlyContinue;Unregister-ScheduledTask -TaskName '"+task+"' -Confirm:$false;Compress-Archive -Path '"+root+"\\user' -DestinationPath '"+remote+"\\stopped-user.zip'",180)
   evidence=out/(root.split('\\')[-1]+'-desktop'+tag+'-user.zip');assert not evidence.exists();copy(evidence,'stopped-user.zip',True)
   digest=hashlib.sha256(evidence.read_bytes()).hexdigest();print('retained post-desktop archive '+digest,flush=True)
   (local/'archive.json').write_text(json.dumps({'path':str(evidence),'sha256':digest}))
 finally:
  try:ps("if(Test-Path '"+remote+"\\account.jwt'){Remove-Item '"+remote+"\\account.jwt'}")
  finally:
   if tunnel:tunnel.terminate();tunnel.wait(timeout=15)
   print(ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'lock released, all backups and evidence retained'"),flush=True)
