#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Compare serialized headers against the frozen Python BC3Hash recipe offline."""
import argparse
import ast
import functools
import hashlib
import json
from pathlib import Path
import random
import re
import struct
import subprocess
import sys
import types

REFERENCE = Path(__file__).resolve().parents[2] / 'doc' / 'bc3' / 'reference'


def load_reference():
    parameters = (REFERENCE / 'params-testvecs').read_text(encoding='ascii')

    def parameter(name):
        match = re.search(r'^' + re.escape(name) + r'\s*= 0x([0-9a-f]+)', parameters, re.M)
        assert match is not None
        return int(match[1], 16)

    class FrozenParameters(ast.NodeTransformer):
        """Use supplied constants instead of repeating randomized prime searches."""
        def visit_Assign(self, node):
            if isinstance(node.value, ast.Call) and isinstance(node.value.func, ast.Name):
                name = node.value.func.id
                if name == 'get_primes':
                    values = [parameter('P' + str(width)) for width in [64, 128, 256, 512]]
                    node.value = ast.Tuple(elts=[ast.Constant(value) for value in values], ctx=ast.Load())
                elif name == 'generators':
                    values = [parameter(prefix + str(width)) for prefix in ['g', 'p'] for width in [64, 128, 256, 512]]
                    node.value = ast.Tuple(elts=[ast.Constant(value) for value in values], ctx=ast.Load())
            return self.generic_visit(node)

        def visit_Assert(self, node):
            if isinstance(node.test, ast.Call) and isinstance(node.test.func, ast.Name) and node.test.func.id == 'is_generator':
                return None
            return self.generic_visit(node)

    tree = FrozenParameters().visit(ast.parse((REFERENCE / 'bc3mix.py').read_text(encoding='ascii')))
    mix = types.ModuleType('bc3mix')
    exec(compile(ast.fix_missing_locations(tree), str(REFERENCE / 'bc3mix.py'), 'exec'), mix.__dict__)
    mix.bc3mix = functools.lru_cache(maxsize=256)(mix.bc3mix)
    sys.modules['bc3mix'] = mix
    hashes = types.ModuleType('bc3hash')
    exec(compile((REFERENCE / 'bc3hash.py').read_text(encoding='ascii'), str(REFERENCE / 'bc3hash.py'), 'exec'), hashes.__dict__)
    return hashes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--header-tool', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--count', type=int, default=64)
    args = parser.parse_args()
    if not 4 <= args.count <= 1024:
        parser.error('count must be between 4 and 1024')
    hashes = load_reference()
    rng = random.Random(0xBC320261005)
    headers, expected = [], []
    for index in range(args.count):
        header = bytearray(rng.randbytes(80))
        version = rng.getrandbits(32) & ~0x1800 | (index % 4 << 11)
        struct.pack_into('<I', header, 0, version)
        header = bytes(header)
        if version & 0x800:
            digest = hashes.bc3hash(header)
            assert digest != hashes.bc3hash_alt(header)
        elif version & 0x1000:
            digest = hashes.sha3_256t(header)
        else:
            digest = hashes.sha256d(header)
        headers.append(header)
        expected.append(digest[::-1].hex())
    payload = ''.join(header.hex() + '\n' for header in headers * 2)
    runs = []
    for mode in ['compact', 'fast']:
        for cache in [0, 1, 64]:
            result = subprocess.run([str(args.header_tool.resolve()), 'hash', mode, str(cache)],
                                    input=payload, text=True, capture_output=True, check=True, timeout=120)
            assert result.stdout.splitlines() == expected * 2, (mode, cache)
            runs.append({'mode': mode, 'cache_mib': cache, 'headers_checked': len(headers) * 2})
            print(f'PASS {mode} cache={cache}', flush=True)
    report = {'seed': '0xBC320261005', 'independent_headers': len(headers),
              'all_selector_combinations': True, 'unrelated_version_bits': True,
              'differs_from_alternative_wrapper': True, 'cold_and_replayed': True,
              'input_sha256': hashlib.sha256(b''.join(headers)).hexdigest(), 'runs': runs}
    args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='ascii')


if __name__ == '__main__':
    main()
