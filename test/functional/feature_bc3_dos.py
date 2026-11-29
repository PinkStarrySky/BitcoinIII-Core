#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Bounded, isolated BC3 header adversarial tests with real PoW and node metrics."""
import copy
import ipaddress
import json
import os
from pathlib import Path
import statistics
import sys
import time
from test_framework.bc3 import asert_bits
from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import CBlockHeader, HeaderAndShortIDs, msg_block, msg_blocktxn, msg_cmpctblock, msg_headers, uint256_from_compact
from test_framework.p2p import P2PInterface, p2p_lock
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal


class BC3DoSTest(BitcoinTestFramework):
    def setup_network(self):
        # These limits apply only to this disposable harness and its children.
        # No system service or existing process is reconfigured.
        import resource
        os.environ['BC3_TEST_LOOPBACK_ONLY'] = '1'
        for kind, ceiling in [(resource.RLIMIT_AS, 3 << 30), (resource.RLIMIT_CPU, 300),
                              (resource.RLIMIT_NOFILE, 1024), (resource.RLIMIT_FSIZE, 128 << 20),
                              (resource.RLIMIT_CORE, 0)]:
            soft, hard = resource.getrlimit(kind)
            bounded = ceiling if hard == resource.RLIM_INFINITY else min(ceiling, hard)
            if soft != resource.RLIM_INFINITY:
                bounded = min(bounded, soft)
            resource.setrlimit(kind, (bounded, hard))
        super().setup_network()

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.rpc_timeout = 180
        # Match production's setting: regtest's exhaustive block-index checker
        # scans the whole growing index and obscures hashing/scheduling costs.
        # The separate fork/reorg/reindex test retains that consistency checker.
        # Override the framework's verbose diagnostics and disabled rate limiter
        # so disk/log measurements exercise the default production logging path.
        self.common = ['-testactivationheight=sha3@144', '-testactivationheight=bc3@288',
                       '-maxconnections=32', '-checkblockindex=0', '-debug=0', '-loglevel=debug', '-logratelimit=1']
        if self.options.asert:
            self.common.append('-test=bc3asert')
        self.extra_args = [self.common + ['-bc3hashcache=0']]

    def add_options(self, parser):
        parser.add_argument('--asert', action='store_true', help='Exercise real ASERT instead of explicit no-retarget mode')
        parser.add_argument(
            '--report', help='Destination for public aggregate measurements; defaults to the disposable test directory')

    def skip_test_if_missing_module(self):
        if sys.platform != 'linux':
            raise SkipTest('BC3 resource measurements use Linux /proc and resource limits')

    def write_report(self):
        path = Path(self.options.report) if self.options.report else Path(self.options.tmpdir)/'bc3-dos.json'
        path.write_text(json.dumps(self.results, indent=2)+'\n')

    def resources(self):
        # Only the process created by this test is sampled.
        stat = Path(f'/proc/{self.nodes[0].process.pid}/stat').read_text().split(') ', 1)[1].split()
        status = Path(f'/proc/{self.nodes[0].process.pid}/status').read_text().splitlines()
        rss = next(int(s.split()[1])*1024 for s in status if s.startswith('VmRSS:'))
        peak = next(int(s.split()[1])*1024 for s in status if s.startswith('VmHWM:'))
        files = [p.stat() for p in self.nodes[0].datadir_path.rglob('*') if p.is_file()]
        log_size = (self.nodes[0].chain_path/'debug.log').stat().st_size
        return {'cpu': (int(stat[11])+int(stat[12]))/os.sysconf('SC_CLK_TCK'), 'rss_bytes': rss,
                'peak_rss_bytes': peak, 'disk_bytes': sum(s.st_blocks*512 for s in files), 'log_bytes': log_size}

    def isolation(self):
        """Inspect only the disposable node's socket inodes and RPC peers."""
        node = self.nodes[0]
        inodes = set()
        for fd in Path(f'/proc/{node.process.pid}/fd').iterdir():
            try:
                target = os.readlink(fd)
            except FileNotFoundError:
                continue
            if target.startswith('socket:['):
                inodes.add(target[8:-1])
        listeners = []
        for protocol in ['tcp', 'tcp6']:
            for line in Path(f'/proc/{node.process.pid}/net/{protocol}').read_text().splitlines()[1:]:
                fields = line.split()
                if fields[9] not in inodes or fields[3] != '0A':
                    continue
                encoded, port = fields[1].split(':')
                raw = bytes.fromhex(encoded)
                raw = b''.join(raw[i:i+4][::-1] for i in range(0, len(raw), 4))
                address = ipaddress.ip_address(raw)
                assert address.is_loopback and int(port, 16) not in [38337, 38338]
                listeners.append(f'{address}:{int(port, 16)}')
        assert listeners
        peers = node.getpeerinfo()
        for peer in peers:
            host, port = peer['addr'].rsplit(':', 1)
            assert ipaddress.ip_address(host.strip('[]')).is_loopback
            assert int(port) not in [38337, 38338]
            assert not peer.get('permissions', [])
        return {'listeners': sorted(listeners), 'peer_count': len(peers), 'all_peers_loopback': True,
                'whitelist_permissions': False}

    def headers(self, count, salt):
        node = self.nodes[0]
        tip = node.getblockheader(node.getbestblockhash())
        previous = int(tip['hash'], 16)
        if self.options.asert:
            reference_time = node.getblockheader(node.getblockhash(287))['time']
            # Advance only this isolated node's clock so variable-difficulty
            # header chains stay mineable and their timestamps are not future.
            mocktime = tip['time'] + 601 * (count + 1)
            node.setmocktime(mocktime)
            # Preserve the synthetic clock through this test's restarts.
            self.common = [arg for arg in self.common if not arg.startswith('-mocktime=')]
            self.common.append(f'-mocktime={mocktime}')
        result = []
        for i in range(count):
            header = CBlockHeader()
            header.nVersion = 0x20000800
            header.hashPrevBlock = previous
            header.hashMerkleRoot = (salt << 64) + i + 1
            if self.options.asert:
                header.nTime = tip['time'] + 601 * (i + 1)
                parent_time = result[-1].nTime if result else tip['time']
                header.nBits = asert_bits(0x2070ffff, parent_time, tip['height'] + i, reference_time, 288)
            else:
                header.nTime = tip['time'] + 1 + i // 6
                header.nBits = 0x207fffff

            while header.hash_int > uint256_from_compact(header.nBits):
                header.nNonce += 1

            previous = header.hash_int
            result.append(header)
        return result

    def record(self, label, action):
        node = self.nodes[0]
        topology = self.isolation()
        before = node.getbc3hashinfo()
        start = self.resources()
        then = time.monotonic()
        action()
        elapsed = time.monotonic()-then
        after = node.getbc3hashinfo()
        end = self.resources()
        row = {'case': label, 'mode': after['mode'], 'cache_bytes': after['cache_bytes'], 'cache_entries': after['cache_entries'],
               'logging': 'production categories and rate limiting',
               'table_bytes': after['table_bytes'], 'wall_seconds': elapsed, 'cpu_seconds': end['cpu']-start['cpu'],
               'rss_bytes': end['rss_bytes'], **{k: after[k]-before[k] for k in ['computations', 'hits', 'misses', 'evictions', 'waits']}}
        row.update({'peak_rss_bytes': end['peak_rss_bytes'], 'disk_bytes': end['disk_bytes'],
                    'disk_growth_bytes': end['disk_bytes']-start['disk_bytes'],
                    'log_growth_bytes': end['log_bytes']-start['log_bytes'], 'isolation': topology})
        self.results.append(row)
        self.log.info('%s: %.3fs, %d evaluations', label, elapsed, row['computations'])
        self.write_report()
        return row

    def valid_block(self):
        template = self.nodes[0].getblocktemplate({'rules': ['segwit']})
        block = create_block(int(template['previousblockhash'], 16),
                             create_coinbase(template['height']), template['curtime'])
        block.nVersion = template['version']
        block.nBits = int(template['bits'], 16)
        if self.options.asert:
            # Keep the honest chain near its ideal schedule. The later clock
            # only accommodates the competing header chains; using it here
            # would saturate the next round's target at powLimit.
            parent = self.nodes[0].getblockheader(template['previousblockhash'])
            block.nTime = max(template['mintime'], parent['time'] + 600)
        block.solve()
        return block

    def test_presync(self):
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        headers = self.headers(2100, 55)
        required = int(node.getblockheader(node.getbestblockhash())['chainwork'], 16) + 4100
        self.restart_node(0, self.common + ['-bc3hashcache=0', f'-minimumchainwork={required:064x}'])
        peer = node.add_p2p_connection(P2PInterface())
        for phase in ['presync', 'redownload']:
            for i in [0, 2000]:
                row = self.record(f'{phase} batch {i//2000}',
                                  lambda: peer.send_and_ping(msg_headers(headers[i:i+2000]), timeout=120))
                # One new evaluation per incoming header; previous-last-header
                # bookkeeping may need one extra. Released headers are memoized.
                assert row['computations'] <= len(headers[i:i+2000])+2
        assert_equal(node.getblockchaininfo()['headers'], 2388)
        assert any(t['hash'] == headers[-1].hash_hex for t in node.getchaintips())

    def test_paths(self):
        """Single/repeated full and compact blocks, unknown parents, and shutdown."""
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        for budget in [0, 1]:
            self.restart_node(0, self.common + [f'-bc3hashcache={budget}'])
            peer = node.add_p2p_connection(P2PInterface())
            block = self.valid_block()
            self.record('single valid full block', lambda: peer.send_and_ping(msg_block(block)))
            self.wait_until(lambda: node.getbestblockhash() == block.hash_hex)
            compact = HeaderAndShortIDs()
            compact.initialize_from_block(block)
            for kind, message in [('headers', msg_headers([CBlockHeader(block)])),
                                  ('block', msg_block(block)),
                                  ('compact', msg_cmpctblock(compact.to_p2p()))]:
                row = self.record('known valid replay via '+kind, lambda: peer.send_and_ping(message))
                assert row['computations'] <= (5 if budget == 0 else 0)

            orphan = copy.deepcopy(block)
            orphan.hashPrevBlock = 0x123456789 + budget
            orphan.solve()
            compact.initialize_from_block(orphan)
            for kind, message in [('headers', msg_headers([CBlockHeader(orphan)])),
                                  ('block', msg_block(orphan)),
                                  ('compact', msg_cmpctblock(compact.to_p2p()))]:
                orphan_peer = node.add_p2p_connection(P2PInterface())

                def unknown_parent():
                    if kind == 'block':
                        orphan_peer.send_without_ping(message)
                        orphan_peer.wait_for_disconnect()
                    else:
                        orphan_peer.send_and_ping(message)
                row = self.record('unknown parent via '+kind, unknown_parent)
                assert row['computations'] <= 2
                assert_equal(node.getbestblockhash(), block.hash_hex)
            node.disconnect_p2ps()

        self.restart_node(0, self.common + ['-bc3hashcache=0'])
        peer = node.add_p2p_connection(P2PInterface())
        headers = self.headers(2000, 199)
        peer.send_without_ping(msg_headers(headers))
        time.sleep(.02)
        then = time.monotonic()
        self.stop_node(0)
        elapsed = time.monotonic()-then
        assert elapsed < 15
        self.results.append({'case': 'shutdown with pending 2000-header batch', 'wall_seconds': elapsed})
        self.write_report()
        self.start_node(0, self.common + ['-bc3hashcache=0'])
        assert_equal(node.getblockcount(), 290)

    def test_presync_rollover(self):
        """Release buffered hashes across several batches with the cache off."""
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        # Exceed regtest's actual 7,017-header redownload buffer, including two
        # partial releases before the final batch releases all remaining work.
        headers = self.headers(10010, 255)
        required = int(node.getblockheader(node.getbestblockhash())['chainwork'], 16) + 2 * len(headers)
        self.restart_node(0, self.common + ['-bc3hashcache=0', f'-minimumchainwork={required:064x}'])
        peer = node.add_p2p_connection(P2PInterface())
        for phase in ['presync', 'redownload']:
            for offset in range(0, len(headers), 2000):
                batch = headers[offset:offset + 2000]
                row = self.record(f'{phase} rollover batch {offset // 2000}',
                                  lambda: peer.send_and_ping(msg_headers(batch), timeout=120))
                # Buffered headers must be released using their old memo,
                # without adding thousands of evaluations on the final turn.
                assert row['computations'] <= len(batch) + 2
                if phase == 'redownload' and offset in [6000, 8000]:
                    assert_equal(node.getblockchaininfo()['headers'], 288 + offset + len(batch) - 7017)
        assert_equal(node.getblockchaininfo()['headers'], 288 + len(headers))
        assert any(t['hash'] == headers[-1].hash_hex for t in node.getchaintips())
        assert_equal(node.getblockcount(), 288)

    def test_admission_ordering(self):
        """Check cheap rejection, interrupted continuity, and deferred order."""
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        block = self.valid_block()
        tip = node.getbestblockhash()
        malformed = []
        for bits in [0, 0x20800001, 0x22010000, 0x2100ffff, 0x207ffffe]:
            candidate = copy.deepcopy(block)
            candidate.nBits = bits
            malformed.append((f'target {bits:08x}', candidate))
        candidate = copy.deepcopy(block)
        candidate.nTime = node.getblockheader(tip)['mediantime']
        malformed.append(('old timestamp', candidate))
        candidate = copy.deepcopy(block)
        candidate.hashPrevBlock = int(node.getblockhash(143), 16)
        malformed.append(('premature BC3 selector on historical branch', candidate))
        for label, candidate in malformed:
            compact = HeaderAndShortIDs()
            compact.initialize_from_block(candidate)
            for kind, message in [
                ('headers', msg_headers([CBlockHeader(candidate)])),
                ('block', msg_block(candidate)),
                ('compact', msg_cmpctblock(compact.to_p2p())),
            ]:
                peer = node.add_p2p_connection(P2PInterface())

                def reject():
                    peer.send_without_ping(message)
                    peer.wait_for_disconnect(timeout=120)

                row = self.record(f'{label} via {kind}', reject)
                assert_equal(row['computations'], 0)
                assert_equal(node.getbestblockhash(), tip)
        node.disconnect_p2ps()

        # The second header is checked for continuity before its expensive
        # hash, even though it names an unknown parent and passes admission.
        discontinuous = self.headers(2, 256)
        discontinuous[1].hashPrevBlock ^= 1
        peer = node.add_p2p_connection(P2PInterface())

        def reject_discontinuous():
            peer.send_without_ping(msg_headers(discontinuous))
            peer.wait_for_disconnect(timeout=120)

        row = self.record('discontinuous second header', reject_discontinuous)
        assert_equal(row['computations'], 1)
        assert_equal(node.getblockchaininfo()['headers'], 288)
        node.disconnect_p2ps()

        # Queue another message before the pending batch has drained. Both
        # messages must survive, and the same peer's ordering must be retained.
        headers = self.headers(2000, 257)
        peer = node.add_p2p_connection(P2PInterface())

        def queued_block():
            peer.send_without_ping(msg_headers(headers))
            peer.send_and_ping(msg_block(block), timeout=120)

        row = self.record('full block queued behind deferred headers', queued_block)
        assert 2001 <= row['computations'] <= 2005
        self.wait_until(lambda: node.getbestblockhash() == block.hash_hex)
        assert_equal(node.getblockchaininfo()['headers'], 2288)
        assert any(t['hash'] == headers[-1].hash_hex for t in node.getchaintips())

    def test_invalid_pow_paths(self):
        """Reject a fresh invalid proof on every block-header ingress path."""
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        for budget in [0, 1]:
            self.restart_node(0, self.common + [f'-bc3hashcache={budget}'])
            tip = node.getbestblockhash()
            block = self.valid_block()
            while block.hash_int <= uint256_from_compact(block.nBits):
                block.nNonce += 1
            compact = HeaderAndShortIDs()
            compact.initialize_from_block(block)
            for kind, message in [
                ('headers', msg_headers([CBlockHeader(block)])),
                ('block', msg_block(block)),
                ('compact', msg_cmpctblock(compact.to_p2p())),
            ]:
                peer = node.add_p2p_connection(P2PInterface())

                def send_invalid_proof():
                    peer.send_without_ping(message)
                    peer.wait_for_disconnect(timeout=120)

                row = self.record('invalid proof via ' + kind, send_invalid_proof)
                assert row['computations'] <= 1
                assert_equal(node.getbestblockhash(), tip)
            node.disconnect_p2ps()

    def test_compact_roundtrip(self):
        """Complete BC3 compact blocks after their announcement memo expires."""
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        for budget in [0, 1]:
            self.restart_node(0, self.common + [f'-bc3hashcache={budget}'])
            peer = node.add_p2p_connection(P2PInterface())
            block = self.valid_block()
            compact = HeaderAndShortIDs()
            # Omitting the coinbase forces a separate BLOCKTXN message.
            compact.initialize_from_block(block, prefill_list=[], use_witness=True)
            row = self.record('compact block needing coinbase',
                              lambda: peer.send_and_ping(msg_cmpctblock(compact.to_p2p())))
            assert_equal(row['computations'], 1)
            with p2p_lock:
                request = peer.last_message['getblocktxn'].block_txn_request
                assert_equal(request.blockhash, block.hash_int)
                assert_equal(request.to_absolute(), [0])
            response = msg_blocktxn()
            response.block_transactions.blockhash = block.hash_int
            response.block_transactions.transactions = [block.vtx[0]]
            row = self.record('separate blocktxn completes BC3 block',
                              lambda: peer.send_and_ping(response))
            assert row['computations'] <= (5 if budget == 0 else 0)
            self.wait_until(lambda: node.getbestblockhash() == block.hash_hex)
            row = self.record('unsolicited completed blocktxn replay',
                              lambda: peer.send_and_ping(response))
            assert_equal(row['computations'], 0)

            next_block = self.valid_block()
            compact.initialize_from_block(next_block, prefill_list=[], use_witness=True)
            peer.send_and_ping(msg_cmpctblock(compact.to_p2p()))
            response.block_transactions.blockhash = next_block.hash_int
            response.block_transactions.transactions = [block.vtx[0]]
            row = self.record('blocktxn with wrong coinbase', lambda: peer.send_and_ping(response))
            assert_equal(row['computations'], 0)
            assert_equal(node.getbestblockhash(), block.hash_hex)

            def repeat_failed_reconstruction():
                peer.send_without_ping(response)
                peer.wait_for_disconnect(timeout=120)

            row = self.record('repeat failed blocktxn reconstruction', repeat_failed_reconstruction)
            assert_equal(row['computations'], 0)
            honest = node.add_p2p_connection(P2PInterface())
            honest.send_and_ping(msg_block(next_block))
            self.wait_until(lambda: node.getbestblockhash() == next_block.hash_hex)
            node.disconnect_p2ps()

    def test_fairness(self):
        """Small reproducible comparison for a test-only unsliced control build."""
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        headers = self.headers(2000, 211)
        attacker = node.add_p2p_connection(P2PInterface())
        honest = node.add_p2p_connection(P2PInterface())
        block = self.valid_block()

        def attack():
            attacker.send_without_ping(msg_headers(headers))
            # Ensure the attacker has started before delivering honest work.
            time.sleep(.03)
            then = time.monotonic()
            honest.send_without_ping(msg_block(block))
            rpc_times, template_times = [], []
            while time.monotonic()-then < 20:
                start = time.monotonic()
                tip = node.getbestblockhash()
                rpc_times.append(time.monotonic()-start)
                start = time.monotonic()
                node.getblocktemplate({'rules': ['segwit']})
                template_times.append(time.monotonic()-start)
                if tip == block.hash_hex:
                    break
                time.sleep(.01)
            assert_equal(tip, block.hash_hex)
            self.results.append({'case': 'honest progress during cold batch', 'honest_block_seconds': time.monotonic()-then,
                                 'rpc_max_seconds': max(rpc_times), 'template_max_seconds': max(template_times)})
            attacker.sync_with_ping(timeout=120)
        self.record('cold batch and honest block', attack)

    def test_many_peers(self):
        """Precomputed distinct cold work from twelve peers, with honest mining.

        Provisional acceptance budgets are fixed before generating the load:
        honest-tip latency <5 s, individual RPC/template latency <2 s, and
        victim RSS <1 GiB. A limit failure is reported before the assertion.
        """
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        tip_height = 288
        for round_index, budget in enumerate([0, 1, 64]):
            self.restart_node(0, self.common + [f'-bc3hashcache={budget}'])
            # All expensive generation finishes before the measured attack.
            # Distinct chains avoid duplicate-cache hits and exceed a 1 MiB
            # cache's capacity. No workload can reach the permanent node.
            workloads = [self.headers(1000, 1000 + round_index * 12 + i) for i in range(12)]
            attackers = [node.add_p2p_connection(P2PInterface()) for _ in workloads]
            honest = node.add_p2p_connection(P2PInterface())
            block = self.valid_block()
            budget_row = {
                'case': 'twelve-peer provisional acceptance budgets', 'cache_mib': budget,
                'attacker_count': 12, 'distinct_headers': 12000,
                'max_honest_tip_seconds': 5, 'max_rpc_template_seconds': 2,
                'max_victim_rss_bytes': 1 << 30,
            }
            self.results.append(budget_row)
            self.write_report()

            def concurrent():
                initial_computations = node.getbc3hashinfo()['computations']
                offered = time.monotonic()
                for attacker, headers in zip(attackers[:6], workloads[:6]):
                    attacker.send_without_ping(msg_headers(headers))
                self.wait_until(lambda: node.getbc3hashinfo()['computations'] > initial_computations, timeout=10)
                for attacker, headers in zip(attackers[6:], workloads[6:]):
                    attacker.send_without_ping(msg_headers(headers))
                offer_seconds = time.monotonic() - offered
                then = time.monotonic()
                honest.send_without_ping(msg_block(block))
                rpc_times, template_times = [], []
                tip = None
                while time.monotonic() - then < 5:
                    start = time.monotonic()
                    tip = node.getbestblockhash()
                    rpc_times.append(time.monotonic() - start)
                    start = time.monotonic()
                    node.getblocktemplate({'rules': ['segwit']})
                    template_times.append(time.monotonic() - start)
                    if tip == block.hash_hex:
                        break
                    time.sleep(.01)
                honest_seconds = time.monotonic() - then
                progress = {
                    'case': 'honest progress during twelve distinct cold batches', 'cache_mib': budget,
                    'offered_headers': 12000, 'offer_seconds': offer_seconds,
                    'honest_block_seconds': honest_seconds, 'accepted_honest_block': tip == block.hash_hex,
                    'rpc_max_seconds': max(rpc_times), 'template_max_seconds': max(template_times),
                }
                self.results.append(progress)
                self.write_report()
                assert tip == block.hash_hex and honest_seconds < 5, progress
                assert max(rpc_times + template_times) < 2, progress
                for attacker in attackers:
                    attacker.sync_with_ping(timeout=120)
                assert self.resources()['peak_rss_bytes'] < 1 << 30
                # Useful work must also continue after every attack batch drains.
                second = self.valid_block()
                honest.send_and_ping(msg_block(second), timeout=15)
                self.wait_until(lambda: node.getbestblockhash() == second.hash_hex, timeout=5)

            row = self.record('twelve peers with distinct 1000-header chains', concurrent)
            assert row['computations'] >= 12000
            assert row['peak_rss_bytes'] < 1 << 30
            tip_height += 2
            assert_equal(node.getblockcount(), tip_height)
            tip = node.getbestblockhash()
            node.disconnect_p2ps()
            then = time.monotonic()
            self.stop_node(0)
            shutdown_seconds = time.monotonic() - then
            self.results.append({'case': 'twelve-peer clean shutdown', 'cache_mib': budget,
                                 'wall_seconds': shutdown_seconds})
            self.write_report()
            assert shutdown_seconds < 15
            self.start_node(0, self.common + [f'-bc3hashcache={budget}'])
            assert_equal(node.getbestblockhash(), tip)

    def run_test(self):
        self.results = []
        node = self.nodes[0]
        self.generatetodescriptor(node, 288, 'raw(51)')
        for salt, (mode, budget) in enumerate([('compact', 0), ('compact', 64), ('fast', 0), ('fast', 64)], 1):
            self.restart_node(0, self.common + [f'-bc3hashmode={mode}', f'-bc3hashcache={budget}'])
            self.log.info('Preparing 2000 fresh headers; none can have been cached by block-index loading')
            headers = self.headers(2000, salt)
            peer = node.add_p2p_connection(P2PInterface())
            self.record('2000 headers, cold', lambda: peer.send_and_ping(msg_headers(headers), timeout=120))
            replay = self.record('2000 headers, replay', lambda: peer.send_and_ping(msg_headers(headers), timeout=120))
            if budget == 0:
                assert_equal(replay['computations'], 2000)
            else:
                assert replay['computations'] < 10  # allow rare set-associative eviction
            assert any(t['hash'] == headers[-1].hash_hex for t in node.getchaintips())

            self.log.info('Honest block and RPC progress while two peers send full batches')
            attacker = node.add_p2p_connection(P2PInterface())
            honest = node.add_p2p_connection(P2PInterface())
            block = self.valid_block()

            def concurrent():
                peer.send_without_ping(msg_headers(headers))
                attacker.send_without_ping(msg_headers(headers))
                then = time.monotonic()
                honest.send_without_ping(msg_block(block))
                latencies = []
                while time.monotonic()-then < 15:
                    start = time.monotonic()
                    tip = node.getbestblockhash()
                    latencies.append(time.monotonic()-start)
                    if tip == block.hash_hex:
                        break
                    time.sleep(.01)
                assert_equal(tip, block.hash_hex)
                self.results.append({'case': 'honest progress under two full batches', 'mode': mode, 'cache_mib': budget,
                                     'honest_block_seconds': time.monotonic()-then, 'rpc_max_seconds': max(latencies),
                                     'rpc_median_seconds': statistics.median(latencies)})
                peer.sync_with_ping(timeout=120)
                attacker.sync_with_ping(timeout=120)
            self.record('two peers plus honest block', concurrent)

            for bad_at in [0, 999, 1999]:
                bad = copy.deepcopy(headers)
                bad[bad_at].nNonce += 1

                while bad[bad_at].hash_int <= uint256_from_compact(bad[bad_at].nBits):
                    bad[bad_at].nNonce += 1

                invalid = node.add_p2p_connection(P2PInterface())

                def invalid_pow():
                    invalid.send_without_ping(msg_headers(bad))
                    invalid.wait_for_disconnect(timeout=120)
                row = self.record(f'invalid proof at {bad_at}', invalid_pow)
                assert row['computations'] <= bad_at+1

            for kind in ['headers', 'block', 'compact']:
                malformed = copy.deepcopy(block)
                malformed.nBits = 0x22010000

                bad_peer = node.add_p2p_connection(P2PInterface())
                if kind == 'headers':
                    message = msg_headers([CBlockHeader(malformed)])
                elif kind == 'block':
                    message = msg_block(malformed)
                else:
                    compact = HeaderAndShortIDs()
                    compact.initialize_from_block(malformed)
                    message = msg_cmpctblock(compact.to_p2p())

                def bad_target():
                    bad_peer.send_without_ping(message)
                    bad_peer.wait_for_disconnect(timeout=120)
                row = self.record('malformed target via '+kind, bad_target)
                assert_equal(row['computations'], 0)
            node.disconnect_p2ps()

        # A real-node working set >3 times a tiny shared cache, with bounded
        # wall time, peer count, memory and header-only disk use.
        self.restart_node(0, self.common + ['-bc3hashcache=1'])
        count = self.nodes[0].getbc3hashinfo()['cache_entries']*3 + 1
        self.log.info('Preparing %d distinct headers to churn a 1 MiB cache', count)
        churn = self.headers(count, 99)
        peer = node.add_p2p_connection(P2PInterface())

        def pass_all():
            for i in range(0, len(churn), 2000):
                peer.send_and_ping(msg_headers(churn[i:i+2000]), timeout=120)
        self.record('cache churn, first pass', pass_all)
        row = self.record('cache churn, second pass', pass_all)
        assert row['evictions'] > 0
        assert any(t['hash'] == churn[-1].hash_hex for t in node.getchaintips())


if __name__ == '__main__':
    BC3DoSTest(__file__).main()
