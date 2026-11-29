#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Check every network's presync commitments without legacy DAA assumptions.

No credit is taken for PoW cost, the historical minimum-chainwork height, or a
minimum number of headers per attack. See doc/bc3/asert-headersync.md. The optional
--simulate also runs the upstream batch/alignment attack simulation against its
stricter single-header input budget. Memory numbers are component payload/capacity
limits, not measured RSS, and exclude allocator/container overhead.
"""

import argparse
import importlib.util
import json
from pathlib import Path
import re


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--simulate', action='store_true')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    source = root / 'contrib/devtools/headerssync-params.py'
    spec = importlib.util.spec_from_file_location('headerssync_params', source)
    model = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(model)
    # Read the actual settings so changing production parameters cannot leave
    # this check evaluating obsolete values. The old Bitcoin genesis date is
    # intentionally retained for a conservative, common memory horizon.
    params = (root / 'src/kernel/chainparams.cpp').read_text(encoding='utf8')
    matches = re.findall(
        r'm_headers_sync_params = HeadersSyncParams\{\s*'
        r'\.commitment_period = ([\d\']+),\s*'
        r'\.redownload_buffer_size = ([\d\']+)', params)
    networks = ['main', 'testnet3', 'testnet4', 'signet', 'regtest']
    if len(matches) != len(networks):
        raise RuntimeError('Cannot locate all network header-sync parameters')
    memo_source = (root / 'src/primitives/bc3hash.h').read_text(encoding='utf8')
    memo_match = re.search(r'MAX_HEADERS\{([\d\']+) \+ ([\d\']+)\}', memo_source)
    if memo_match is None:
        raise RuntimeError('Cannot locate memo capacity ceiling')
    memo_capacity = sum(int(value.replace("'", '')) for value in memo_match.groups())

    results = []
    for network, match in zip(networks, matches):
        period, buffer_size = (int(value.replace("'", '')) for value in match)
        if period <= 0 or buffer_size + model.HEADER_BATCH_COUNT > memo_capacity:
            raise RuntimeError(f'Invalid synchronization/memo bound for {network}')
        bound = model.conservative_header_rate(period, buffer_size)
        result = {
            'network': network,
            'commitment_period': period,
            'redownload_buffer_size': buffer_size,
            'minimum_checked_bits': buffer_size // period,
            'forged_headers_per_second_bound': bound,
            'ratio_to_growth_limit': bound / model.LIMIT_HEADERRATE,
            'presync_commitment_payload_bytes_at_horizon': (model.find_max_headers(model.TIME) // period + 7) // 8,
            'redownload_compressed_headers_payload_bytes': (buffer_size + model.HEADER_BATCH_COUNT) * 48,
            'each_memo_capacity_ceiling_bytes': memo_capacity * 112,
            'pending_header_and_memo_payload_bytes': model.HEADER_BATCH_COUNT * (80 + 112),
        }
        if args.simulate:
            expected = model.attack_rate(period, buffer_size)[0]
            result['simulated_headers_per_attack'] = expected
            result['simulation_ratio_to_single_header_attack_budget'] = expected / model.ATTACK_HEADERS
        results.append(result)
    print(json.dumps({
        'historical_minimum_chainwork_height_not_used_as_attack_length': model.MINCHAINWORK_HEADERS,
        'attack_bandwidth_bits_per_second': model.ATTACK_BANDWIDTH,
        'maximum_extra_header_growth_fraction': model.ATTACK_FRACTION,
        'memory_horizon': model.TIME.isoformat(),
        'conservative_genesis_time_for_memory': model.GENESIS_TIME.isoformat(),
        'previous_mainnet_bound_ratio_under_new_model': model.conservative_header_rate(500, 15218) / model.LIMIT_HEADERRATE,
        'results': results,
    }, indent=2))
    return int(any(result['ratio_to_growth_limit'] > 1 or
                   result.get('simulation_ratio_to_single_header_attack_budget', 0) > 1
                   for result in results))


if __name__ == '__main__':
    raise SystemExit(main())
