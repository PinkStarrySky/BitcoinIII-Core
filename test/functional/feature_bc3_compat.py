#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Demonstrate the premature-bit-11 compatibility boundary on isolated old/new nodes."""
import json
from pathlib import Path
from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CBlockHeader, hash256, uint256_from_compact
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal


class BC3CompatibilityTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.extra_args = [[], []]

    def add_options(self, parser):
        parser.add_argument('--baseline-binary', help='Locally built original BitcoinIII-Core binary')
        parser.add_argument('--report', help='Public result file; defaults to the disposable test directory')

    def skip_test_if_missing_module(self):
        if not self.options.baseline_binary:
            raise SkipTest('Specify --baseline-binary for the old/new compatibility test')

    def setup_network(self):
        # No connection between these nodes: submit the same test blocks by RPC.
        self.add_nodes(2, self.extra_args)
        self.nodes[0].args[0] = str(Path(self.options.baseline_binary).resolve(strict=True))
        for node in self.nodes:
            path = node.datadir_path / 'bitcoinIII.conf'
            path.write_text(path.read_text().replace('testactivationheight=easymining@1\n', ''))
        self.nodes[0].args = [arg for arg in self.nodes[0].args if arg != '-nologratelimit']
        self.start_nodes()

    @staticmethod
    def old_block(previous, height, timestamp, version):
        block = create_block(int(previous, 16), create_coinbase(height), timestamp)
        block.nVersion, block.nBits = version, 0x207fffff
        while True:
            digest = hash256(CBlockHeader(block).serialize())
            if int.from_bytes(digest, 'little') <= uint256_from_compact(block.nBits):
                return block, digest[::-1].hex()
            block.nNonce += 1

    def run_test(self):
        old, new = self.nodes
        genesis = old.getblockheader(old.getbestblockhash())
        # Existing regtest's delayed-block exception gives easy PoW on BOTH
        # unmodified parameter sets, without changing the real genesis.
        first, first_id = self.old_block(genesis['hash'], 1, genesis['time']+1201, 0x20000000)
        for node in self.nodes:
            assert_equal(node.submitblock(first.serialize().hex()), None)
            assert_equal(node.getbestblockhash(), first_id)
        premature, old_id = self.old_block(first_id, 2, first.nTime+1201, 0x20000800)
        assert_equal(old.submitblock(premature.serialize().hex()), None)
        assert_equal(old.getbestblockhash(), old_id)
        result = new.submitblock(premature.serialize().hex())
        assert_equal(result, 'bad-version-bits')
        assert_equal(new.getbestblockhash(), first_id)
        report = Path(self.options.report) if self.options.report else Path(self.options.tmpdir)/'bc3-compat.json'
        report.write_text(json.dumps({
            'first_shared_block': first_id, 'premature_header_hex': CBlockHeader(premature).serialize().hex(),
            'old_client_id': old_id, 'old_client_result': 'accepted', 'candidate_result': result,
            'meaning': 'Historical absence of bit 11 does not make future pre-fork rules identical.'
        }, indent=2)+'\n')


if __name__ == '__main__':
    BC3CompatibilityTest(__file__).main()
