#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Independent unbounded-integer ASERT oracle and frozen-vector checker.

BCHN aserti3-2d specification: v29.2.0 commit
07576013c91ff4a3a74acd85f189c69121cdad1b. Polynomial constants are from its
MIT-licensed implementation, copyright (c) 2017-2020 The Bitcoin developers.
No node or fixed-width arithmetic implementation is invoked. Also verifies the
33 independent full-width expectations compiled into asert_tests.cpp.
"""
import argparse
import json
from pathlib import Path
import re

HALF_LIFE = 172800
SPACING = 600


def decode(bits):
    exponent, mantissa = bits >> 24, bits & 0x7fffff
    if bits & 0x800000 or not mantissa:
        raise ValueError('Invalid compact target')
    return mantissa >> (8 * (3-exponent)) if exponent <= 3 else mantissa << (8 * (exponent-3))


def encode(value):
    size = (value.bit_length()+7)//8
    mantissa = value << (8*(3-size)) if size <= 3 else value >> (8*(size-3))
    if mantissa & 0x800000:
        size += 1
        mantissa >>= 8
    return (size << 24) | mantissa


def asert(reference, elapsed, height_diff, limit, spacing=SPACING, half_life=HALF_LIFE):
    assert 0 < reference <= limit and height_diff >= 0
    numerator = (elapsed - spacing * (height_diff + 1)) * 65536
    exponent = (1 if numerator >= 0 else -1) * (abs(numerator) // half_life)
    whole, fraction = divmod(exponent, 65536)
    multiplier = 65536 + (195766423245049 * fraction + 971821376 * fraction**2
                          + 5127 * fraction**3 + 2**47) // 2**48
    product = reference * multiplier
    target = product * 2**(whole-16) if whole >= 16 else product // 2**(16-whole) if whole > -512 else 0
    return max(1, min(limit, target))


def vectors():
    result = []
    profiles = [('main', 0x1c0ffff0, (1 << 224)-1),
                ('regtest', 0x2070ffff, (1 << 255)-1),
                ('signet', 0x1c0ffff0, decode(0x1e0377ae))]
    for name, bits, limit in profiles:
        for height in [0, 1, 111, 112, 2016, 73344]:
            for error in [-HALF_LIFE*512, -HALF_LIFE, -601, -1, 0, 1, 601, HALF_LIFE, HALF_LIFE*512]:
                elapsed = SPACING * (height+1) + error
                target = asert(decode(bits), elapsed, height, limit)
                result.append({'network': name, 'reference_bits': f'{bits:08x}',
                               'elapsed': elapsed, 'height_diff': height,
                               'expected_target': f'{target:064x}', 'expected_bits': f'{encode(target):08x}'})
    return result


def check_cpp_wide_vectors(root):
    source = (root / 'src/test/asert_tests.cpp').read_text()
    entries = re.findall(r'\{"([0-9a-f]{64})", (-?\d+), (\d+), "([0-9a-f]{64})"\}', source)
    assert len(entries) == 33, f'Expected 33 independent wide vectors, found {len(entries)}'
    for reference, elapsed, height, expected in entries:
        actual = asert(int(reference, 16), int(elapsed), int(height), (1 << 255)-1)
        assert actual == int(expected, 16), (reference, elapsed, height, expected, hex(actual))
    return len(entries)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--json', action='store_true')
    modes.add_argument('--write', action='store_true')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    fixture = root / 'doc/bc3/vectors/difficulty-vectors.json'
    rows = vectors()
    wide_count = check_cpp_wide_vectors(root)
    if args.write:
        fixture.write_text(json.dumps(rows, indent=2) + '\n')
        print(f'{len(rows)} ASERT vectors written; {wide_count} compiled wide-target vectors verified')
    elif args.json:
        print(json.dumps(rows, indent=2))
    else:
        assert json.loads(fixture.read_text()) == rows, 'Frozen ASERT vectors differ from oracle'
        print(f'{len(rows)} frozen ASERT vectors and {wide_count} compiled wide-target vectors verified')
