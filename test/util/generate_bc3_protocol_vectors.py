#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Independently regenerate fixed BC3 transport and signed-message test vectors.

This uses only the test framework's pure Python cryptographic reference code;
it never loads a node binary or accesses a network. Inputs remain the upstream
BIP324 packet vectors and public signed-message fixtures. Normal mode checks
the frozen C++ expectations; --write updates the packet expectations only and
prints the signed-message values for review. --upstream-check DIR verifies the
same reference computation against a Bitcoin Core source tree's original
packet vectors and signed-message fixtures, without changing that tree.

WARNING: the signing arithmetic is variable-time and for public test keys only.
"""

import argparse
import base64
import hashlib
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'test' / 'functional'))

from test_framework.address import base58_to_byte, byte_to_base58
from test_framework.crypto.bip324_cipher import FSChaCha20Poly1305
from test_framework.crypto.chacha20 import FSChaCha20
from test_framework.crypto.ellswift import ellswift_ecdh_xonly
from test_framework.crypto.hkdf import hkdf_sha256
from test_framework.crypto.secp256k1 import FE, G, GE
from test_framework.key import rfc6979_nonce


PACKET_RE = re.compile(r'^    TestBIP324PacketVector\(\n(.*?)\);', re.M | re.S)
BC3_SALT = b'bitcoinIII_v2_shared_secret' + bytes.fromhex('8a345876')
BITCOIN_SALT = b'bitcoin_v2_shared_secret' + bytes.fromhex('f9beb4d9')
BC3_MESSAGE_MAGIC = b'BitcoinIII Signed Message:\n'
BITCOIN_MESSAGE_MAGIC = b'Bitcoin Signed Message:\n'
PUBLIC_TEST_KEY = bytes.fromhex('d97f5108f11cda6eeebaaa420fef0726b1f898060b98489fa3098463c0032866')
CRAFTED_SIGNATURE = 'IIcaIENoYW5jZWxsb3Igb24gYnJpbmsgb2Ygc2Vjb25kIGJhaWxvdXQgZm9yIGJhbmtzIAaHRtbCeDZINyavx14='


def sha256(data):
    return hashlib.sha256(data).digest()


def packet_outputs(args, salt):
    index, private, ours, theirs, initiating, contents, multiply, aad, ignore = args[:9]
    private, ours, theirs = map(bytes.fromhex, (private, ours, theirs))
    x = ellswift_ecdh_xonly(theirs, private)
    tag = sha256(b'bip324_ellswift_xonly_ecdh')
    encodings = ours + theirs if initiating else theirs + ours
    shared = sha256(tag + tag + encodings + x)

    def derive(name):
        return hkdf_sha256(32, shared, salt, name.encode())

    side = 'initiator' if initiating else 'responder'
    length_cipher = FSChaCha20(derive(side + '_L'))
    packet_cipher = FSChaCha20Poly1305(derive(side + '_P'))
    garbage = derive('garbage_terminators')
    send_garbage, recv_garbage = (garbage[:16], garbage[16:]) if initiating else (garbage[16:], garbage[:16])
    for _ in range(index):
        length_cipher.crypt(bytes(3))
        packet_cipher.encrypt(b'', b'\x80')
    contents = bytes.fromhex(contents) * multiply
    ciphertext = length_cipher.crypt(len(contents).to_bytes(3, 'little'))
    ciphertext += packet_cipher.encrypt(bytes.fromhex(aad), bytes([128 if ignore else 0]) + contents)
    # The original fixture format records complete packets for contents below
    # 128 bytes and the final 128 bytes for larger packets. Do not derive the
    # comparison length from the expected output being verified.
    return [
        send_garbage.hex(), recv_garbage.hex(), derive('session_id').hex(),
        ciphertext.hex() if len(contents) < 128 else '',
        ciphertext[-128:].hex() if len(contents) >= 128 else '',
    ]


def compact_size(n):
    if n < 253:
        return bytes([n])
    if n <= 0xffff:
        return b'\xfd' + n.to_bytes(2, 'little')
    if n <= 0xffffffff:
        return b'\xfe' + n.to_bytes(4, 'little')
    return b'\xff' + n.to_bytes(8, 'little')


def message_hash(magic, message):
    message = message.encode()
    encoded = compact_size(len(magic)) + magic + compact_size(len(message)) + message
    return sha256(sha256(encoded))


def compact_sign(magic, message='Trust no one', private_key=PUBLIC_TEST_KEY):
    digest = message_hash(magic, message)
    secret = int.from_bytes(private_key, 'big')
    nonce = int.from_bytes(rfc6979_nonce(private_key + digest), 'big')
    point = nonce * G
    r = int(point.x) % GE.ORDER
    s = pow(nonce, -1, GE.ORDER) * (int.from_bytes(digest, 'big') + secret * r) % GE.ORDER
    recovery = (2 if int(point.x) >= GE.ORDER else 0) | (int(point.y) & 1)
    if s > GE.ORDER_HALF:
        s = GE.ORDER - s
        recovery ^= 1
    compact = bytes([27 + 4 + recovery]) + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')
    return base64.b64encode(compact).decode()


def recover_address(signature, magic, message, version=0):
    compact = base64.b64decode(signature, validate=True)
    assert len(compact) == 65 and 27 <= compact[0] <= 34
    recovery = (compact[0] - 27) & 3
    compressed = bool((compact[0] - 27) & 4)
    r, s = int.from_bytes(compact[1:33], 'big'), int.from_bytes(compact[33:], 'big')
    assert 0 < r < GE.ORDER and 0 < s < GE.ORDER
    x = r + (recovery >> 1) * GE.ORDER
    assert x < FE.SIZE
    point = GE.lift_x(FE(x))
    assert point is not None
    if (int(point.y) & 1) != (recovery & 1):
        point = -point
    z = int.from_bytes(message_hash(magic, message), 'big')
    pubkey = pow(r, -1, GE.ORDER) * (s * point + (-z) * G)
    encoded = pubkey.to_bytes_compressed() if compressed else pubkey.to_bytes_uncompressed()
    return byte_to_base58(hashlib.new('ripemd160', sha256(encoded)).digest(), version)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--write', action='store_true', help='Update fixed BC3 packet outputs in the test source')
    parser.add_argument('--upstream-check', type=Path, help='Read-only check against an original Bitcoin Core tree')
    options = parser.parse_args()
    if options.write and options.upstream_check:
        parser.error('--write and --upstream-check are mutually exclusive')
    root = options.upstream_check or ROOT
    salt = BITCOIN_SALT if options.upstream_check else BC3_SALT
    magic = BITCOIN_MESSAGE_MAGIC if options.upstream_check else BC3_MESSAGE_MAGIC
    path = root / 'src' / 'test' / 'bip324_tests.cpp'
    original = path.read_text()
    replacements = []
    matches = list(PACKET_RE.finditer(original))
    assert len(matches) == 7, 'Unexpected packet vector inventory'
    for number, match in enumerate(matches, 1):
        args = json.loads('[' + match[1] + ']')
        assert len(args) == 14
        outputs = packet_outputs(args, salt)
        if options.write:
            values = args[:9] + outputs
            replacements.append((match.start(), match.end(), '    TestBIP324PacketVector(\n        ' + ',\n        '.join(json.dumps(value) for value in values) + ');'))
        else:
            assert args[9:] == outputs, f'Packet vector {number} differs from independent Python result'
        print(f'Packet vector {number}/{len(matches)} verified/generated', flush=True)

    signature = compact_sign(magic)
    assert recover_address(signature, magic, 'Trust no one') == '15CRxFdyRpGZLW9w8HnHvVduizdL5jKNbs'
    crafted_address = recover_address(CRAFTED_SIGNATURE, magic, 'Trust me')
    util_source = (root / 'src' / 'test' / 'util_tests.cpp').read_text()
    if not options.write:
        assert signature in util_source, 'Signed-message fixture differs from Python RFC6979/ECDSA result'
        assert crafted_address in util_source, 'Crafted-signature address differs from Python recovery result'
    print(json.dumps({'message_magic': magic.decode(), 'signature': signature, 'crafted_signature_address': crafted_address}, indent=2))
    rpc_private, rpc_version = base58_to_byte('cUeKHd5orzT3mz8P9pxyREHfsWtVfgsfDjiZZBcjUBAaGk1BTj7N')
    assert rpc_version == 239 and len(rpc_private) == 33 and rpc_private[-1] == 1
    rpc_message = 'This is just a test message'
    rpc_signature = compact_sign(magic, rpc_message, rpc_private[:-1])
    assert recover_address(rpc_signature, magic, rpc_message, 111) == 'mpLQjfK79b7CCV4VMJWEWAj5Mpx8Up5zxB'
    if not options.write:
        rpc_source = (root / 'test' / 'functional' / 'rpc_signmessagewithprivkey.py').read_text()
        assert rpc_signature in rpc_source, 'RPC signed-message fixture differs from Python RFC6979/ECDSA result'
    print(json.dumps({'rpc_message': rpc_message, 'rpc_signature': rpc_signature}, indent=2))
    if options.write:
        updated = original
        for start, end, replacement in reversed(replacements):
            updated = updated[:start] + replacement + updated[end:]
        path.write_text(updated)
    else:
        print('PASS: all fixed packet and signed-message expectations match independent Python calculations')


if __name__ == '__main__':
    main()
