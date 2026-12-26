"""Resume only a stopped, archived synthetic account under the native lock.
No edits or manual sync demand. Preserve pre-run and post-run full native trees.
"""
import base64,hashlib,ipaddress,subprocess,sys,time
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root=sys.argv[1];required=int(sys.argv[2]);assert 2<=required<=200
assert root.startswith('C:\\phi-cu-core-integration-') and all(c.isalnum() or c in ':\\-_' for c in root)
name=root.split('\\')[-1];archive=out/(name+'-stopped-user.zip');assert archive.is_file()
evidence=out/(name+'-settled-user.zip');assert not evidence.exists()
owner='core-settlement-'+hashlib.sha256(root.encode()).hexdigest()[:16];host='jdxin@192.168.100.170'
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(s,timeout=60):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=timeout)
def upload(p,name):
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(p),host+':'+root.replace('\\','/')+'/'+name],check=True,timeout=60)
 ps("if((Get-FileHash '"+root+"\\"+name+"').Hash -ne '"+hashlib.sha256(p.read_bytes()).hexdigest()+"'){throw 'input digest'}")
def stop():ps("Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
tunnel=None;started=False
try:
 ps("if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like 'C:\\phi-cu-*\\app\\*'}){throw 'another synthetic writer active'};if((Get-FileHash '"+root+"\\stopped-user.zip').Hash -ne '"+hashlib.sha256(archive.read_bytes()).hexdigest()+"'){throw 'pre-run archive mismatch'};if(Test-Path '"+root+"\\settled-user.zip'){throw 'preserve prior evidence'}")
 upload(repo/'test/data_core/core_browser_settlement.mjs','core_browser_settlement.mjs');upload(out/'enrolled-sync/account.jwt','account.jwt')
 ip=subprocess.check_output(['docker','inspect','-f','{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}','phi-migration-enrolled-service-1'],text=True).strip();assert ipaddress.ip_address(ip).is_private
 tunnel=subprocess.Popen(ssh[:-1]+['-o','ExitOnForwardFailure=yes','-N','-R','127.0.0.1:18089:'+ip+':8080',host],stdout=subprocess.DEVNULL);time.sleep(2);assert tunnel.poll() is None
 started=True
 ps("$env:PHI_ACCESS_TOKEN=[IO.File]::ReadAllText('"+root+"\\account.jwt').Trim();$env:PHI_AUTH0_DOMAIN='migration.invalid';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_BASE_URL='http://127.0.0.1:18089';$env:PHI_SYNC_URL='http://127.0.0.1:9';$env:PHI_APPCAST_URL='http://127.0.0.1:9';Start-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking','--disable-component-update');$env:PHI_USER_DATA_DIR='"+root+"\\user';& node '"+root+"\\core_browser_settlement.mjs' "+str(required)+";if($LASTEXITCODE -ne 0){throw 'account did not settle'}",720)
finally:
 try:
  if started:
   stop();ps("Compress-Archive -Path '"+root+"\\user' -DestinationPath '"+root+"\\settled-user.zip'",120)
   subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',host+':'+root.replace('\\','/')+'/settled-user.zip',str(evidence)],check=True,timeout=120)
   digest=hashlib.sha256(evidence.read_bytes()).hexdigest();ps("if((Get-FileHash '"+root+"\\settled-user.zip').Hash -ne '"+digest+"'){throw 'output digest'};Write-Output 'retained post-run archive "+digest+"'")
 finally:
  try:ps("if(Test-Path '"+root+"\\account.jwt'){Remove-Item '"+root+"\\account.jwt'}")
  finally:
   if tunnel is not None:tunnel.terminate();tunnel.wait(timeout=15)
   ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'pre/post trees retained; lock released'")
