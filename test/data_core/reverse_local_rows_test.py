"""Verify real synthetic browser edits and process-death safety of held export."""
from pathlib import Path
import hashlib,multiprocessing,os,sqlite3,struct,sys
from reverse_local_rows import project,timestamp
source,template,root=map(Path,sys.argv[1:]);root.mkdir(exist_ok=False)
def hashes():
 return {str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in [source,template,Path(str(source)+'-wal')] if p.exists()}
before=hashes()
result=project(source,template,root/'complete')
c=sqlite3.connect(root/'complete/LocalStore.sqlite')
assert c.execute('pragma integrity_check').fetchone()[0]=='ok'
assert c.execute("select name from space where spaceId='work'").fetchone()[0]=='Production core integration edit'
assert c.execute("select count(*) from tab where title='Production core moved bookmark' and url='https://example.test/migration' and parentGuid in (select bookmarkRootGuid from space where spaceId='work')").fetchone()[0]>=1
assert c.execute("select count(*) from profile where displayName='Production core renamed profile'").fetchone()[0]==1
assert not c.execute('select 1 from tab t where t.parentGuid is not null and not exists(select 1 from tab p where p.guid=t.parentGuid)').fetchone()
assert not c.execute('select 1 from space s where not exists(select 1 from profile p where p.profileId=s.profileId)').fetchone()
c.close()
def crash():
 def interrupt(table):
  if table=='tab':os._exit(77)
 project(source,template,root/'interrupted',interrupt)
p=multiprocessing.get_context("fork").Process(target=crash);p.start();p.join(30);assert not p.is_alive() and p.exitcode==77
assert (root/'interrupted/ONLINE-REJOIN-NOT-AUTHORIZED').exists()
assert not (root/'interrupted/projection-manifest.json').exists()
c=sqlite3.connect(root/'interrupted/LocalStore.sqlite');assert c.execute('pragma integrity_check').fetchone()[0]=='ok';c.close()
try:project(source,template,root/'interrupted')
except ValueError:pass
else:raise AssertionError('overwrote interrupted evidence')
assert timestamp(b'\x01\x03'+struct.pack('>qI',-1,999999999))==0
assert timestamp(b'\x01\x03'+struct.pack('>qI',1,123456789))==1123
assert timestamp(b'\x01\x03'+struct.pack('>qI',1,123500000))==1124
assert timestamp(b'\x01\x03'+struct.pack('>qI',-1,999500000))==-1
assert timestamp(b'\x01\x03'+struct.pack('>qI',1,123999999),'toward_zero')==1123
assert timestamp(b'\x01\x03'+struct.pack('>qI',-1,999500000),'toward_zero')==0
for raw in [b'',b'\x01\x03'+struct.pack('>qI',1,1000000000),b'\x01\x01'+struct.pack('>q',1)+b'\x00']:
 try:timestamp(raw)
 except ValueError:pass
 else:raise AssertionError('malformed timestamp accepted')
assert before==hashes()
print('PASS real browser reverse projection:',result['counts'])
print('PASS active edits, roots/owners, timestamp bounds, process death, held incomplete output, no overwrite and unchanged input hashes')
