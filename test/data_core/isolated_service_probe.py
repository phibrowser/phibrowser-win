#!/usr/bin/env python3
"""Real service authentication/account isolation; synthetic tokens only.

Usage: isolated_service_probe.py PRIVATE_FIXTURE_DIRECTORY [PRIVATE_CONTAINER_IP]
Uses loopback:18089 by default, or the explicit private container IP:8080. Never prints tokens/bodies.
This checks the service, not successful browser data convergence.
"""
import base64
import json
import sys
import urllib.error
import urllib.request
from pathlib import Path

root = Path(sys.argv[1])
import ipaddress
address = sys.argv[2] if len(sys.argv) == 3 else '127.0.0.1'
assert ipaddress.ip_address(address).is_private
origin = 'http://' + address + (':8080' if len(sys.argv) == 3 else ':18089')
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
assert request('GET', '/keys/v1/account')[0] == 401
assert request('GET', '/keys/v1/account', 'account')[0] == 404
encode = lambda b: base64.b64encode(b).decode()
# Opaque fixture envelopes test service byte preservation. These are not
# browser-compatible key material and cannot unlock a browser account.
body = {'recovery_salt': encode(b'isolated-test-salt'), 'kdf_version': 'argon2id-v1',
        'kdf_params': {'m': 65536, 't': 3, 'p': 4},
        'recovery_ark_envelope': encode(b'isolated-test-opaque-envelope')}
assert request('PUT', '/keys/v1/account', 'account', body)[0] == 200
status, data = request('GET', '/keys/v1/account', 'account')
assert status == 200 and json.loads(data)['recovery_ark_envelope'] == body['recovery_ark_envelope']
assert request('GET', '/keys/v1/account', 'other')[0] == 404
assert request('GET', '/keys/v1/devices/qqj_9wO1CyKX9PbhNQj3JA/envelope', 'account')[0] == 404
print('PASS real service: readiness, unauthenticated rejection, signed synthetic account creation/read, opaque-byte preservation, account isolation, absent device envelope')
