#!/usr/bin/env python3
"""Synthetic-only core->legacy sync checkpoint witness. NOT a rollback installer.
Reads a disposable closed-core copy. Preserves the source, pins both SQLite
files, retains Profile payloads outside the older engine, and refuses uncertain
requests, pending cursor work or unsupported kinds. Never releases a rejoin hold.
Usage: export_rejoin_checkpoint.py CORE_WORK_COPY NEW_OUTPUT
"""
from pathlib import Path
import shutil, tempfile
import base64,hashlib,json,sqlite3,sys,os,subprocess,struct
if not __debug__:
    raise RuntimeError('synthetic rollback safety checks require Python assertions')
from reverse_local_rows import timestamp

def unwrap(data, field):
    def varint(at):
        value=0
        for i in range(10):
            assert at<len(data)
            byte=data[at];at+=1;value|=(byte&127)<<(7*i)
            if byte<128:return value,at
        raise ValueError('invalid varint')
    tag,at=varint(0);assert tag==(field<<3)|2
    size,at=varint(at);assert at+size==len(data), 'unknown envelope fields require explicit handling'
    return data[at:]

def sync_directory(path):
    fd=os.open(path,os.O_RDONLY|os.O_DIRECTORY)
    try:os.fsync(fd)
    finally:os.close(fd)

def pin_identity(value):
    # Versioned, length-delimited core key -> legacy lineage:owner key.
    # Refuse ambiguous components rather than collapsing distinct identities.
    assert value[0]==1
    at=1
    def take():
        nonlocal at
        n=struct.unpack('>I',value[at:at+4])[0];at+=4
        result=value[at:at+n].decode();at+=n
        assert result and ':' not in result and '\0' not in result
        return result
    lineage=take();kind=value[at];at+=1;assert kind in (0,1,2)
    owner='app' if kind==0 else take()
    assert at==len(value) and (kind==0 or owner!='app')
    assert lineage==lineage.lower(), 'legacy Pin identity case-fold would change identity'
    return lineage+':'+owner

def copy_checkpoint_inputs(source, work, before):
    """Copy closed databases and WALs into a fresh private directory."""
    assert not any(work.iterdir()), 'snapshot destination occupied'
    for name, expected in before.items():
        if expected is not None:
            shutil.copyfile(source/name, work/name, follow_symlinks=False)
    assert fingerprints(work) == before == fingerprints(source), 'unstable closed copy'


def export(source,out,verifier=None,interrupt=None,*,expected_account='synthetic|user'):
    if expected_account not in ('synthetic|user','synthetic|second'):
        raise ValueError('unreviewed account')
    assert source.is_dir() and not out.exists()
    source=source.resolve();out=out.resolve()
    assert source not in out.parents and out not in source.parents
    # A read-only SQLite open can still create an empty WAL or update SHM.
    # Rebuild SHM privately from an exact copy, including every WAL frame.
    before = fingerprints(source)
    with tempfile.TemporaryDirectory(dir=out.parent, prefix='.checkpoint-') as temp:
        work = Path(temp)
        copy_checkpoint_inputs(source, work, before)
        _export(work, out, verifier, interrupt, source, before, expected_account)


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def fingerprints(root):
    files = {}
    for db in ('data.sqlite', 'control.sqlite'):
        journal = root/(db+'-journal')
        assert not journal.exists() and not journal.is_symlink(), 'unresolved rollback journal'
        for name in (db, db+'-wal'):
            path = root/name
            assert not path.is_symlink(), 'unexpected database link'
            files[name] = digest(path) if path.exists() else None
        assert files[db] is not None, 'missing database'
    return files


