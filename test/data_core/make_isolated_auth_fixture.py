#!/usr/bin/env python3
"""Create a NEW synthetic issuer fixture; private signing key never persists."""
import base64
import json
import sys
import time
from pathlib import Path
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding, rsa

import argparse
parser = argparse.ArgumentParser()
parser.add_argument('root', type=Path)
parser.add_argument('--dual', action='store_true', help='match the second browser handoff subject')
args = parser.parse_args()
root = args.root
root.mkdir(exist_ok=False)
(root / 'public').mkdir()
encode = lambda b: base64.urlsafe_b64encode(b).rstrip(b'=')
integer = lambda n: encode(n.to_bytes((n.bit_length()+7)//8, 'big')).decode()
key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
pub = key.public_key().public_numbers()
(root / 'public/jwks.json').write_text(json.dumps({'keys': [{
    'kty': 'RSA', 'use': 'sig', 'alg': 'RS256', 'kid': 'migration-test',
    'n': integer(pub.n), 'e': integer(pub.e)}]}))
for name, subject in [('account', 'synthetic|user'), ('other', 'synthetic|second' if args.dual else 'synthetic|other')]:
    header = encode(json.dumps({'alg': 'RS256', 'kid': 'migration-test', 'typ': 'JWT'}).encode())
    claims = encode(json.dumps({'iss': 'https://migration.invalid/',
        'aud': 'phi-migration-test', 'sub': subject,
        'iat': int(time.time())-60, 'exp': int(time.time())+21600}).encode())
    message = header+b'.'+claims
    signature = key.sign(message, padding.PKCS1v15(), hashes.SHA256())
    path = root / (name+'.jwt')
    # Exclusive creation with restricted permissions from the first write.
    import os
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as output:
        output.write(message+b'.'+encode(signature))
print('Created synthetic issuer/public JWKS and two six-hour account tokens')
