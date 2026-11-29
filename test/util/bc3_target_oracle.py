#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Independent unbounded-integer ASERT oracle and frozen-vector checker.

Degree-9/Q31 aserti9-2d: integer coefficients and per-multiply round-half-up
are consensus rules. This oracle uses direct unbounded signed scaling/division,
independent of the C++ quotient/remainder and fixed-width target paths.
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
    if not (0 < reference <= limit < 1 << 256 and spacing > 0 and half_life > 0
            and spacing < 1 << 63 and half_life < 1 << 63
            and 0 <= height_diff < (1 << 63)-1 and -(1 << 63) <= elapsed < 1 << 63):
        raise ValueError('Invalid ASERT parameters')
    scheduled = spacing * (height_diff + 1)
    delta = elapsed - scheduled
    if scheduled >= 1 << 63 or delta < -(1 << 63):
        raise ValueError('ASERT schedule or delta exceeds int64_t')
    numerator = delta * (1 << 31)
    exponent = (1 if numerator >= 0 else -1) * (abs(numerator) // half_life)
    whole, fraction = divmod(exponent, 1 << 31)
    if whole >= 256:
        return limit
    if whole < -256:
        return 1
    # Evaluate in descending coefficient order with explicit quotient/remainder
    # rounding rather than fixed-width multiply/add/shift operations.
    multiplier = 0
    for coefficient in (308, 2640, 32990, 330624, 2863430, 20654757,
                        119194168, 515882495, 1488522236, 2147483648):
        quotient, remainder = divmod(multiplier * fraction, 1 << 31)
        multiplier = coefficient + quotient + (remainder >= 1 << 30)
    product = reference * multiplier
    target = product << (whole-31) if whole >= 31 else product >> (31-whole)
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
