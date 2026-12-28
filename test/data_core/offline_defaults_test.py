"""Exercise the production scratch-view guard against stale account defaults."""
import json
import sqlite3
from pathlib import Path

source = (Path(__file__).resolve().parents[2] / 'client/phi_data_core_startup.cc').read_text()
query = source.split('bool CheckOfflineDefaults(', 1)[1].split('R"sql(', 1)[1].split(')sql"', 1)[0]
db = sqlite3.connect(':memory:')
db.executescript("CREATE TABLE space(spaceId TEXT PRIMARY KEY); INSERT INTO space VALUES('work');")


def check(values, expected):
    result = db.execute(query, (json.dumps(values),)).fetchone()
    assert result == (expected,), (values, result)


check({'loginPhase': 6}, True)
check({'defaultSpaceId': 'work'}, True)
check({'defaultSpaceId': 'retired'}, False)
check({'defaultSpaceId': None}, False)
for key in ('spaceThemeIds', 'spaceOverlayOpacities', 'winSpaceSaturations', 'spaceThemePalettes'):
    check({key: {'work': 1}}, True)
    check({key: {'work': 1, 'retired': 2}}, False)
    check({key: []}, False)
db.close()
print('PASS default Space and four per-Space maps, 16 cases')
