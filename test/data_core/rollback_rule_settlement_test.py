"""Retained Rule publication captures require accepted request-bound evidence.
Use a real closed synthetic Pin/rule account; mutate only new disposable copies.
"""
import hashlib,sqlite3,sys
from pathlib import Path
from export_rejoin_checkpoint import export
source,root=map(Path,sys.argv[1:]);root.mkdir(exist_ok=False)
def hashes():return {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in source.iterdir() if p.name in ('data.sqlite','data.sqlite-wal','control.sqlite','control.sqlite-wal')}
before=hashes();export(source,root/'accepted')
cases={
 'capture-digest': ["update lifecycle_journals set decision_digest=zeroblob(32) where kind=15"],
 'capture-target': ["update lifecycle_journals set target_identity=zeroblob(16) where kind=15"],
 'missing-request': ["delete from prepared_batches where batch_uuid in (select target_identity from lifecycle_journals where kind=15)"],
 'receipt-corrupt': ["update prepared_batches set response=x'00' where batch_uuid in (select target_identity from lifecycle_journals where kind=15)"],
 'unknown-dispatch': ["update prepared_batches set status=1,response=NULL,processed_attempt=NULL where batch_uuid in (select target_identity from lifecycle_journals where kind=15)","update prepared_commits set status=0 where batch_uuid in (select target_identity from lifecycle_journals where kind=15)"],
 'rule-edit-pending': ["update url_rules set pending_local_edit=1"],
 'pin-owner-pending': ["update entity_cursors set pending_owner_uuid=owner_uuid where kind=4"],
 'rule-replay-pending': ["update kind_sync_state set replay_required=1 where kind=5"],
 'acceptance-replay-required': ["update sync_state set inbound_acceptance_version=0"],
 'acceptance-version-unknown': ["update sync_state set inbound_acceptance_version=2"],
}
for name,statements in cases.items():
 copy=root/name;copy.mkdir()
 for file in ('data.sqlite','control.sqlite'):
  with sqlite3.connect((source/file).resolve().as_uri()+'?mode=ro',uri=True) as old,sqlite3.connect(copy/file) as new:old.backup(new)
 with sqlite3.connect(copy/'data.sqlite') as db:
  for sql in statements:assert db.execute(sql).rowcount>0
 try:export(copy,root/(name+'-output'))
 except (AssertionError,ValueError):print('PASS refused',name)
 else:raise AssertionError('accepted '+name)
 assert not (root/(name+'-output')/'checkpoint-manifest.json').exists()
assert hashes()==before
print('PASS real accepted Pin/rule checkpoint and ten unsafe publication/replay states; no original database or WAL changed')
