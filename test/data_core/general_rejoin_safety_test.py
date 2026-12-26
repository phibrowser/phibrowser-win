"""Actual v9 settlement, malformed receipt and interruption tests; source read-only."""
import hashlib,multiprocessing,os,sqlite3,sys
from pathlib import Path
from export_rejoin_checkpoint import export,pin_identity
source,root=map(Path,sys.argv[1:]);root.mkdir(exist_ok=False)
def fingerprints():return {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in source.iterdir() if p.name in ('data.sqlite','data.sqlite-wal','control.sqlite','control.sqlite-wal')}
before=fingerprints()
cases={
 # Native effect history differs with profile operations and compaction. Pick
 # an actually retained terminal effect; require a changed row below so this
 # cannot silently pass without exercising the settlement validator.
 'native-response-missing':('data.sqlite','update host_effects set response=NULL where effect_uuid=(select effect_uuid from host_effects limit 1)'),
 'native-body-corrupt':('data.sqlite',"update host_effects set request=x'00' where effect_uuid=(select effect_uuid from host_effects limit 1)"),
 'native-incomplete':('data.sqlite','update host_effects set stage=1 where effect_uuid=(select effect_uuid from host_effects limit 1)'),
 'lifecycle-incomplete':('data.sqlite','update lifecycle_journals set stage=1 where kind=41'),
 'unresolved-arrival':('data.sqlite','update unreadable_arrivals set disposition=0 where disposition=6'),
 'wrong-backend':('control.sqlite',"update control_meta set backend_identity='http://elsewhere.invalid'"),
 'wrong-activation':('control.sqlite','update control_meta set activation_sequence=99'),
 'wrong-incarnation':('control.sqlite',"update control_meta set store_uuid=zeroblob(16)"),
 'clock-regression':('control.sqlite','update control_meta set high_water=0'),
 'kind-replay-pending':('data.sqlite','update kind_sync_state set replay_required=1 where kind=3'),
}
for name,(database,sql) in cases.items():
 copy=root/name;copy.mkdir()
 for file in ['data.sqlite','control.sqlite']:
  with sqlite3.connect((source/file).resolve().as_uri()+'?mode=ro',uri=True) as old,sqlite3.connect(copy/file) as new:old.backup(new)
 with sqlite3.connect(copy/database) as db:
  assert db.execute(sql).rowcount>0
 try:export(copy,root/(name+'-output'))
 except (AssertionError,ValueError):print('PASS refused',name)
 else:raise AssertionError('accepted '+name)
def crash():
 def interrupt(name):
  if name=='spaces.json':os._exit(77)
 export(source,root/'interrupted-output',interrupt=interrupt)
p=multiprocessing.get_context('fork').Process(target=crash);p.start();p.join(30);assert not p.is_alive() and p.exitcode==77
assert (root/'interrupted-output/ONLINE-REJOIN-NOT-AUTHORIZED').exists() and not (root/'interrupted-output/checkpoint-manifest.json').exists()
try:export(source,root/'interrupted-output')
except AssertionError:pass
else:raise AssertionError('overwrote held incomplete checkpoint')
for raw in [b'',b'\x02',b'\x01\0\0\0\x03ABC\x00',b'\x01\0\0\0\x03a:b\x00']:
 try:pin_identity(raw)
 except (AssertionError,ValueError,IndexError):pass
 else:raise AssertionError('accepted invalid/ambiguous Pin identity')
assert before==fingerprints()
print('PASS 10 unsafe native/lifecycle/cursor/identity/clock states refused; process death stays held, no overwrite, original database/WAL hashes unchanged')
