#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Real BC3 PoW across a nonsaturating activation, ordinary DAA and reorg.

The explicit regtest profile retains the fork's exact x51,200 factor and real
144-block regtest epochs. All expected targets come from the independent
Python integer calculation below, never from the node's mining template.
"""
import os

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CBlockHeader
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


EPOCH = 144
SPAN = 86400
FORK = 288
LIMIT = (1 << 255) - 1
INITIAL_BITS = 0x1f008000


def decode(bits):
    exponent, mantissa = bits >> 24, bits & 0x7fffff
    return mantissa >> (8 * (3 - exponent)) if exponent <= 3 else mantissa << (8 * (exponent - 3))


def encode(target):
    size = (target.bit_length() + 7) // 8
    mantissa = target << (8 * (3 - size)) if size <= 3 else target >> (8 * (size - 3))
    if mantissa & 0x800000:
        size += 1
        mantissa >>= 8
    return (size << 24) | mantissa


def expected_bits(previous, elapsed, *, activation=False):
    ordinary = min(LIMIT, decode(previous) * min(4 * SPAN, max(SPAN // 4, elapsed)) // SPAN)
    return encode(min(LIMIT, max(1, ordinary * (51200 if activation else 1))))


class BC3RetargetTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.rpc_timeout = 180
        common = ['-test=bc3retarget', '-testactivationheight=sha3@144', '-testactivationheight=bc3@288']
        self.extra_args = [common + ['-bc3hashcache=0'], common + ['-bc3hashmode=fast', '-bc3hashcache=1']]

    def setup_network(self):
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        self.setup_nodes()

    def mine_to(self, node, height, spacing):
        while node.getblockcount() < height:
            previous = node.getblockheader(node.getbestblockhash())
            node.setmocktime(previous['time'] + spacing)
            self.generatetodescriptor(node, 1, 'raw(51)', maxtries=10000000, sync_fun=self.no_op)
        assert_equal(node.getblockcount(), height)

    def reject_wrong_target(self, node, bits):
        template = node.getblocktemplate({'rules': ['segwit']})
        block = create_block(int(template['previousblockhash'], 16),
                             create_coinbase(template['height']), template['curtime'])
        block.nVersion = template['version']
        block.nBits = bits
        # Both targets are valid encodings inside powLimit. Rejection must be
        # contextual, before spending work computing this unmined header's ID.
        assert not bits & 0x800000 and 0 < decode(bits) <= LIMIT
        before = node.getbc3hashinfo()['computations']
        assert_raises_rpc_error(-25, 'bad-diffbits', node.submitheader, CBlockHeader(block).serialize().hex())
        assert_equal(node.getbc3hashinfo()['computations'], before)

    def check_boundary(self, node, height, *, activation=False):
        previous = node.getblockheader(node.getbestblockhash())
        first = node.getblockheader(node.getblockhash(height - EPOCH))
        bits = expected_bits(int(previous['bits'], 16), previous['time'] - first['time'], activation=activation)
        assert_equal(int(node.getblocktemplate({'rules': ['segwit']})['bits'], 16), bits)
        assert bits != int(previous['bits'], 16)
        self.reject_wrong_target(node, bits - 1)
        higher = bits + 1
        self.reject_wrong_target(node, higher if not higher & 0x800000 and decode(higher) <= LIMIT else bits - 2)
        return bits

    def run_test(self):
        n0, n1 = self.nodes
        self.mine_to(n0, FORK - 1, 600)
        assert_equal(n0.getblockheader(n0.getblockhash(1))['bits'], f'{INITIAL_BITS:08x}')
        assert_equal(n0.getblockheader(n0.getblockhash(144))['bits'], f'{INITIAL_BITS:08x}')
        # Move the receiving node's clock before downloading synthetic blocks.
        # This also avoids treating headers from the other branch as future.
        base_time = n0.getblockheader(n0.getbestblockhash())['time']
        n1.setmocktime(base_time + 1000000)
        self.connect_nodes(1, 0)
        self.sync_blocks()
        self.disconnect_nodes(0, 1)
        fork_bits = self.check_boundary(n0, FORK, activation=True)
        self.log.info('Nonsaturating BC3 activation: %08x -> %08x', INITIAL_BITS, fork_bits)
        assert decode(fork_bits) < decode(encode(LIMIT))
        self.mine_to(n0, FORK, 300)
        assert_equal(n0.getblockheader(n0.getbestblockhash())['bits'], f'{fork_bits:08x}')

        # A faster following epoch must tighten the target normally, without
        # repeating the x51,200 activation adjustment.
        self.mine_to(n0, FORK + EPOCH - 1, 300)
        next_bits = self.check_boundary(n0, FORK + EPOCH)
        self.log.info('First ordinary BC3 retarget: %08x -> %08x', fork_bits, next_bits)
        assert decode(next_bits) < decode(fork_bits)
        self.mine_to(n0, FORK + EPOCH, 300)
        main_tip = n0.getbestblockhash()
        assert_equal(n0.getblockheader(main_tip)['bits'], f'{next_bits:08x}')

        # The competing branch shares the preactivation parent but has a
        # slower postfork epoch. Its next target must use its own timestamps.
        self.mine_to(n1, FORK + EPOCH - 1, 1200)
        alternate_bits = self.check_boundary(n1, FORK + EPOCH)
        self.log.info('Competing branch ordinary target: %08x', alternate_bits)
        assert alternate_bits != next_bits
        self.mine_to(n1, FORK + EPOCH + 12, 1200)
        alternate_tip = n1.getbestblockhash()
        assert int(n1.getblockheader(alternate_tip)['chainwork'], 16) > int(
            n0.getblockheader(main_tip)['chainwork'], 16)
        n0.setmocktime(n1.getblockheader(alternate_tip)['time'] + 600)
        self.connect_nodes(0, 1)
        self.sync_blocks()
        assert_equal(n0.getbestblockhash(), alternate_tip)
        assert_equal(n0.getblockheader(n0.getblockhash(FORK + EPOCH))['bits'], f'{alternate_bits:08x}')

        self.disconnect_nodes(0, 1)
        for option in ['-reindex-chainstate', '-reindex']:
            self.restart_node(0, self.extra_args[0] + [option])
            assert_equal(n0.getbestblockhash(), alternate_tip)
            assert_equal(n0.getblockheader(n0.getblockhash(FORK))['bits'], f'{fork_bits:08x}')
            assert_equal(n0.getblockheader(n0.getblockhash(FORK + EPOCH))['bits'], f'{alternate_bits:08x}')
        self.log.info('Both targets survive the reorg and both reindex modes')


if __name__ == '__main__':
    BC3RetargetTest(__file__).main()
