#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Refuse a same-hash-algorithm index with obsolete difficulty validation flags.

Unlike the original-client BC3 upgrade test, these stored blocks already use
BC3Hash. Exercise both fixed-target versus ASERT profiles and an actual cubic
ASERT index loaded under degree-9 rules with the same network profile. Exact
branch difficulty checks during index loading also cover failed branches.
"""
import os
from pathlib import Path

from test_framework.bc3 import asert_bits, obsolete_asert_bits
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.test_node import ErrorMatch
from test_framework.util import assert_equal

FORK = 151


class BC3ASERTUpgradeTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.rpc_timeout = 180
        self.common = ['-testactivationheight=sha3@144', f'-testactivationheight=bc3@{FORK}']
        self.extra_args = [self.common]

    def add_options(self, parser):
        parser.add_argument('--aserti3-binary', default=os.environ.get('BC3_ASERT3_BINARY'),
                            help='Locally built pre-aserti9 candidate daemon for cubic-index migration')

    def setup_network(self):
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        self.setup_nodes()

    def check_refused(self, height=FORK):
        node = self.nodes[0]
        for flags in [[], ['-reindex-chainstate']]:
            node.assert_start_raises_init_error(self.common + ['-test=bc3asert'] + flags,
                                                expected_msg='Error loading block database',
                                                match=ErrorMatch.PARTIAL_REGEX)
            log = (node.chain_path / 'debug.log').read_text()
            assert f'incompatible PoW version or difficulty in block index at height {height}' in log
            assert 'including incompatible known-invalid branches' in log

    def test_cubic_upgrade(self):
        """Load an actual old-cubic index without changing the network profile."""
        if not self.options.aserti3_binary:
            raise SkipTest('Specify --aserti3-binary for the cubic-index upgrade test')
        baseline = str(Path(self.options.aserti3_binary).resolve(strict=True))
        node = self.nodes[0]
        self.stop_node(0)
        node.args[0] = baseline
        active_args = self.common + ['-test=bc3asert']
        self.start_node(0, active_args)
        for height in range(1, FORK + 5):
            parent = node.getblockheader(node.getbestblockhash())
            node.setmocktime(parent['time'] + (300 if height >= FORK else 600))
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
        anchor_parent = node.getblockheader(node.getblockhash(FORK - 1))
        anchor = node.getblockheader(node.getblockhash(FORK))
        obsolete = node.getblockheader(node.getblockhash(FORK + 1))
        args = (int(anchor['bits'], 16), anchor['time'], FORK, anchor_parent['time'], FORK)
        assert_equal(int(obsolete['bits'], 16), obsolete_asert_bits(*args))
        assert int(obsolete['bits'], 16) != asert_bits(*args)
        self.stop_node(0)
        node.args[0] = self.binary_paths.bitcoind
        self.check_refused(FORK + 1)

        # Even an old node's failure flags cannot hide the obsolete target.
        node.args[0] = baseline
        self.start_node(0, active_args)
        node.invalidateblock(obsolete['hash'])
        assert_equal(node.getbestblockhash(), anchor['hash'])
        self.stop_node(0)
        node.args[0] = self.binary_paths.bitcoind
        self.check_refused(FORK + 1)

        self.start_node(0, active_args + ['-reindex'])
        assert_equal(node.getbestblockhash(), anchor['hash'])
        assert_equal(node.getblockcount(), FORK)
        assert_equal(int(node.getblocktemplate({'rules': ['segwit']})['bits'], 16), asert_bits(*args))
        node.setmocktime(anchor['time'] + 300)
        self.generatetodescriptor(node, 4, 'raw(51)', sync_fun=self.no_op)
        assert_equal(int(node.getblockheader(node.getblockhash(FORK + 1))['bits'], 16), asert_bits(*args))
        tip = node.getbestblockhash()
        for flags in [[], ['-reindex-chainstate'], ['-reindex']]:
            self.restart_node(0, active_args + flags)
            assert_equal(node.getbestblockhash(), tip)
        self.log.info('Cubic index and failed branches refused; full reindex preserves anchor and mines aserti9')

    def run_test(self):
        node = self.nodes[0]
        self.generatetodescriptor(node, FORK + 5, 'raw(51)', sync_fun=self.no_op)
        prefix = node.getblockhash(FORK - 1)
        obsolete = node.getblockhash(FORK)
        assert_equal(node.getblockheader(obsolete)['bits'], '207fffff')
        assert node.getblockheader(obsolete)['version'] & 0x800
        self.stop_node(0)
        self.log.info('Exact difficulty mismatch refuses both normal and chainstate-only loading')
        self.check_refused()

        self.start_node(0, self.common)
        node.invalidateblock(obsolete)
        assert_equal(node.getbestblockhash(), prefix)
        self.stop_node(0)
        self.log.info('Failure flags do not bypass exact difficulty checks on the obsolete branch')
        self.check_refused()

        self.start_node(0, self.common + ['-test=bc3asert', '-reindex'])
        assert_equal(node.getblockcount(), FORK - 1)
        assert_equal(node.getbestblockhash(), prefix)
        assert_equal(node.getblocktemplate({'rules': ['segwit']})['bits'], '2070ffff')
        self.generatetodescriptor(node, 4, 'raw(51)', sync_fun=self.no_op)
        assert node.getblockhash(FORK) != obsolete
        assert_equal(node.getblockheader(node.getblockhash(FORK))['bits'], '2070ffff')
        tip = node.getbestblockhash()
        for flags in [[], ['-reindex-chainstate']]:
            self.restart_node(0, self.common + ['-test=bc3asert'] + flags)
            assert_equal(node.getbestblockhash(), tip)
        self.log.info('Full reindex preserves the valid prefix and permits real ASERT BC3Hash mining')


if __name__ == '__main__':
    BC3ASERTUpgradeTest(__file__).main()
