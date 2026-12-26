import base64,hashlib,subprocess,sys
from pathlib import Path
repo=Path(__file__).resolve().parents[2];out=repo/'out/data-core-migration'
root=sys.argv[1];box=sys.argv[2];assert root.startswith('C:\\phi-cu-general-rejoin-') and all(c.isalnum() or c in ':\\-_' for c in root) and box in ('gmk','nuc')
projection=Path(sys.argv[3]).resolve() if len(sys.argv)>3 else out/'general-rejoin-v9-projection-nearest.zip'
assert projection.parent==out.resolve() and projection.is_file()
host='jdxin@192.168.100.'+('170' if box=='gmk' else '228');owner='general-projection-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',host]
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=180)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps("if(Test-Path '"+root+"'){throw 'preserve fixture'};New-Item -ItemType Directory '"+root+"'|Out-Null")
 for source,name in [(projection,'projection.zip'),(out/'general-rejoin-projection/general_rejoin_projection_test.exe','verify.exe')]:
  subprocess.run(['scp','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','-O',str(source),host+':'+root.replace('\\','/')+'/'+name],check=True,timeout=300)
  ps("if((Get-FileHash '"+root+"\\"+name+"').Hash -ne '"+hashlib.sha256(source.read_bytes()).hexdigest()+"'){throw 'input digest'}")
 ps("Expand-Archive '"+root+"\\projection.zip' '"+root+"\\checkpoint'; & '"+root+"\\verify.exe' '"+root+"\\checkpoint';if($LASTEXITCODE -ne 0){throw 'projection verification failed'}")
finally:
 ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt;Write-Output 'fixture retained; lock released'")