def _export(source, out, verifier, interrupt, original, before, expected_account):
    def open_db(name):
        db=sqlite3.connect((source/name).resolve().as_uri()+'?mode=ro',uri=True)
        db.row_factory=sqlite3.Row
        assert db.execute('pragma integrity_check').fetchone()[0]=='ok'
        return db
    data=open_db('data.sqlite');control=open_db('control.sqlite')
    meta=data.execute('select * from store_meta').fetchone();clock=control.execute('select * from control_meta').fetchone()
    assert meta['account_storage_id']==expected_account and clock['account_storage_id']==meta['account_storage_id']
    assert meta['schema_version']==meta['minimum_reader']==clock['data_schema']==13 and clock['store_uuid']==meta['store_uuid'] and clock['high_water']>=0
    assert meta['backend_identity']==clock['backend_identity']=='http://127.0.0.1:18089'
    assert meta['state']==clock['authority_kind']==1 and meta['activation_sequence']==clock['activation_sequence']
    assert clock['format_version']==clock['minimum_reader']==1
    verifier=Path(verifier or Path(__file__).resolve().parents[2]/'out/data-core-migration/core-source/target/debug/examples/rollback_settlement')
    assert verifier.is_file(), 'build the typed settlement verifier first'
    checked=subprocess.run([str(verifier.resolve()),str(source)],capture_output=True,text=True)
    assert checked.returncode==0, checked.stderr.strip()
    settlement=json.loads(checked.stdout)
    assert settlement['typed_settlement_verified'] and int(settlement['high_water'])==clock['high_water']
    # Kind-15 immutable captures are accepted only by the typed verifier above,
    # which binds their exact root request and fully accepted server receipt.
    assert not data.execute('select 1 from lifecycle_journals where not ((kind in (5,6,15,20,21)) or (kind in (11,12) and stage=3) or (kind=41 and stage=5))').fetchone(), 'unsettled or unreviewed lifecycle operation'
    # The typed verifier binds dispositions 2/7 to exact accepted bookmark
    # deletion receipts. Other unresolved arrivals remain held.
    assert not data.execute('select 1 from unreadable_arrivals where disposition not in (1,2,4,6,7,10)').fetchone(), 'unresolved remote arrival'
    for table in ['live_rejections','unmatched_tombstones','pin_identity_repairs']:
        assert not data.execute('select 1 from '+table).fetchone(), 'retained unresolved work: '+table
    for table,column in [('profile_local_state','intent'),('space_local_state','intent'),('setting_values','pending_intent'),('setting_values','held_remote')]:
        assert not data.execute('select 1 from '+table+' where '+column+' is not null').fetchone(), 'pending local or held intent'

    assert not data.execute('select 1 from prepared_batches where status not in (2,4,6,7)').fetchone(), 'uncertain or unpublished request'
    assert not data.execute('select 1 from prepared_batches where (status=2 and (response is null or processed_attempt is null)) or (status=4 and response is null)').fetchone(), 'missing settlement evidence'
    # SupersededByPull has a typed pull proof, not a commit ACK or processed
    # attempt. Independently require every old CAS identity to be permanently
    # fenced by a newer version of that exact server entity in this birthday.
    for old in data.execute('select c.* from prepared_commits c join prepared_batches b using(batch_uuid) where b.status=4'):
        current=data.execute('select * from entity_cursors where kind=? and identity=?',(old['kind'],old['identity'])).fetchone()
        assert current and old['base_server_id'] and current['server_id']==old['base_server_id'] and current['server_version']>old['base_server_version'], 'unproven superseded request'
    sync=data.execute('select * from sync_state').fetchone()
    assert not sync['reconfiguration_required'] and not sync['replay_in_progress'] and not sync['cursor_loss'] and sync['full_replay_complete']
    # The generated legacy table asserts version 1 below. An older source
    # still needs acceptance replay; a newer version has unknown semantics.
    # Neither may be relabeled as a completed version-1 replay.
    assert sync['inbound_acceptance_version']==1, 'unverified inbound acceptance version'
    rows=list(data.execute('select * from entity_cursors order by kind,identity'))
    assert {r['kind'] for r in rows}<={1,2,3,4,5,6}, 'unsupported cursor kind'
    kinds={r['kind']:r for r in data.execute('select * from kind_sync_state')}
    assert set(kinds)=={1,2,3,4,5,6}
    for k in kinds.values():
        assert k['enabled'] and not any(k[f] for f in ['replay_required','marker_moved_while_gated','cursor_loss'])
        assert k['last_drained_birthday']==sync['birthday'] and k['last_enrollment_token']==sync['enrollment_token']
    for r in rows:
        assert r['server_id'] and r['server_version']>0
        if r['deleted_at_ms'] is not None:
            # Typed receipt verification above is required; never infer a
            # terminal deletion merely from a null payload or a timestamp.
            assert r['kind']==3 and r['deleted_at_ms']>0 and r['local_claim'] is None and r['server_payload'] is None and r['reconciled_payload'] is None
        else:
            assert r['server_provenance']==3 and r['reconciled_provenance']==3
            assert r['server_payload']==r['reconciled_payload'] and r['server_payload']
        assert not any(r[k] is not None for k in ['pending_inbound','pending_outbound','pending_owner_uuid','pending_partner_lineage','held_global_profile','held_local_profile'])
        assert not any(r[k] for k in ['pending_tombstone','pending_delete','hidden','refused','purged','deleted_before_publish'])
    profiles={r[0]:r[1].decode() for r in data.execute('select local_id,global_uuid from profile_mappings')}
    spaces={r[0]:r[1].decode() for r in data.execute('select local_ref_id,global_uuid from space_mappings where local_ref_kind=1')}
    assert len(set(profiles.values()))==len(profiles) and len(set(spaces.values()))==len(spaces)
    assert set(profiles)=={r[0] for r in data.execute('select local_id from profiles where availability=0')}
    assert len(profiles)==sum(r['kind']==6 for r in rows), 'unmapped Profile metadata'
    assert len(spaces)+1==sum(r['kind']==2 for r in rows), 'unmapped Space metadata'
    spaces['default-space']='default-space'
    # Every local row must still match the independently decoded cursor in the
    # Windows witness; the local intent bytes are retained in the core backup.
    local=[dict(r) for r in data.execute('select local_id,profile_id,name,color_hex,icon_name,sort_order from spaces order by display_order,local_id')]
    settings=[r for r in rows if r['kind']==1];assert len(settings)==1
    setting=settings[0];baseline=unwrap(setting['server_payload'],1)
    marker={'formatVersion':1,'marker':base64.b64encode(sync['marker']).decode(),'storeBirthday':sync['birthday']}
    state={'phi.sync.hlcMax':str(clock['high_water']),'phi.sync.wallClockOffsetMs':str(clock['wall_offset']),'phi.sync.entityId':setting['server_id'],'phi.sync.version':str(setting['server_version']),'phi.sync.hasAdopted':'1','phi.sync.lastEntity':baseline.hex(),'phi.sync.tombstoneRounds':'0'}
    cursors={}
    for r in rows:
        if r['kind']==2:
            payload=base64.b64encode(unwrap(r['server_payload'],2)).decode()
            cursors[r['identity'].decode()]={'entityId':r['server_id'],'version':str(r['server_version']),'reconciled':payload,'server':payload,'pendingDelete':False,'pendingTombstone':False,'hidden':False,'deleteRejectRounds':0}
    table={'formatVersion':2,'inboundAcceptanceVersion':1,'cursors':cursors,'hasDrainedFullReplay':True,'spaceSectionEnabled':True,'hadRecords':True,'didReplayForEmptyTable':True,'lastDrainedBirthday':sync['birthday'],'replayedKinds':[]}
    out.mkdir()
    (out/'ONLINE-REJOIN-NOT-AUTHORIZED').write_text('Synthetic checkpoint only. Original backups, native profiles, full local rows and held/unreadable work still require complete rollback verification.\n')
    with (out/'ONLINE-REJOIN-NOT-AUTHORIZED').open('rb') as f:os.fsync(f.fileno())
    sync_directory(out);sync_directory(out.parent)
    def write(name,value):
        with (out/name).open('x') as f:
            json.dump(value,f,ensure_ascii=False,indent=2);f.flush();os.fsync(f.fileno())
        if interrupt:interrupt(name)
    for kind,prefix in [(3,'bookmarks'),(4,'pins'),(5,'urlRules')]:
        table[prefix+'HadRecords']=bool(kinds[kind]['had_records'])
        table[prefix+'ReplayedForEmptyTable']=bool(kinds[kind]['replayed_for_empty'])
    table['replayedKinds']=['bookmarks','pins','urlrules']
    write('marker.json',marker);write('state.json',state);write('spaces.json',table)
    for kind,file in [(3,'bookmarks-cursors.json'),(4,'pins-cursors.json'),(5,'urlrules-cursors.json')]:
        owned={}
        for r in rows:
            if r['kind']!=kind:continue
            identity=pin_identity(r['identity']) if kind==4 else r['identity'].decode()
            assert identity not in owned, 'legacy identity collision'
            owned[identity]={'entityId':r['server_id'],'version':str(r['server_version']),'pendingDelete':False,'pendingTombstone':False,'deleteDecidedAtMs':'0','deleteRejectRounds':0}
            if r['deleted_at_ms'] is not None:
                owned[identity]['deletedAtMs']=str(r['deleted_at_ms'])
            else:
                unwrap(r['server_payload'],kind) # prove a single known envelope
                payload=base64.b64encode(r['server_payload']).decode() # owned tables retain the envelope
                owned[identity].update(server=payload,reconciled=payload)
            if r['owner_uuid'] is not None:owned[identity]['ownerUuid']=r['owner_uuid'].decode()
        write(file,{'formatVersion':1,'cursors':owned})
    # Read local values independently of their cursor payloads. The Windows
    # witness uses its real legacy projection functions to compare them.
    preferences={}
    for r in data.execute('select * from space_preferences'):
        entry=preferences.setdefault(r['space_id'],{})
        if r['key']=='theme':entry['theme']=r['text_value']
        elif r['key'] in ('opacity.light','opacity.dark'):
            assert r['raw_number'][:2]==b'\x01\x02' and len(r['raw_number'])==10
            entry[r['key']]=struct.unpack('>d',r['raw_number'][2:])[0]
        else:raise AssertionError('unmapped local Space presentation: '+r['key'])
    write('space-preferences.json',preferences)
    write('settings-local.json',[{**dict(r),'raw_value':None,'pending_intent':None,'held_remote':None,'stand_in':r['stand_in'].hex() if r['stand_in'] else None,'stamped_signature':r['stamped_signature'].hex()} for r in data.execute('select * from setting_values')])

    write('local.json',{'profiles':profiles,'spaces':spaces,'rows':local})
    (out/'settings.bin').write_bytes(baseline)
    for r in rows:
        if r['kind']==6:(out/('retained-profile-'+r['identity'].decode()+'.bin')).write_bytes(r['server_payload'])
    data.close();control.close()
    assert before==fingerprints(original), 'source changed (including newly created or removed WAL)'
    write('checkpoint-manifest.pending',{'source':before,'store':meta['store_uuid'].hex(),'account':meta['account_storage_id'],'counts':{str(k):sum(r['kind']==k for r in rows) for k in range(1,7)},'deleted_bookmarks':sum(r['kind']==3 and r['deleted_at_ms'] is not None for r in rows),'settlement':settlement,'verifier_sha256':digest(verifier),'hlc_floor':str(clock['high_water']),'production_rejoin_allowed':False,'files':{p.name:digest(p) for p in out.iterdir()}})
    for p in out.iterdir():
        with p.open('rb') as f:os.fsync(f.fileno())
    os.rename(out/'checkpoint-manifest.pending',out/'checkpoint-manifest.json')
    sync_directory(out)
    print('Prepared synthetic legacy checkpoint with current identities, cursor provenance, birthday and HLC floor; production rejoin remains held')
if __name__=='__main__':export(*map(Path,sys.argv[1:]))
