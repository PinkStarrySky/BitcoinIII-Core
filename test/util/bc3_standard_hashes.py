#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Independent hashlib differential tests for every BC3 standard primitive."""
import hashlib
import random
import subprocess
import sys


def main():
    rng = random.Random(0xbc32026)
    lengths = list(range(261)) + [511, 512, 513, 1023, 1024, 1025, 65535, 65536, 65537, 1000000]
    rows, expected = [], []
    for length in lengths:
        data = rng.randbytes(length)
        chunks = [1, 7, 64, 72, 104, 128, 136, 144, 4096] if length < 261 else [127, 65536]
        for chunk in chunks:
            for personal in (0, 1):
                rows.append(f'{data.hex() or "-"} {chunk} {personal}')
                person_s = bytes((index * 29 + 3) % 256 for index in range(8)) if personal else b''
                person_b = bytes((index * 17 + 11) % 256 for index in range(16)) if personal else b''
                hashes = [hashlib.new(name, data).hexdigest() for name in
                          ('sha3_224', 'sha3_256', 'sha3_384', 'sha3_512', 'sha512', 'ripemd160')]
                hashes += [hashlib.blake2s(data, person=person_s).hexdigest(),
                           hashlib.blake2b(data, person=person_b).hexdigest()]
                expected.append(hashes)
    result = subprocess.run([sys.argv[1]], input='\n'.join(rows) + '\n',
                            text=True, capture_output=True, check=True)
    actual = result.stdout.splitlines()
    assert len(actual) == len(expected), (len(actual), len(expected))
    for index, (row, want) in enumerate(zip(actual, expected)):
        assert row.split() == want, (index, rows[index][:100], row, want)
    print(f'{len(expected) * 8} standard-hash comparisons passed (padding boundaries, streaming, personalization, 1 MB)')


if __name__ == '__main__':
    main()
