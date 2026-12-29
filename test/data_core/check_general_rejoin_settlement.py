"""Read-only final cursor/clock check of a completed synthetic older-browser run."""
import base64,hashlib,subprocess,sys
root=sys.argv[1];assert root.startswith('C:\\phi-cu-general-rejoin-') and all(c.isalnum() or c in ':\\-_' for c in root)
owner='general-settlement-'+hashlib.sha256(root.encode()).hexdigest()[:16]
ssh=['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8','jdxin@192.168.100.170']
def ps(s):
 s="$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"+s
 subprocess.run(ssh+['powershell -NoProfile -EncodedCommand '+base64.b64encode(s.encode('utf-16le')).decode()],check=True,timeout=90)
ps("$f=[IO.File]::Open('C:\\phi-agent-lock.txt',[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read);$w=New-Object IO.StreamWriter($f);$w.WriteLine('"+owner+"');$w.Dispose()")
try:
 ps(r'''
$r='ROOT';if(Get-CimInstance Win32_Process|Where-Object {$_.ExecutablePath -like ($r+'\app\*')}){throw 'writer still running'}
function ReadJson($p){return Get-Content $p -Raw -Encoding UTF8|ConvertFrom-Json}
$floor=ReadJson ($r+'\checkpoint\state.json');$now=ReadJson ($r+'\user\Phi\syncstate\synthetic_user.json')
if([long]$now.'phi.sync.hlcMax' -lt [long]$floor.'phi.sync.hlcMax'){throw 'clock regressed'}
if($now.'phi.sync.entityId' -cne $floor.'phi.sync.entityId' -or [long]$now.'phi.sync.version' -lt [long]$floor.'phi.sync.version'){throw 'settings identity regressed'}
if($now.'phi.sync.lastEntity' -ne $floor.'phi.sync.lastEntity'){throw 'settings unexpectedly changed'}
$base=ReadJson ($r+'\checkpoint\marker.json');$marker=ReadJson ($r+'\user\Phi\users\synthetic_user\sync\marker.json')
if($marker.storeBirthday -cne $base.storeBirthday -or !$marker.marker -or $marker.removalPending){throw 'missing or foreign birthday/marker'}
$local=ReadJson ($r+'\checkpoint\local.json');$keys=ReadJson ($r+'\user\Phi\users\synthetic_user\sync\key_state.json')
$witness=ReadJson ($r+'\user\rollback-browser-witness.json');$edited=$local.spaces.($witness.edit_space)
if(!$edited){throw 'missing edited Space identity'}
foreach($p in $local.profiles.PSObject.Properties){if($keys.'sync.profileGlobalUuids'.($p.Name) -cne $p.Value){throw 'profile mapping changed'}}
foreach($s in $local.spaces.PSObject.Properties){if($s.Name -ne 'default-space' -and $keys.'sync.spaceGlobalUuids'.($s.Name) -cne $s.Value){throw 'Space mapping changed'}}
$oldKeys=ReadJson ($r+'\user\Phi\users\synthetic_user\sync\key_state.json.before-general-rejoin')
if(($keys.'sync.pairingEnrollment'|ConvertTo-Json -Depth 30 -Compress) -cne ($oldKeys.'sync.pairingEnrollment'|ConvertTo-Json -Depth 30 -Compress)){throw 'enrollment identity changed'}
$total=0
foreach($file in @('spaces.json','bookmarks-cursors.json','pins-cursors.json','urlrules-cursors.json')){
 $before=ReadJson ($r+'\checkpoint\'+$file);$after=ReadJson ($r+'\user\Phi\users\synthetic_user\sync\'+$file)
 if(@($before.cursors.PSObject.Properties).Count -ne @($after.cursors.PSObject.Properties).Count){throw 'cursor count changed'}
 if($file -eq 'spaces.json'){
  if($after.drainInProgress -or $after.markerMovedWhileGateShut -or !$after.hasDrainedFullReplay -or !$after.spaceSectionEnabled -or $after.lastDrainedBirthday -cne $marker.storeBirthday){throw 'replay not settled'}
  foreach($kind in @('bookmarks','pins','urlrules')){if($after.replayedKinds -cnotcontains $kind){throw 'incomplete kind replay'}}
 }
 foreach($p in $before.cursors.PSObject.Properties){
  if(@($after.cursors.PSObject.Properties.Name) -cnotcontains $p.Name){throw 'cursor identity case changed'}
  $c=$after.cursors.($p.Name);$total++
  if(!$c -or $c.entityId -cne $p.Value.entityId -or [long]$c.version -lt [long]$p.Value.version){throw 'cursor identity/version regressed'}
  if($c.pendingApply -or $c.pendingProjection -or $c.pendingDelete -or $c.pendingTombstone -or $c.hidden -or $c.parkedForScope){throw 'unsettled cursor'}
  if($p.Value.deletedAtMs){
   # Full replay can refresh the legacy retention timestamp. A regression
   # could expire a deletion early; preserving or extending it is safe.
   if($file -ne 'bookmarks-cursors.json' -or !$c.deletedAtMs -or $c.server -or $c.reconciled -or [long]$c.deletedAtMs -lt [long]$p.Value.deletedAtMs){throw 'terminal bookmark deletion changed'}
  }elseif($c.deletedAtMs -or $c.server -cne $c.reconciled -or !$c.server){throw 'live baseline changed or missing'}
  foreach($field in @('pendingOwnerUuid','pendingPartnerLineage','heldProfileUuid','heldForLocalProfileId','refusedAtMs','purgedAtMs','rekeyRejectRounds')){if($null -ne $c.PSObject.Properties[$field]){throw ('retained unresolved cursor field '+$field)}}
  if([long]$c.deleteRejectRounds -ne 0 -or [long]$c.deleteDecidedAtMs -ne 0 -or $c.ownerUuid -cne $p.Value.ownerUuid){throw 'delete/rekey work or owner changed'}
  if($file -eq 'spaces.json' -and $p.Name -ceq $edited){
   if([long]$c.version -le [long]$p.Value.version -or $c.server -ceq $p.Value.server){throw 'intended edit lacks accepted new baseline'}
  }elseif([long]$c.version -ne [long]$p.Value.version -or $c.server -cne $p.Value.server){throw 'unintended baseline change'}
 }
}
if(!(Test-Path ($r+'\user\ONLINE-REJOIN-NOT-AUTHORIZED'))){throw 'hold missing'}
Write-Output ('PASS stopped older-browser settlement: '+$total+' cursors, only intended Space advanced; settings identity/baseline, marker birthday, all profile mappings, non-regressing HLC and retained hold')
'''.replace('ROOT',root))
finally:ps("if((Get-Content 'C:\\phi-agent-lock.txt' -Raw).Trim() -ne '"+owner+"'){throw 'lock changed'};Remove-Item C:\\phi-agent-lock.txt")
