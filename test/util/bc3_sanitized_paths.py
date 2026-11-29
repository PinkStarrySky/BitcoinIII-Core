#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Run isolated BC3 P2P path tests with ASan's sparse address-space allowance."""
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'functional'))
from feature_bc3_dos import BC3DoSTest
from test_framework.test_framework import BitcoinTestFramework


class SanitizedPathsTest(BC3DoSTest):
    def set_test_params(self):
        super().set_test_params()

    def run_test(self):
        self.test_paths()

    def setup_network(self):
        # ASan reserves a sparse virtual range larger than the usual test limit.
        # The supervisor still limits CPU, wall time, files, and aggregate RSS.
        if not os.environ.get('BC3_TEST_SCRATCH') or 'hard_rss_limit_mb=2048' not in os.environ.get('ASAN_OPTIONS', ''):
            raise RuntimeError('Use run_bounded.py and ASAN_OPTIONS=hard_rss_limit_mb=2048')
        BitcoinTestFramework.setup_network(self)


if __name__ == '__main__':
    SanitizedPathsTest(__file__).main()
