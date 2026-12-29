"""Project stopped synthetic local edits onto an independently held legacy image."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import shutil

from reverse_local_rows import project
from shared_rejoin import digest, SUBJECTS


def closed(path):
    if any(Path(str(path)+suffix).exists() for suffix in ('-wal','-journal','-shm')):
        raise ValueError('checkpoint and close the source first')
    return sqlite3.connect(path.resolve().as_uri()+'?mode=ro&immutable=1',uri=True)


def snapshot(original, dest, expected):
    # Replay only a verified WAL on a private copy. Never open the evidence
    # tree through SQLite or trust a cached shared-memory index.
    for suffix in ('','-wal'):
        path = Path(str(original)+suffix)
        signature = expected['data.sqlite'+suffix]
        if signature is None:
            if path.exists():
                raise ValueError('unexpected WAL')
            continue
        target = Path(str(dest)+suffix)
        shutil.copyfile(path, target)
        if digest(target)!=signature:
            raise ValueError('wrong baseline')
    if Path(str(original)+'-journal').exists():
        raise ValueError('unsettled source')
    with closing(sqlite3.connect(dest)) as db:
        busy,frames,applied = db.execute('PRAGMA wal_checkpoint(TRUNCATE)').fetchone()
        if busy or frames!=applied or db.execute('PRAGMA integrity_check').fetchall()!=[('ok',)]:
            raise ValueError('invalid baseline')


def local_rows(pair, edits, output, archive, folder):
    """Allow local row changes only. Keep both original and edited stores outside the image."""
    manifest = json.loads(archive.read(folder+'/checkpoint-manifest.json'))
    original = pair/(folder+'-input')/'data.sqlite'
    source = edits/folder/'data.sqlite'
    before = digest(source)
    baseline = output/(folder+'.baseline')
    snapshot(original,baseline,manifest['source'])
    template = output/(folder+'.template')
    template.write_bytes(archive.read(folder+'/LocalStore.sqlite'))
    with closing(closed(baseline)) as old, closing(closed(source)) as db:
        def rows(connection, query):
            return connection.execute(query).fetchall()
        identity = 'SELECT store_uuid,backend_identity,account_storage_id,schema_version,minimum_reader,migration_uuid,imported_manifest_digest,hash_format,activation_sequence,state FROM store_meta'
        meta = rows(db,identity)
        if (meta != rows(old,identity) or len(meta)!=1 or meta[0][0].hex()!=manifest['store']
                or meta[0][2]!=SUBJECTS[folder]):
            raise ValueError('changed account or activation')
        revision = 'SELECT view_revision,storage_commit_sequence FROM store_meta'
        if any(x<y for x,y in zip(rows(db,revision)[0],rows(old,revision)[0])):
            raise ValueError('older store')
        schema = "SELECT name, sql FROM sqlite_master WHERE type='table' ORDER BY name"
        if rows(old,schema)!=rows(db,schema):
            raise ValueError('changed schema')
        local = {'store_meta','spaces','tab_rows','tab_assets','bookmark_roots','url_rules',
                 'allocator_state','command_receipts'}
        for table,_ in rows(old,schema):
            if table in local:
                continue
            query = 'SELECT * FROM "'+table.replace('"','""')+'"'
            if rows(db,query)!=rows(old,query):
                raise ValueError('requires separate reconciliation of '+table)
        if rows(db,'SELECT 1 FROM tab_rows WHERE row_kind NOT IN (1,2,3) OR content_intent IS NOT NULL OR (row_kind=3 AND source_type!=1)'):
            raise ValueError('unsupported tab row')
        if rows(db,'PRAGMA foreign_key_check'):
            raise ValueError('orphaned row')
        for kind, owner, profile, space_kind, space, dormant in rows(db,
                'SELECT pin_owner_kind,pin_owner_id,profile_id,space_ref_kind,space_id,pin_dormant FROM tab_rows WHERE row_kind=3'):
            scope = rows(db,'SELECT actual_pin_scope FROM data_settings')[0][0]
            expected = ('',None,None,None) if kind==0 else (
                (profile,profile,None,None) if kind==1 else
                ('default-space' if space_kind==0 else space,profile,space_kind,space))
            if (dormant or kind!=scope or (owner,profile,space_kind,space)!=expected
                    or (kind and not profile) or (kind==2 and space_kind not in (0,1))):
                raise ValueError('unresolved Pin owner')
            if kind==2 and space_kind==1 and not db.execute(
                    'SELECT 1 FROM spaces WHERE local_id=? AND profile_id=?',(space,profile)).fetchone():
                raise ValueError('wrong Space profile')
    dest = output/(folder+'-edited')
    result = project(source,template,dest,expected_account=SUBJECTS[folder])
    if digest(source)!=before or result['source'][str(source.resolve())]!=before:
        raise ValueError('source changed')
    return (dest/'LocalStore.sqlite').read_bytes()
