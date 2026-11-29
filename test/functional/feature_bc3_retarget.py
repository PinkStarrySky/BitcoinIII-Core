#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Real BC3Hash and independent ASERT oracle: reset, mining, branches and disk.

The explicit regtest profile disables both no-retarget and minimum-difficulty
exceptions. All expected targets are calculated independently of templates.
"""
import copy
import os

from test_framework.bc3 import asert_bits, block_work, obsolete_asert_bits, target_from_bits
from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CBlockHeader, HeaderAndShortIDs, msg_block, msg_cmpctblock, msg_headers
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

FORK = 151  # Deliberately between the old 144-block boundaries.
INITIAL_BITS = 0x207fffff
ANCHOR_BITS = 0x2070ffff


class BC3RetargetTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.rpc_timeout = 180
        self.extra_args = [['-test=bc3asert', '-testactivationheight=sha3@144',
                            f'-testactivationheight=bc3@{FORK}', '-bc3hashcache=0', '-fastprune=1']]

    def setup_network(self):
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        self.setup_nodes()

    def make_block(self, parent, timestamp, anchor_parent_time, *, version=None):
        height = parent['height'] + 1
        block = create_block(int(parent['hash'], 16), create_coinbase(height), timestamp)
        block.nVersion = version if version is not None else (0x20000800 if height >= FORK else 0x20001000)
        if height == FORK:
            block.nBits = ANCHOR_BITS
        elif height > FORK:
            block.nBits = asert_bits(ANCHOR_BITS, parent['time'], parent['height'], anchor_parent_time, FORK)
        else:
            block.nBits = int(parent['bits'], 16)
        block.solve()
        return block

    def accept(self, block, *, route='rpc'):
        node = self.nodes[0]
        parent = node.getblockheader(f'{block.hashPrevBlock:064x}')
        if route == 'rpc':
            # Stored lower-work branches have not connected their block bodies
            # yet, so submitblock legitimately reports "inconclusive".
            assert node.submitblock(block.serialize().hex()) in [None, 'inconclusive']
        else:
            peer = node.add_p2p_connection(P2PInterface())
            if route == 'compact':
                compact = HeaderAndShortIDs()
                compact.initialize_from_block(block)
                peer.send_and_ping(msg_cmpctblock(compact.to_p2p()))
            else:
                peer.send_and_ping(msg_block(block))
            self.wait_until(lambda: node.getbestblockhash() == block.hash_hex)
            node.disconnect_p2ps()
        result = node.getblockheader(block.hash_hex)
        assert_equal(int(result['chainwork'], 16), int(parent['chainwork'], 16) + block_work(block.nBits))
        return result

    def reject_wrong_target(self, block, wrong_bits):
        node = self.nodes[0]
        wrong = copy.deepcopy(block)
        wrong.nBits = wrong_bits
        wrong.solve()  # Valid actual BC3Hash proof for the wrong target.
        before = node.getbc3hashinfo()['computations']
        assert_raises_rpc_error(-25, 'bad-diffbits', node.submitheader, CBlockHeader(wrong).serialize().hex())
        assert_equal(node.getbc3hashinfo()['computations'], before)
        if node.getbestblockhash() == f'{block.hashPrevBlock:064x}':
            assert_equal(node.getblocktemplate({'mode': 'proposal', 'data': wrong.serialize().hex(),
                                                'rules': ['segwit']}), 'bad-diffbits')
        assert_equal(node.submitblock(wrong.serialize().hex()), 'bad-diffbits')

    def check_template(self, expected):
        template = self.nodes[0].getblocktemplate({'rules': ['segwit']})
        assert_equal(int(template['bits'], 16), expected)
        assert_equal(template['version'] & 0x1800, 0x800)
        assert_equal(template['vbrequired'], 0x800)
        return template

    def test_bip94(self):
        """The old boundary still constrains timestamps after ASERT takes over."""
        node = self.nodes[0]
        self.restart_node(0, self.extra_args[0] + ['-test=bip94'])
        for height in range(1, 288):
            parent = node.getblockheader(node.getbestblockhash())
            node.setmocktime(parent['time'] + (7200 if height == 287 else 600))
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
        parent = node.getblockheader(node.getbestblockhash())
        reference_time = node.getblockheader(node.getblockhash(FORK - 1))['time']
        expected = asert_bits(ANCHOR_BITS, parent['time'], parent['height'], reference_time, FORK)
        node.setmocktime(parent['time'] - 7200)
        template = self.check_template(expected)
        assert_equal(template['mintime'], parent['time'] - 600)
        assert template['curtime'] >= template['mintime']
        wrong = self.make_block(parent, template['mintime'] - 1, reference_time)
        before = node.getbc3hashinfo()['computations']
        assert_raises_rpc_error(-25, 'time-timewarp-attack', node.submitheader, CBlockHeader(wrong).serialize().hex())
        assert_equal(node.getbc3hashinfo()['computations'], before)
        valid = self.make_block(parent, template['mintime'], reference_time)
        assert_equal(valid.nBits, expected)
        self.accept(valid)
        assert_equal(node.getbestblockhash(), valid.hash_hex)
        self.log.info('ASERT target and independent BIP94 timestamp minimum both enforced at height 288')

    def test_fractional_boundaries(self):
        """Use real proofs around negative/positive half-life and Q31 boundaries."""
        node = self.nodes[0]
        for height in range(1, FORK):
            parent = node.getblockheader(node.getbestblockhash())
            # A late F-1 leaves room above median time for negative residuals.
            node.setmocktime(parent['time'] + (3 * 172800 if height == FORK - 1 else 600))
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
        anchor_parent = node.getblockheader(node.getbestblockhash())
        node.setmocktime(anchor_parent['time'] + 3 * 172800)
        assert target_from_bits(ANCHOR_BITS) >= 1 << 224
        children = []
        for residual in [-172801, -172800, -172799, -86401, -86400, -86399,
                         -301, -300, -1, 0, 1, 7, 300, 86400, 172799, 172800, 172801]:
            anchor = self.make_block(anchor_parent, anchor_parent['time'] + 600 + residual,
                                     anchor_parent['time'])
            parent = self.accept(anchor)
            block = self.make_block(parent, parent['time'] + 600, anchor_parent['time'])
            old_bits = obsolete_asert_bits(ANCHOR_BITS, parent['time'], FORK, anchor_parent['time'], FORK)
            if old_bits != block.nBits:
                self.reject_wrong_target(block, old_bits)
            node.submitheader(CBlockHeader(block).serialize().hex())
            children.append(self.accept(block))
        assert_equal(int(children[1]['bits'], 16), 0x20387fff)  # Exactly one halving.
        assert_equal(int(children[9]['bits'], 16), ANCHOR_BITS)  # Zero residual.
        assert_equal(int(children[-1]['bits'], 16), INITIAL_BITS)  # powLimit clamp.
        # Wide targets have coarse integer chainwork; several siblings tie.
        # Extend the winner so restart/reindex has a unique most-work branch.
        best = node.getblockheader(node.getbestblockhash())
        winner = self.make_block(best, best['time'] + 600, anchor_parent['time'])
        tip = self.accept(winner)['hash']
        for flags in [[], ['-reindex-chainstate'], ['-reindex']]:
            self.restart_node(0, self.extra_args[0] + flags)
            assert_equal(node.getbestblockhash(), tip)
            for child in children:
                assert_equal(node.getblockheader(child['hash'])['bits'], child['bits'])
        self.log.info('Wide Q31 boundary targets and all side branches survive restart and reindex')

    def run_test(self):
        node = self.nodes[0]
        genesis = node.getblockheader(node.getbestblockhash())
        for height in range(1, FORK):
            previous = node.getblockheader(node.getbestblockhash())
            node.setmocktime(previous['time'] + 600)
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
            assert_equal(node.getblockcount(), height)
        assert_equal(node.getblockheader(node.getblockhash(1))['bits'], f'{INITIAL_BITS:08x}')
        common = node.getblockheader(node.getblockhash(FORK - 2))
        anchor_parent = node.getblockheader(node.getbestblockhash())
        self.restart_node(0)  # A clean pre-F index also loads under the new rules.
        self.log.info('Off-boundary fixed reset and candidate timestamp independence')
        for delay in [300, 3600, 86400]:
            node.setmocktime(anchor_parent['time'] + delay)
            self.check_template(ANCHOR_BITS)
        anchor = self.make_block(anchor_parent, anchor_parent['time'] + 300, anchor_parent['time'])
        self.reject_wrong_target(anchor, INITIAL_BITS)
        assert_equal(node.getblocktemplate({'mode': 'proposal', 'data': anchor.serialize().hex(),
                                            'rules': ['segwit']}), None)
        main = self.accept(anchor)
        first_bits = asert_bits(ANCHOR_BITS, main['time'], FORK, anchor_parent['time'], FORK)
        assert first_bits != ANCHOR_BITS
        for delay in [1, 3600, 86400]:
            node.setmocktime(main['time'] + delay)
            self.check_template(first_bits)

        # Different anchors sharing F-1 have different first ASERT targets.
        shared_anchor = self.make_block(anchor_parent, anchor.nTime + 3600, anchor_parent['time'])
        shared = self.accept(shared_anchor)
        shared_next = self.make_block(shared, shared['time'] + 300, anchor_parent['time'])
        assert shared_next.nBits != first_bits
        self.accept(shared_next)

        # Diverge BEFORE F-1. The late reference parent and earlier (but valid
        # above MTP) anchor timestamp make this branch harder and demonstrate
        # that most-work selection can prefer a shorter chain.
        other_parent_block = self.make_block(common, common['time'] + 86400, 0)
        other_parent = self.accept(other_parent_block)
        other_anchor = self.make_block(other_parent, anchor.nTime, other_parent['time'])
        other = self.accept(other_anchor)
        assert_equal(other_anchor.nBits, anchor.nBits)
        assert_equal(other_anchor.nTime, anchor.nTime)
        node.setmocktime(other_parent['time'] + 86400)

        self.log.info('Interleaved branch-specific targets with different F-1 timestamps')
        for i in range(12):
            block = self.make_block(main, main['time'] + 300, anchor_parent['time'],
                                    version=0x20001800 if i % 2 else 0x20000800)
            if i == 0:
                other_bits = asert_bits(ANCHOR_BITS, other['time'], other['height'], other_parent['time'], FORK)
                assert other_bits != block.nBits
                self.reject_wrong_target(block, other_bits)
                old_bits = obsolete_asert_bits(ANCHOR_BITS, main['time'], main['height'], anchor_parent['time'], FORK)
                assert old_bits != block.nBits
                self.reject_wrong_target(block, old_bits)
            # Header-only validation must agree with subsequent full blocks.
            node.submitheader(CBlockHeader(block).serialize().hex())
            main = self.accept(block)
            if i < 9:
                block = self.make_block(other, other['time'] + 300, other_parent['time'])
                if i == 0:
                    self.reject_wrong_target(block, first_bits)
                node.submitheader(CBlockHeader(block).serialize().hex())
                other = self.accept(block)
        assert other['height'] < main['height']
        assert int(other['chainwork'], 16) > int(main['chainwork'], 16)
        assert_equal(node.getbestblockhash(), other['hash'])
        node.invalidateblock(other_parent['hash'])
        assert_equal(node.getbestblockhash(), main['hash'])
        node.reconsiderblock(other_parent['hash'])
        assert_equal(node.getbestblockhash(), other['hash'])

        self.log.info('Actual ASERT full/compact ingress, version rolling, and old epoch boundary')
        wrong = self.make_block(other, other['time'] + 300, other_parent['time'])
        wrong.nBits = obsolete_asert_bits(ANCHOR_BITS, other['time'], other['height'], other_parent['time'], FORK)
        assert wrong.nBits != asert_bits(ANCHOR_BITS, other['time'], other['height'], other_parent['time'], FORK)
        wrong.solve()
        compact = HeaderAndShortIDs()
        compact.initialize_from_block(wrong)
        for message in [msg_headers([CBlockHeader(wrong)]), msg_block(wrong), msg_cmpctblock(compact.to_p2p())]:
            peer = node.add_p2p_connection(P2PInterface())
            before = node.getbc3hashinfo()['computations']
            peer.send_without_ping(message)
            peer.wait_for_disconnect(timeout=30)
            assert_equal(node.getbc3hashinfo()['computations'], before)
            assert_equal(node.getbestblockhash(), other['hash'])
            node.disconnect_p2ps()
        for route in ['full', 'compact']:
            node.setmocktime(other['time'] + 300)  # Compact reconstruction requires a recent tip.
            block = self.make_block(other, other['time'] + 300, other_parent['time'], version=0x20001800)
            other = self.accept(block, route=route)
        while other['height'] < 289:
            expected = asert_bits(ANCHOR_BITS, other['time'], other['height'], other_parent['time'], FORK)
            node.setmocktime(other['time'] + 300)
            self.check_template(expected)
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
            previous = other
            other = node.getblockheader(node.getbestblockhash())
            assert_equal(int(other['bits'], 16), expected)
            assert_equal(int(other['chainwork'], 16), int(previous['chainwork'], 16) + block_work(expected))
        assert_equal(other['height'], 289)
        # Keep enough old, small blockfiles to exercise actual deletion, not
        # merely starting a node with its pruning configuration enabled.
        reached_limit = False
        while other['height'] < 700:
            expected = asert_bits(ANCHOR_BITS, other['time'], other['height'], other_parent['time'], FORK)
            node.setmocktime(other['time'] + (172800 if other['height'] == 289 else 600))
            self.generatetodescriptor(node, 1, 'raw(51)', sync_fun=self.no_op)
            other = node.getblockheader(node.getbestblockhash())
            assert_equal(int(other['bits'], 16), expected)
            reached_limit |= expected == INITIAL_BITS
        assert reached_limit
        tip = other['hash']
        node.invalidateblock(shared_anchor.hash_hex)  # A stored known-invalid side branch must not break startup.
        for flags in [[], ['-reindex-chainstate'], ['-reindex'], ['-prune=1']]:
            self.restart_node(0, self.extra_args[0] + flags)
            assert_equal(node.getbestblockhash(), tip)
            assert_equal(node.getblockhash(0), genesis['hash'])
            assert_equal(node.getblockhash(FORK - 1), other_parent['hash'])
            if '-prune=1' in flags:
                assert node.getblockchaininfo()['pruned']
                node.pruneblockchain(400)
                assert node.getblockchaininfo()['pruneheight'] > 0
                assert_raises_rpc_error(-1, 'Block not available (pruned data)', node.getblock, node.getblockhash(1))
                self.restart_node(0, self.extra_args[0] + flags)
                assert_equal(node.getbestblockhash(), tip)
        self.log.info('ASERT targets, chainwork, competing branches and all disk modes agree')


if __name__ == '__main__':
    BC3RetargetTest(__file__).main()
