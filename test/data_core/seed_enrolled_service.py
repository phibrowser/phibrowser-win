#!/usr/bin/env python3
"""Seed a fresh synthetic account with core-generated encrypted envelopes.
Usage: seed_enrolled_service.py PRIVATE_FIXTURE_DIRECTORY PRIVATE_CONTAINER_IP [--dual]
Reads enrolled-envelopes.json beside the fixture directory. Requires a fresh
account and refuses reuse. The recovery envelope is deliberately nonfunctional;
this fixture tests existing device enrollment, not recovery-code enrollment.
Never use real account tokens. Output contains no credentials or envelopes.
"""
import base64
import json
import sys
import urllib.error
import urllib.request
from pathlib import Path

import argparse
parser = argparse.ArgumentParser()
parser.add_argument('root', type=Path)
parser.add_argument('address', nargs='?', default='127.0.0.1')
parser.add_argument('--dual', action='store_true')
args = parser.parse_args()
root = args.root
if not __debug__:
    raise RuntimeError('requires Python assertions')
import ipaddress
address = args.address
assert ipaddress.ip_address(address).is_private
origin = 'http://' + address + (':8080' if address != '127.0.0.1' else ':18089')
tokens = {name: (root / (name + '.jwt')).read_text() for name in ('account', 'other')}

def request(method, path, identity=None, body=None):
    headers = {'Content-Type': 'application/json'}
    if identity:
        headers['Authorization'] = 'Bearer ' + tokens[identity]
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(origin + path, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=10) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()

assert request('GET', '/readyz')[0] == 200
values = json.loads((root.parent/'enrolled-envelopes.json').read_text())
enc = lambda b: base64.b64encode(b).decode()
body = {'recovery_salt': enc(b'synthetic-test-salt'), 'kdf_version':'argon2id-v1', 'kdf_params':{'m':65536,'t':3,'p':4}, 'recovery_ark_envelope':enc(b'not-a-recovery-test')}
assert request('GET', '/keys/v1/account')[0] == 401
for identity in (('account', 'other') if args.dual else ('account',)):
    # The second account must still be empty after enrolling the first.
    assert request('GET', '/keys/v1/account', identity)[0] == 404
    assert request('PUT','/keys/v1/account',identity,body)[0] == 200
    assert request('POST','/keys/v1/devices',identity,{'device_key_id':'qqj_9wO1CyKX9PbhNQj3JA','public_key':enc(bytes.fromhex(values['public'])),'ark_envelope':enc(bytes.fromhex(values['device'])),'name':'Synthetic Windows','platform':'windows'})[0] == 204
    assert request('PUT','/keys/v1/profiles/11111111-1111-4111-8111-111111111111',identity,{'profile_key_envelope':enc(bytes.fromhex(values['profile']))})[0] == 204
    assert request('PUT','/keys/v1/domains/phi',identity,{'domain_key_envelope':enc(bytes.fromhex(values['domain']))})[0] == 204
    print('PASS synthetic device registered with core-generated encrypted ARK/profile/domain envelopes')
