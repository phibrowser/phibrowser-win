import json
from pathlib import Path
from tempfile import TemporaryDirectory
from rejoin_settings import check_settings_keys

rows = [
    dict(key='a', value_kind=1, bool_value=1, stamp=0, stamped_signature='1001'),
    dict(key='b', value_kind=1, bool_value=0, stamp=0, stamped_signature='1000'),
]

with TemporaryDirectory() as directory:
    root = Path(directory)
    (root/'settings-local.json').write_text(json.dumps(rows))
    wire = root/'settings.bin'
    a = bytes.fromhex('0a070a016112021001')
    b = bytes.fromhex('0a070a016212021000')
    wire.write_bytes(b+a)
    check_settings_keys(root)
    for bad in (a+a.replace(b'a', b'b'), b+bytes.fromhex('0a090a0161120408011001'), a, b+a+a, b+a[:-1], a+b+b'\x10', b'', a+b'\x0a\x80'):
        wire.write_bytes(bad)
        try:
            check_settings_keys(root)
        except ValueError:
            continue
        raise AssertionError('unsafe settings accepted')
print('PASS complete, changed value, changed stamp, sparse, duplicate, truncated and unknown settings')

with TemporaryDirectory() as directory:
    root = Path(directory)
    (root/'settings.bin').write_bytes(a)
    def verify(candidate):
        (root/'settings-local.json').write_text(json.dumps(candidate))
        return check_settings_keys(root, sparse_reader=True)
    assert verify(rows) == {'b'}
    for index, change in [(1, dict(stamp=1)), (0, dict(stamp=1)),
                          (0, dict(bool_value=0, stamped_signature='1000')),
                          (1, dict(stamped_signature='1001'))]:
        altered = rows.copy()
        altered[index] = dict(rows[index], **change)
        try:
            verify(altered)
        except ValueError:
            continue
        raise AssertionError('accepted inconsistent sparse setting')
print('PASS sparse reader preserves unstamped absence and rejects changed stamps, values and signatures')
