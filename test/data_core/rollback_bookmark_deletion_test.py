"""Validate accepted synthetic bookmark deaths and reject damaged evidence.

Arguments: CLOSED_CORE NEW_TEST_DIRECTORY VERIFIER. All mutations are made to
new SQLite backups; the input and its WALs are never changed.
"""
import hashlib
import sqlite3
import subprocess
import sys
from pathlib import Path

source, root, verifier = map(Path, sys.argv[1:])
root.mkdir()
names = ('data.sqlite', 'control.sqlite', 'data.sqlite-wal', 'control.sqlite-wal')
def fingerprints():
    return {n: hashlib.sha256((source / n).read_bytes()).hexdigest()
            if (source / n).exists() else None for n in names}
before = fingerprints()
cases = {
    'terminal-server': "update unreadable_arrivals set server_id='wrong' where disposition=7",
    'terminal-version': 'update unreadable_arrivals set server_version=server_version+1 where disposition=7',
    'terminal-reason': 'update unreadable_arrivals set reason=4 where disposition=7',
    'terminal-birthday': "update unreadable_arrivals set birthday='wrong' where disposition=7",
    'superseded-version': 'update unreadable_arrivals set resolved_by_version=resolved_by_version+1 where disposition=2',
    'superseded-kind': 'update unreadable_arrivals set inferred_kind=4 where disposition=2',
    'deleted-cursor-version': 'update entity_cursors set server_version=server_version+1 where kind=3 and deleted_at_ms is not null',
    'missing-capture': 'delete from lifecycle_journals where kind=21',
    'unsettled-arrival': 'update unreadable_arrivals set disposition=0 where disposition=7',
    'unbound-terminal': None,
}
def run(path):
    return subprocess.run([str(verifier.resolve()), str(path.resolve())],
                          capture_output=True, text=True)
assert run(source).returncode == 0, 'source must be accepted first'
for name, sql in cases.items():
    copy = root / name
    copy.mkdir()
    for file in ('data.sqlite', 'control.sqlite'):
        with sqlite3.connect((source / file).resolve().as_uri() + '?mode=ro', uri=True) as old, sqlite3.connect(copy / file) as new:
            old.backup(new)
    with sqlite3.connect(copy / 'data.sqlite') as db:
        if sql is None:
            columns = [r[1] for r in db.execute('pragma table_info(entity_cursors)')]
            selection = ["cast('unbound-terminal' as blob)" if c == 'identity' else '"'+c+'"' for c in columns]
            sql = 'insert into entity_cursors (' + ','.join('"'+c+'"' for c in columns) + ') select ' + ','.join(selection) + ' from entity_cursors where kind=3 and deleted_at_ms is not null limit 1'
        assert db.execute(sql).rowcount > 0, name
    assert run(copy).returncode != 0, 'accepted damaged evidence: ' + name
    print('PASS refused', name)
assert fingerprints() == before, 'source changed'
print('PASS accepted real terminal bookmark deletions; ten corrupt variants refused; source unchanged')
