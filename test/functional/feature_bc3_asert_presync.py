#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Force ASERT low-work presync/redownload, including reference-message splits.

All headers have real PoW. No peer has noban permissions. A 2,000-header
message ends exactly at F-1; F arrives in the next message. RPC/header index
state and explicit phase logs prove that the two-stage path actually ran.
"""
import copy
import os

from test_framework.bc3 import asert_bits, bits_from_target, block_work, obsolete_asert_bits, target_from_bits
from test_framework.messages import CBlockHeader, msg_headers
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

FORK = 2002
LAST = 4101
ANCHOR_BITS = 0x2070ffff
LIMIT = (1 << 255) - 1


class BC3ASERTPresyncTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.setup_clean_chain = True
        self.rpc_timeout = 240
        self.common = ['-test=bc3asert', '-testactivationheight=sha3@144',
                       f'-testactivationheight=bc3@{FORK}', '-bc3hashcache=0', '-checkblockindex=0']
        self.extra_args = [self.common] * self.num_nodes

    def setup_network(self):
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        self.setup_nodes()

    def make_headers(self):
        genesis = self.nodes[0].getblockheader(self.nodes[0].getbestblockhash())
        headers = []
        timestamps = [genesis['time']]
        chainwork = [int(genesis['chainwork'], 16)]
        previous = int(genesis['hash'], 16)
        for height in range(1, LAST + 1):
            header = CBlockHeader()
            header.nVersion = 0x20000800 if height >= FORK else 0x20001000 if height >= 144 else 0x20000000
            header.hashPrevBlock = previous
            header.hashMerkleRoot = height
            header.nTime = timestamps[-1] + (607 if height >= FORK else 600)
            if height in [1, 144]:
                header.nBits = 0x207fffff
            elif height == FORK:
                header.nBits = ANCHOR_BITS
            elif height > FORK:
                header.nBits = asert_bits(ANCHOR_BITS, timestamps[-1], height - 1, timestamps[FORK - 1], FORK)
            elif height % 144 == 0:
                target = target_from_bits(headers[-1].nBits) * (timestamps[-1] - timestamps[height - 144]) // 86400
                header.nBits = bits_from_target(min(LIMIT, target))
            else:
                header.nBits = headers[-1].nBits
            while header.hash_int > target_from_bits(header.nBits):
                header.nNonce += 1
            previous = header.hash_int
            timestamps.append(header.nTime)
            chainwork.append(chainwork[-1] + block_work(header.nBits))
            headers.append(header)
        return headers, chainwork

    def send(self, peer, batch):
        node = self.nodes[peer.node_number]
        before = node.getbc3hashinfo()['computations']
        peer.send_and_ping(msg_headers(batch), timeout=180)
        # Expensive proof work must stay linear in the offered batch, including
        # final buffered release when the global digest cache is disabled.
        assert node.getbc3hashinfo()['computations'] - before <= len(batch) + 3

    def peer(self, index):
        peer = self.nodes[index].add_p2p_connection(P2PInterface())
        peer.node_number = index
        return peer

    def presync(self, index, prefix, headers):
        node = self.nodes[index]
        peer = self.peer(index)
        batches = [headers[i:i + 2000] for i in range(prefix, len(headers), 2000)]
        self.send(peer, batches[0])
        assert_equal(node.getpeerinfo()[0]['presynced_headers'], prefix + 2000)
        assert_equal(node.getblockchaininfo()['headers'], prefix)
        with node.assert_debug_log(['reached sufficient work', 'redownloading from height=']):
            for batch in batches[1:]:
                self.send(peer, batch)
        assert_equal(node.getblockchaininfo()['headers'], prefix)
        return peer, batches

    def run_test(self):
        self.log.info('Generate real SHA256d, SHA3 and changing ASERT BC3Hash headers')
        headers, chainwork = self.make_headers()
        assert headers[FORK].nBits != ANCHOR_BITS
        required = chainwork[-1] - 1
        prefixes = [1, FORK - 1, FORK]
        for index, prefix in enumerate(prefixes):
            node = self.nodes[index]
            node.setmocktime(headers[-1].nTime + 600)
            peer = self.peer(index)
            for offset in range(0, prefix, 2000):
                self.send(peer, headers[offset:min(prefix, offset + 2000)])
            assert_equal(node.getblockchaininfo()['headers'], prefix)
            node.disconnect_p2ps()
            self.restart_node(index, self.common + [f'-minimumchainwork={required:064x}'])
            node.setmocktime(headers[-1].nTime + 600)

        node = self.nodes[0]
        self.log.info('Interrupt redownload before release; reconnect and rebuild reference context')
        peer, batches = self.presync(0, 1, headers)
        self.send(peer, batches[0])
        assert_equal(node.getblockchaininfo()['headers'], 1)
        node.disconnect_p2ps()

        self.log.info('Wrong target with valid BC3Hash proof must fail exact presync and redownload')
        wrong_headers = []
        for offset in [0, 1]:  # Check the fixed reset AND the first ASERT target.
            wrong = copy.deepcopy(headers[FORK - 1 + offset])
            if offset == 0:
                wrong.nBits -= 1
            else:
                # The obsolete cubic produces valid PoW but the wrong exact
                # consensus target, in presync and in the second download.
                wrong.nBits = obsolete_asert_bits(ANCHOR_BITS, headers[FORK - 1].nTime,
                                                  FORK, headers[FORK - 2].nTime, FORK)
                assert wrong.nBits != headers[FORK].nBits
            while wrong.hash_int > target_from_bits(wrong.nBits):
                wrong.nNonce += 1
            assert wrong.hash_int <= target_from_bits(wrong.nBits)
            wrong_headers.append(wrong)
            for phase in ['presync', 'redownload']:
                if phase == 'presync':
                    peer = self.peer(0)
                    self.send(peer, batches[0])
                else:
                    peer, batches = self.presync(0, 1, headers)
                    self.send(peer, batches[0])
                # End at the malformed target, preserving message continuity
                # so difficulty validation (not linkage) is what rejects it.
                invalid = batches[1][:offset] + [wrong]
                with node.assert_debug_log([f'invalid difficulty transition at height={FORK + offset} ({phase} phase)']):
                    self.send(peer, invalid)
                assert_equal(node.getblockchaininfo()['headers'], 1)
                node.disconnect_p2ps()

        self.log.info('Complete both phases starting before F, exactly at F, and after F')
        for index, prefix in enumerate(prefixes):
            node = self.nodes[index]
            peer, batches = self.presync(index, prefix, headers)
            with node.assert_debug_log(['Initial headers sync complete', 'releasing all']):
                for batch in batches:
                    self.send(peer, batch)
            assert_equal(node.getblockchaininfo()['headers'], LAST)
            tip = node.getblockheader(headers[-1].hash_hex)
            assert_equal(int(tip['chainwork'], 16), chainwork[-1])
            assert_equal(tip['bits'], f'{headers[-1].nBits:08x}')
            for wrong in wrong_headers:
                before = node.getbc3hashinfo()['computations']
                assert_raises_rpc_error(-25, 'bad-diffbits', node.submitheader, wrong.serialize().hex())
                assert_equal(node.getbc3hashinfo()['computations'], before)
            assert_equal(node.getblockcount(), 0)  # These are genuine header-only paths.
            node.disconnect_p2ps()
        self.log.info('Presync, redownload and indexed validation agree on exact targets and chainwork')


if __name__ == '__main__':
    BC3ASERTPresyncTest(__file__).main()
