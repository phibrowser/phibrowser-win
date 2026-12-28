"""Negative checkpoint witnesses. Copies are disposable, source is never edited."""
from pathlib import Path
import sqlite3,sys
from export_rejoin_checkpoint import copy_checkpoint_inputs, fingerprints as source_files, export
source,root=map(Path,sys.argv[1:]);root.mkdir(exist_ok=False)
# SQLite backup can create WAL and SHM even through a read-only connection.
# Run destructive cases and all backup reads against a private snapshot.
original=source
baseline_files=source_files(original)
source=root/'input'
source.mkdir()
copy_checkpoint_inputs(original, source, baseline_files)
cases={
 'uncertain':('data.sqlite','update prepared_batches set status=1 where batch_uuid=(select batch_uuid from prepared_batches limit 1)'),
 'pending':('data.sqlite',"update entity_cursors set pending_outbound=x'00' where kind=2"),
 'wrong-account':('control.sqlite',"update control_meta set account_storage_id='other|account'"),
 'missing-receipt':('data.sqlite','update prepared_batches set response=NULL where status=2'),
 'unknown-envelope':('data.sqlite',"update entity_cursors set server_payload=cast(server_payload || x'7801' as blob),reconciled_payload=cast(reconciled_payload || x'7801' as blob) where kind=2"),
}
for name,(database,sql) in cases.items():
 copy=root/name;copy.mkdir()
 for file in ['data.sqlite','control.sqlite']:
  with sqlite3.connect((source/file).resolve().as_uri()+'?mode=ro',uri=True) as old,sqlite3.connect(copy/file) as new:old.backup(new)
 with sqlite3.connect(copy/database) as db:db.execute(sql)
 try:export(copy,root/(name+'-output'))
 except (AssertionError,ValueError):print('PASS refused',name)
 else:raise AssertionError('accepted '+name)
 if (root/(name+'-output')).exists():assert (root/(name+'-output')/'ONLINE-REJOIN-NOT-AUTHORIZED').exists()
print('PASS 5 unsafe checkpoint states refused; any interrupted output remains held')

assert source_files(original)==baseline_files
