"""Replace only the test app of an archived, stopped synthetic account.
Preserve its absolute-path-bound upgrade journal, immutable backup, prior app,
and pre/post native trees. Never reconstruct or relocate upgrade authority.
"""
import base64,hashlib,ipaddress,subprocess,sys,time
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root,tag=sys.argv[1:3];bundle=Path(sys.argv[3]).resolve();archive=Path(sys.argv[4]).resolve()
assert root.startswith('C:\\phi-cu-core-integration-') and all(c.isalnum() or c in ':\\-_' for c in root)
assert tag.isalnum() and bundle.parent==archive.parent==out.resolve()
name=root.split('\\')[-1];assert archive.name.startswith(name+'-') and archive.name.endswith('-user.zip')
evidence=out/(name+'-refresh-'+tag+'-user.zip');assert not evidence.exists()
remote_archive=archive.name[len(name)+1:];owner='core-refresh-'+hashlib.sha256((root+tag).encode()).hexdigest()[:16]
host='jdxin@192.168.100.170';ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=3',host]
def ps(s,timeout=120):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=timeout)
def upload(p,n):
 subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(p),host+':'+root.replace('\\','/')+'/'+n],check=True,timeout=300)
 ps("if((Get-FileHash '"+root+"\\"+n+"').Hash -ne '"+hashlib.sha256(p.read_bytes()).hexdigest()+"'){throw 'input digest'}")
def stop():ps("Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like '"+root+"\\app\\*'}|ForEach-Object{Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue}")
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
tunnel=None;started=False
try:
 ps("if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like 'C:\\phi-cu-*\\app\\*'}){throw 'another synthetic writer active'};if((Get-FileHash '"+root+"\\"+remote_archive+"').Hash -ne '"+hashlib.sha256(archive.read_bytes()).hexdigest()+"'){throw 'pre-run archive mismatch'};if((Test-Path '"+root+"\\app-before-"+tag+"') -or (Test-Path '"+root+"\\refresh-"+tag+"-user.zip')){throw 'preserve prior refresh'}")
 # Verify the stopped tree against every archived file before changing even
 # the app. No timestamps, sizes or SQLite-only comparison substitute for it.
 ps(r'''
Add-Type -AssemblyName System.IO.Compression.FileSystem
$root='ROOT';$z=[IO.Compression.ZipFile]::OpenRead($root+'\ARCHIVE');$seen=@{}
try{foreach($e in $z.Entries){
 $n=$e.FullName.Replace('/','\');if($n.EndsWith('\')){continue}
 if(!$n.StartsWith('user\') -or $n.Contains('..') -or $n.Contains(':') -or $seen.ContainsKey($n)){throw 'unsafe archive member'}
 $seen[$n]=$true;$p=Join-Path $root $n
 if(!(Test-Path -LiteralPath $p) -or ((Get-Item -LiteralPath $p).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'missing/reparse source'}
 $stream=$e.Open();$sha=[Security.Cryptography.SHA256]::Create()
 try{$digest=[BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','')}finally{$sha.Dispose();$stream.Dispose()}
 if((Get-FileHash -LiteralPath $p).Hash -ne $digest){throw 'stopped native tree changed'}
}
foreach($f in Get-ChildItem -LiteralPath ($root+'\user') -File -Recurse){if(!$seen.ContainsKey($f.FullName.Substring($root.Length+1))){throw 'unarchived native file'}}
Write-Output 'PASS exact stopped native tree matches retained archive'
}finally{$z.Dispose()}
'''.replace('ROOT',root).replace('ARCHIVE',remote_archive))
 for p,n in [(bundle,'refresh-'+tag+'-bundle.zip'),(repo/'test/data_core/core_browser_composite.mjs','refresh-'+tag+'.mjs'),(out/'tab-reader/tab_reader_test.exe','refresh-'+tag+'-reader.exe'),(out/'enrolled-sync/account.jwt','account.jwt')]:upload(p,n)
 ps("& '"+root+"\\refresh-"+tag+"-reader.exe';if($LASTEXITCODE -ne 0){throw 'native tab reader test'};Move-Item '"+root+"\\app' '"+root+"\\app-before-"+tag+"';Expand-Archive '"+root+"\\refresh-"+tag+"-bundle.zip' '"+root+"\\app'")
 ip=subprocess.check_output(['docker','inspect','-f','{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}','phi-migration-enrolled-service-1'],text=True).strip();assert ipaddress.ip_address(ip).is_private
 tunnel=subprocess.Popen(ssh[:-1]+['-o','ExitOnForwardFailure=yes','-N','-R','127.0.0.1:18089:'+ip+':8080',host],stdout=subprocess.DEVNULL);time.sleep(2);assert tunnel.poll() is None
 for _ in range(2):
  started=True
  ps("$env:PHI_ACCESS_TOKEN=[IO.File]::ReadAllText('"+root+"\\account.jwt').Trim();$env:PHI_AUTH0_DOMAIN='migration.invalid';$env:PHI_ACCOUNT_BASE_URL='http://127.0.0.1:9';$env:PHI_SYNC_BASE_URL='http://127.0.0.1:18089';$env:PHI_SYNC_URL='http://127.0.0.1:9';$env:PHI_APPCAST_URL='http://127.0.0.1:9';Start-Process '"+root+"\\app\\Phi.exe' -ArgumentList @('--user-data-dir="+root+"\\user','--no-first-run','--disable-background-networking','--disable-component-update');$env:PHI_USER_DATA_DIR='"+root+"\\user';& node '"+root+"\\refresh-"+tag+".mjs' restart;if($LASTEXITCODE -ne 0){throw 'native restart verification'}",240)
  stop()
 print('PASS two native restarts of the same migrated account; prior app, journal and rollback backup retained')
finally:
 try:
  if started:
   stop();ps("Compress-Archive -Path '"+root+"\\user' -DestinationPath '"+root+"\\refresh-"+tag+"-user.zip'",180)
   subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',host+':'+root.replace('\\','/')+'/refresh-'+tag+'-user.zip',str(evidence)],check=True,timeout=180)
   digest=hashlib.sha256(evidence.read_bytes()).hexdigest();ps("if((Get-FileHash '"+root+"\\refresh-"+tag+"-user.zip').Hash -ne '"+digest+"'){throw 'output digest'};Write-Output 'retained post-refresh archive "+digest+"'")
 finally:
  try:ps("if(Test-Path '"+root+"\\account.jwt'){Remove-Item '"+root+"\\account.jwt'}")
  finally:
   if tunnel is not None:tunnel.terminate();tunnel.wait(timeout=15)
   ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item 'C:\\phi-agent-lock.txt';Write-Output 'pre/post trees and original app retained; lock released'")
