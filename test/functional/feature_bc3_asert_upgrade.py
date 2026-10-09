#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Refuse a same-hash-algorithm index with obsolete difficulty validation flags.

Unlike the original-client BC3 upgrade test, these stored blocks already use
BC3Hash. Only the fixed target and ASERT profile change, exercising exact
branch difficulty checks during index loading, including failed branches.
"""
import os

from test_framework.test_framework import BitcoinTestFramework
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

    def setup_network(self):
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        self.setup_nodes()

    def check_refused(self):
        node = self.nodes[0]
        for flags in [[], ['-reindex-chainstate']]:
            node.assert_start_raises_init_error(self.common + ['-test=bc3asert'] + flags,
                                                expected_msg='Error loading block database',
                                                match=ErrorMatch.PARTIAL_REGEX)
            log = (node.chain_path / 'debug.log').read_text()
            assert f'incompatible PoW version or difficulty in block index at height {FORK}' in log
            assert 'including incompatible known-invalid branches' in log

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
