"""Drive the C++ projector against disposable copies of the edited pair."""
from pathlib import Path
import json, sqlite3, shutil, subprocess, sys, zipfile
from contextlib import closing

source,exe,work=map(Path,sys.argv[1:])
work.mkdir()
images={}
for n,width in [('synthetic_user',4),('synthetic_second',3)]:
    core=work/(n+'.sqlite')
    shutil.copyfile(source/n/'data.sqlite',core)
    with closing(sqlite3.connect(core)) as c,c:
        sub,key=c.execute('select account_storage_id,hex(migration_uuid) from store_meta').fetchone()
        c.row_factory=sqlite3.Row
        pin=dict(c.execute('select * from tab_rows where row_kind=3').fetchone())
        anchor=pin['local_id']
        c.execute('delete from tab_rows where row_kind=3')
        for i in range(width):
            row=pin.copy()
            row.update(local_id=anchor if not i else 'bb000000-0000-4000-8000-00000000000'+str(i),
                       pin_lineage=('cc000000-0000-4000-8000-00000000000'+str(i)).encode(),
                       title='Pane '+str(i), url=f'https://pane{i}.invalid/',local_index=i,
                       split_slot=i,split_anchor=anchor,layout='vertical')
            c.execute('insert into tab_rows values('+','.join('?' for _ in row)+')',list(row.values()))
    def project(label,subject,expected):
        target=work/(n+label+'.sqlite')
        shutil.copyfile(source/'held'/(n+'.template'),target)
        assert subprocess.run([exe,target,core,subject,key]).returncode==expected
        return target
    project('wrong','other',1)
    out=project('valid',sub,0)
    with closing(sqlite3.connect(out)) as d:
        pins=d.execute('select guid,splitPartnerGuid,splitExtraPanes from tab where type=1 order by idx').fetchall()
        assert len(pins)==2 and pins[0][1]==pins[1][0] and pins[1][1]==anchor
        assert json.loads(pins[0][2])==[dict(url=f'https://pane{i}.invalid/',title='Pane '+str(i)) for i in range(2,width)]
    images['user/Phi/users/'+n+'/localDB/LocalStore.sqlite']=out.read_bytes()
    with closing(sqlite3.connect(core)) as d,d:
        d.execute('update tab_rows set local_index=10 where split_slot=2')
    project('broken',sub,1)
    print('PASS',width,'panes, identity refusal, noncontiguous grid refusal')
with zipfile.ZipFile(source/'held/legacy-offline.zip') as src,zipfile.ZipFile(work/'legacy-offline.zip','x',zipfile.ZIP_DEFLATED) as dst:
    for name in src.namelist():
        dst.writestr(name,images.get(name,src.read(name)))
