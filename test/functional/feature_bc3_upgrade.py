#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Late upgrade of an actual disposable old-client chain past the BC3 fork.

An unchanged original client creates its own database. The candidate must
refuse old postfork validation flags, including with reindex-chainstate. A
full reindex must recover the valid prefix and permit new-algorithm mining.
No production datadir or network endpoint is accepted by this test.
"""
import os
from pathlib import Path

from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.test_node import ErrorMatch
from test_framework.util import assert_equal


class BC3UpgradeTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.rpc_timeout = 180
        self.extra_args = [[]]

    def add_options(self, parser):
        parser.add_argument('--baseline-binary', help='Freshly built original BitcoinIII-Core daemon')

    def skip_test_if_missing_module(self):
        if not self.options.baseline_binary:
            raise SkipTest('Specify --baseline-binary for the late old-client upgrade test')

    def setup_network(self):
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        baseline = str(Path(self.options.baseline_binary).resolve(strict=True))
        self.add_nodes(1, self.extra_args)
        self.nodes[0].args[0] = baseline
        node = self.nodes[0]
        config = node.datadir_path / 'bitcoinIII.conf'
        config.write_text(config.read_text().replace('testactivationheight=easymining@1\n', ''))
        node.args = [arg for arg in node.args if arg != '-nologratelimit']
        self.start_nodes()

    def run_test(self):
        node = self.nodes[0]
        for height in range(1, 147):
            # Old regtest's existing delayed-block exception permits genuine
            # easy PoW without changing its real genesis or consensus params.
            previous = node.getblockheader(node.getbestblockhash())
            node.setmocktime(previous['time'] + 1201)
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
            assert_equal(node.getblockcount(), height)
        prefix = node.getblockhash(143)
        obsolete = node.getbestblockhash()
        self.log.info('Original client generated and validated 146 blocks across candidate height 144')
        self.stop_node(0)

        # Only this framework-created process/database changes binaries.
        node.args[0] = self.binary_paths.bitcoind
        candidate_args = ['-testactivationheight=bc3@144']
        for extra in [[], ['-reindex-chainstate']]:
            node.assert_start_raises_init_error(candidate_args + extra,
                                                expected_msg='Error loading block database',
                                                match=ErrorMatch.PARTIAL_REGEX)

        self.start_node(0, candidate_args + ['-reindex'])
        assert_equal(node.getblockcount(), 143)
        assert_equal(node.getbestblockhash(), prefix)
        self.log.info('Normal and chainstate-only upgrade refused; full reindex recovered valid height 143')
        self.generatetodescriptor(node, 4, 'raw(51)', sync_fun=self.no_op)
        assert_equal(node.getblockcount(), 147)
        assert node.getbestblockhash() != obsolete
        for height in range(144, 148):
            assert node.getblockheader(node.getblockhash(height))['version'] & 0x800
        tip = node.getbestblockhash()
        self.restart_node(0, candidate_args)
        assert_equal(node.getbestblockhash(), tip)
        self.log.info('Recovered candidate mined genuine BC3 blocks and restarted successfully')


if __name__ == '__main__':
    BC3UpgradeTest(__file__).main()
