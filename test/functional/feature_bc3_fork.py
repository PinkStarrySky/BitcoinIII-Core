#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""BC3 activation, byte order, bit12 reuse, cheap rejection, reorg and reindex."""
from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CBlockHeader, from_hex
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class BC3ForkTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.rpc_timeout = 180
        common = ['-testactivationheight=sha3@144', '-testactivationheight=bc3@288']
        self.extra_args = [common + ['-bc3hashcache=0'], common + ['-bc3hashmode=fast', '-bc3hashcache=1']]

    def block(self, node, bit12=False):
        template = node.getblocktemplate({'rules': ['segwit']})
        block = create_block(int(template['previousblockhash'], 16),
                             create_coinbase(template['height']), template['curtime'])
        block.nVersion = template['version'] | (0x1000 if bit12 else 0)
        block.nBits = int(template['bits'], 16)
        block.solve()
        return block

    def template(self, node, mask):
        template = node.getblocktemplate({'rules': ['segwit']})
        assert_equal(template['vbrequired'], mask)
        assert_equal(template['version'] & 0x1800, mask)
        if mask == 0x800:
            assert_equal(template['bits'], '207fffff')  # Fixed reset and explicit no-retarget profile.
        return template

    def reject_before_hash(self, header, reason):
        node = self.nodes[0]
        before = node.getbc3hashinfo()['computations']
        assert_raises_rpc_error(-25, reason, node.submitheader, CBlockHeader(header).serialize().hex())
        assert_equal(node.getbc3hashinfo()['computations'], before)

    def run_test(self):
        n0, n1 = self.nodes
        self.template(n0, 0)
        self.generatetodescriptor(n0, 143, 'raw(51)')
        first = n0.getblockhash(1)
        self.template(n0, 0x1000)
        premature = self.block(n0)
        premature.nVersion |= 0x800
        self.reject_before_hash(premature, 'bad-version')
        self.generatetodescriptor(n0, 144, 'raw(51)')
        sha3_first = n0.getblockhash(144)
        for height in [1, 143, 144, 287]:
            block_id = n0.getblockhash(height)
            header = from_hex(CBlockHeader(), n0.getblockheader(block_id, False))

            assert_equal(header.hash_hex, block_id)
        self.disconnect_nodes(0, 1)
        self.template(n0, 0x800)
        for bit12 in [False, True]:
            block = self.block(n0, bit12)
            assert_equal(n0.getblocktemplate(
                {'mode': 'proposal', 'data': block.serialize().hex(), 'rules': ['segwit']}), None)
            assert_equal(n0.submitblock(block.serialize().hex()), None)
            assert_equal(n0.getbestblockhash(), block.hash_hex)
            assert_equal(n0.getblockheader(block.hash_hex)['version'] & 0x1800, 0x1800 if bit12 else 0x800)

        for version in [0x20000000, 0x20001000]:
            header = self.block(n0)
            header.nVersion = version
            self.reject_before_hash(header, 'bad-version')
        for bits in [0, 0x20800001, 0x22010000, 0x2100ffff]:
            header = self.block(n0)
            header.nBits = bits
            self.reject_before_hash(header, 'high-hash')

        self.log.info('Reorg across BC3 activation with both post-fork version forms')
        self.generatetodescriptor(n1, 6, 'raw(52)', sync_fun=self.no_op)
        self.connect_nodes(0, 1)
        self.sync_blocks()
        assert_equal(n0.getblockcount(), 293)
        assert_equal(n0.getblockhash(1), first)
        self.disconnect_nodes(0, 1)
        n0.invalidateblock(sha3_first)
        assert_equal(n0.getblockcount(), 143)
        self.template(n0, 0x1000)
        n0.reconsiderblock(sha3_first)
        assert_equal(n0.getblockcount(), 293)
        self.template(n0, 0x800)
        tip = n0.getbestblockhash()
        for option in ['-reindex-chainstate', '-reindex']:
            self.restart_node(0, self.extra_args[0] + [option])
            assert_equal(n0.getbestblockhash(), tip)
            assert_equal(n0.getblockhash(1), first)
            assert_equal(n0.getblockhash(144), sha3_first)
        assert_equal(n0.getbc3hashinfo()['cache_bytes'], 0)
        assert_equal(n1.getbc3hashinfo()['mode'], 'fast')


if __name__ == '__main__':
    BC3ForkTest(__file__).main()
