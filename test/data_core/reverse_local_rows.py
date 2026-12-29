#!/usr/bin/env python3
"""Held core -> Windows LocalStore projection. Never modifies a live tree.
Only a local-row export: native profile compatibility, settings, cursor receipts
and online rejoin must be verified separately. An interrupted output stays held.
"""
import hashlib,json,os,sqlite3,struct
from pathlib import Path
if not __debug__:
    raise RuntimeError('synthetic rollback safety checks require Python assertions')

def timestamp(value,rounding="nearest"):
    if rounding not in ("nearest","toward_zero"):raise ValueError("unknown timestamp rounding")
    if value is None:return None
    if len(value)==10 and value[:2]==b'\x01\x01':return struct.unpack('>q',value[2:])[0]
    if len(value)==14 and value[:2]==b'\x01\x03':
        seconds,nanos=struct.unpack('>qI',value[2:])
        if nanos>=1000000000:raise ValueError('invalid nanoseconds')
        total=seconds*1000000000+nanos
        millis=((abs(total)+(500000 if rounding=="nearest" else 0))//1000000)*(1 if total>=0 else -1)
        if not -(1<<63)<=millis<(1<<63):raise ValueError('timestamp outside Windows range')
        return millis
    raise ValueError('timestamp is not representable in Windows')

def text(value):return None if value is None else bytes(value).decode('utf-8',errors='strict')

def project(source,template,destination,interrupt=None,*,expected_account='synthetic|user'):
    if expected_account not in ('synthetic|user','synthetic|second'):
        raise ValueError('unreviewed account')
    source,template,destination=map(lambda p:Path(p).resolve(),(source,template,destination))
    if destination.exists() or any(p==destination or destination in p.parents for p in (source,template)):
        raise ValueError('output must be new and disjoint from inputs')
    def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
    inputs=[source,template]+[Path(str(p)+'-wal') for p in (source,template)]
    def fingerprints():return {str(p):digest(p) if p.exists() else None for p in inputs}
    before=fingerprints()
    def read(p):
        # Closed evidence with no WAL must not acquire new sidecar files.
        # An existing WAL must always be read, including uncheckpointed rows.
        if Path(str(p)+'-journal').exists():raise ValueError('unsettled journal')
        query='?mode=ro' if Path(str(p)+'-wal').exists() else '?mode=ro&immutable=1'
        c=sqlite3.connect(p.as_uri()+query,uri=True);c.row_factory=sqlite3.Row
        if c.execute('pragma integrity_check').fetchone()[0]!='ok':raise ValueError('invalid input database')
        return c
    core=read(source);old=read(template)
    meta=core.execute('select * from store_meta').fetchone()
    if meta['schema_version']!=13 or meta['account_storage_id']!=expected_account:raise ValueError('unvalidated source')
    tables={'profile','space','tab','space_url_rule','browser_data_settings'}
    if {r[0] for r in old.execute("select name from sqlite_master where type='table'")}!=tables:raise ValueError('unreviewed legacy schema')
    # Build every row before publishing even a held output. Unknown structures
    # must be explicitly mapped, never discarded or replaced with defaults.
    roots=list(core.execute('select * from bookmark_roots'))
    default_roots={r['profile_id']:r['root_id'] for r in roots if r['space_ref_kind']==0}
    space_roots={r['space_ref_id']:r['root_id'] for r in roots if r['space_ref_kind']==1}
    mapped={t:[] for t in tables}
    for r in core.execute('select * from profiles'):
        mapped['profile'].append(dict(profileId=r['local_id'],guid=r['guid'],displayName=r['display_name'],bookmarkRootGuid=default_roots.get(r['local_id']),syncId=text(r['sync_uuid']),createdDate=timestamp(r['created_at'],"toward_zero")))
    for r in core.execute('select * from spaces'):
        if r['visibility']!=0:raise ValueError('hidden Space requires rollback policy')
        mapped['space'].append(dict(spaceId=r['local_id'],profileId=r['profile_id'],name=r['name'],colorHex=r['color_hex'],iconName=r['icon_name'],sortOrder=r['sort_order'],createdDate=timestamp(r['created_at'],"toward_zero"),updatedDate=timestamp(r['updated_at'],"toward_zero"),bookmarkRootGuid=space_roots.get(r['local_id'])))
    assets={(r['tab_id'],r['pane']):r for r in core.execute('select * from tab_assets')}
    fields={'local_id':'guid','source_type':'type','title':'title','url':'url','override_title':'overrideTitle','local_index':'idx','source':'source','icon':'icon','is_opened':'isOpenned','created_by_chromium':'isCreatedByChromium','needs_metadata':'needUpdateMetaData','profile_id':'profileId','secondary_url':'secondaryUrl','secondary_title':'secondaryTitle','layout':'layout','split_partner':'splitPartnerGuid','pin_dormant':'isPinnedTabDormant','parent_id':'parentGuid'}
    for r in core.execute('select * from tab_rows'):
        if r['split_anchor'] is not None:raise ValueError('multi-row Pin grid requires identity-preserving mapping')
        row={v:r[k] for k,v in fields.items()}
        row['spaceId']='default-space' if r['space_ref_kind']==0 else r['space_id']
        for k,v in [('created_at','createdDate'),('updated_at','updatedDate'),('last_seen','lastSeen'),('content_edited_at','contentUpdatedDate'),('location_edited_at','locationUpdatedDate')]:row[v]=timestamp(r[k])
        row['syncId']=text(r['sync_uuid']);row['pinLineageId']=text(r['pin_lineage'])
        panes=[dict(url=r['pane'+str(i)+'_url'],title=r['pane'+str(i)+'_title']) for i in (3,4) if r['pane'+str(i)+'_url'] is not None]
        row['splitExtraPanes']=json.dumps(panes,ensure_ascii=False) if panes else None
        for pane,prefix in [(0,'favicon'),(1,'secondaryFavicon')]:
            asset=assets.pop((r['local_id'],pane),None)
            if asset is not None and asset['format']!=1:raise ValueError('encoded asset needs explicit Windows image conversion')
            row[prefix]=asset['bytes'] if asset else None
            row[prefix+'Width']=asset['width'] if asset else 0;row[prefix+'Height']=asset['height'] if asset else 0
        mapped['tab'].append(row)
    if assets:raise ValueError('orphaned image assets')
    for r in core.execute('select * from url_rules'):
        target={0:'default-space',1:r['space_id'],2:'__phi_kiosk__',3:'space.incognito'}[r['target_kind']]
        mapped['space_url_rule'].append(dict(id=r['local_id'],spaceId=target,host=r['host'],pathPrefix=r['path_prefix'],askBeforeRouting=r['ask'],sortOrder=r['sort_order'],createdDate=timestamp(r['created_at']),syncId=text(r['sync_uuid']),contentUpdatedDate=timestamp(r['content_edited_at']),targetUpdatedDate=timestamp(r['target_edited_at']),deletedDate=timestamp(r['deleted_at']),pendingLocalEdit=r['pending_local_edit'],mergePartnerSyncId=text(r['merge_partner_uuid'])))
    scope=core.execute('select * from data_settings').fetchone()
    if scope['pending_scope_operation'] is not None or scope['actual_pin_scope']!=scope['desired_pin_scope']:raise ValueError('Pin scope conversion pending')
    mapped['browser_data_settings']=[dict(id='browser-data-settings',pinnedTabScopeRawValue={0:'app',1:'profile',2:'space'}[scope['actual_pin_scope']])]
    for t,rows in mapped.items():
        columns={r['name'] for r in old.execute('pragma table_info('+t+')')}
        if any(set(r)!=columns for r in rows):raise ValueError('legacy columns not completely mapped: '+t)
    destination.mkdir()
    hold=destination/'ONLINE-REJOIN-NOT-AUTHORIZED';hold.write_text('Local rows only. Retain core/native backups. Do not release for online use.\n')
    with hold.open('rb') as f:os.fsync(f.fileno())
    for directory in (destination,destination.parent):
        fd=os.open(directory,os.O_RDONLY|os.O_DIRECTORY)
        try:os.fsync(fd)
        finally:os.close(fd)
    target=sqlite3.connect(destination/'LocalStore.sqlite');old.backup(target)
    target.execute('pragma synchronous=FULL')
    with target:
        for t,rows in mapped.items():
            target.execute('delete from '+t)
            for row in rows:target.execute('insert into '+t+'('+','.join(row)+') values('+','.join('?' for _ in row)+')',list(row.values()))
            if interrupt:interrupt(t)
    if target.execute('pragma integrity_check').fetchone()[0]!='ok':raise ValueError('output integrity')
    counts={t:target.execute('select count(*) from '+t).fetchone()[0] for t in tables}
    target.close();core.close();old.close()
    if before!=fingerprints():raise ValueError('input changed during export')
    for p in destination.iterdir():
        with p.open('rb') as f:os.fsync(f.fileno())
    manifest=dict(source=before,counts=counts,local_rows_only=True,timestamp_projection="per-kind wire rules: Profile/Space toward zero; bookmark/Pin/rule nearest ties away from zero; original precision retained in source backup",online_rejoin_allowed=False,output_sha256=digest(destination/'LocalStore.sqlite'))
    with (destination/'projection-manifest.pending').open('x') as f:json.dump(manifest,f,indent=2);f.flush();os.fsync(f.fileno())
    os.rename(destination/'projection-manifest.pending',destination/'projection-manifest.json')
    fd=os.open(destination,os.O_RDONLY|os.O_DIRECTORY)
    try:os.fsync(fd)
    finally:os.close(fd)
    return manifest

if __name__=='__main__':
    import sys
    print(json.dumps(project(*sys.argv[1:]),indent=2))
