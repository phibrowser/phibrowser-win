"""Early synthetic rejoin check. The native projection verifier is still required."""
import json


def field(data, offset, tag):
    if offset >= len(data) or data[offset] != tag:
        raise ValueError('unexpected settings field')
    offset += 1
    length = 0
    for shift in range(0, 35, 7):
        if offset >= len(data):
            raise ValueError('truncated settings length')
        byte = data[offset]
        offset += 1
        length |= (byte & 127) << shift
        if byte < 128:
            end = offset + length
            if end > len(data):
                raise ValueError('truncated settings field')
            return data[offset:end], end
    raise ValueError('oversized settings length')


def varint(n):
    if type(n) is not int or not 0 <= n < 2**63:
        raise ValueError('unsupported setting number')
    result = bytearray()
    while n >= 128:
        result.append(128 | (n & 127))
        n >>= 7
    result.append(n)
    return bytes(result)


def local_value(row):
    if type(row.get('stamp')) is not int or type(row.get('value_kind')) is not int:
        raise ValueError('missing or invalid setting metadata')
    kind = row['value_kind']
    if kind == 1 and row['bool_value'] in (0, 1):
        value = bytes((16, row['bool_value']))
    elif kind == 2:
        value = bytes([32]) + varint(row['integer_value'])
    elif kind == 3:
        raw = row['text_value'].encode()
        value = bytes([26]) + varint(len(raw)) + raw
    else:
        raise ValueError('unsupported setting')
    if value.hex() != row['stamped_signature']:
        raise ValueError('unverified setting signature')
    return (bytes([8]) + varint(row['stamp']) if row['stamp'] else b'') + value


def check_settings_keys(checkpoint, *, sparse_reader=False):
    # The legacy writer publishes every local key on replay. Expanding a
    # sparse server baseline here would disguise an unsolicited commit.
    rows = json.loads((checkpoint/'settings-local.json').read_bytes())
    local = [row['key'] for row in rows]
    wire = (checkpoint/'settings.bin').read_bytes()
    keys = {}
    offset = 0
    while offset < len(wire):
        entry, offset = field(wire, offset, 10)
        key, at = field(entry, 0, 10)
        value, end = field(entry, at, 18)
        key = key.decode('utf-8')
        if not key or key in keys or end != len(entry):
            raise ValueError('ambiguous settings entry')
        keys[key] = value
    if not keys or len(local) != len(set(local)) or not set(keys).issubset(local) or (not sparse_reader and set(local) != set(keys)):
        raise ValueError(f'hold rejoin: server and legacy settings differ ({len(keys)} server, {len(local)} local)')

    # Matching key sets alone cannot prevent an unsolicited legacy commit.
    # Validate both readers against the exact stamped projection.
    for row in rows:
        value = local_value(row)
        if row['key'] in keys:
            if keys[row['key']] != value:
                raise ValueError('server setting differs from local projection')
        elif row['stamp'] != 0:
            raise ValueError('missing stamped setting')
    return set(local) - set(keys)
