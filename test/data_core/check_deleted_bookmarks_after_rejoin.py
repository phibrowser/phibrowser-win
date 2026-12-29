"""Check a stopped synthetic legacy LocalStore against the desktop witness."""
import json
import sqlite3
import sys
from pathlib import Path

database, witness = map(Path, sys.argv[1:])
row = json.loads(witness.read_text())['result']
with sqlite3.connect(database.resolve().as_uri() + '?mode=ro', uri=True) as db:
    for key in ('deleted', 'deletedChild'):
        assert not db.execute('select 1 from tab where guid=?', (row[key],)).fetchone(), key
    for key in ('source',):
        assert db.execute('select 1 from tab where guid=?', (row[key],)).fetchone(), key
print('PASS deleted folder and child absent; source folder present after older-browser replay')
