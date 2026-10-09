#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Check BC3 mainnet presync commitments against the upstream attack model.

The historical minimum-chainwork value is attained at height 56950. Retain the
upstream 6 Gbit/s attacker model instead of assuming that BC3 hashing limits an
attacker's bandwidth. This checks the expected permanent header-storage growth
rate; it is not a bound on all memory or CPU consumption.
"""

import importlib.util
import json
from pathlib import Path
import re


def main():
    root = Path(__file__).resolve().parents[2]
    source = root / 'contrib/devtools/headerssync-params.py'
    spec = importlib.util.spec_from_file_location('headerssync_params', source)
    model = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(model)
    model.MINCHAINWORK_HEADERS = 56950
    model.ATTACK_HEADERS = model.LIMIT_FRACTION * model.MINCHAINWORK_HEADERS

    # Read the actual mainnet settings so changing the production parameters
    # cannot silently leave this check evaluating an obsolete pair.
    params = (root / 'src/kernel/chainparams.cpp').read_text(encoding='utf8')
    mainnet = params.split('class CMainParams', 1)[1].split('class CTestNetParams', 1)[0]
    match = re.search(
        r'm_headers_sync_params = HeadersSyncParams\{\s*'
        r'\.commitment_period = ([\d\']+),\s*'
        r'\.redownload_buffer_size = ([\d\']+)', mainnet)
    if match is None:
        raise RuntimeError('Cannot locate mainnet header-sync parameters')
    period, buffer_size = (int(value.replace("'", '')) for value in match.groups())

    results = []
    for label, candidate_period, candidate_buffer in [
        ('Bitcoin v31.1 reference', 641, 15218),
        ('BC3 mainnet', period, buffer_size),
    ]:
        expected = model.attack_rate(candidate_period, candidate_buffer)[0]
        results.append({
            'configuration': label,
            'commitment_period': candidate_period,
            'redownload_buffer_size': candidate_buffer,
            'expected_headers_per_attack': expected,
            'allowed_headers_per_attack': model.ATTACK_HEADERS,
            'ratio_to_limit': expected / model.ATTACK_HEADERS,
        })
    print(json.dumps({
        'minimum_chainwork_height': model.MINCHAINWORK_HEADERS,
        'attack_bandwidth_bits_per_second': model.ATTACK_BANDWIDTH,
        'maximum_extra_header_growth_fraction': model.ATTACK_FRACTION,
        'results': results,
    }, indent=2))
    return int(results[-1]['ratio_to_limit'] > 1)


if __name__ == '__main__':
    raise SystemExit(main())
