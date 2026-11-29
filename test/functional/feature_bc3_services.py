#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Wallet, ZMQ and GBT longpoll compatibility across both BC3 PoW forks."""

from collections import defaultdict, deque
import ctypes
import ctypes.util
from decimal import Decimal
import errno
from io import BytesIO
import struct
import threading
import time

from test_framework.messages import CBlock, COIN, hash256, tx_from_hex, uint256_from_compact
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal, get_rpc_proxy


class ZMQSubscriber:
    """Minimal SUB client using the same system libzmq as the node.

    This test needs only three-frame notifications; using the stable C API
    avoids requiring a separately downloaded Python binding on review hosts.
    No publishers, outbound network peers, or dynamic message allocations.
    """

    def __init__(self, library, endpoint, topics):
        self.lib = ctypes.CDLL(library)
        self.context = None
        self.socket = None
        pointer, integer, size = ctypes.c_void_p, ctypes.c_int, ctypes.c_size_t
        for name, arguments, result in (
            ('zmq_ctx_new', [], pointer), ('zmq_ctx_term', [pointer], integer),
            ('zmq_socket', [pointer, integer], pointer), ('zmq_close', [pointer], integer),
            ('zmq_connect', [pointer, ctypes.c_char_p], integer),
            ('zmq_setsockopt', [pointer, integer, pointer, size], integer),
            ('zmq_getsockopt', [pointer, integer, pointer, ctypes.POINTER(size)], integer),
            ('zmq_recv', [pointer, pointer, size, integer], integer),
            ('zmq_errno', [], integer),
        ):
            function = getattr(self.lib, name)
            function.argtypes, function.restype = arguments, result
        # Constants are stable public values from zmq.h. A single bounded
        # buffer is sufficient for raw blocks, transactions and small frames.
        self.buffer = ctypes.create_string_buffer(4_000_000)
        try:
            self.context = self.lib.zmq_ctx_new()
            assert self.context
            self.socket = self.lib.zmq_socket(self.context, 2)  # ZMQ_SUB
            assert self.socket
            for option, value in ((17, 0), (27, 250)):  # LINGER, RCVTIMEO
                setting = integer(value)
                assert_equal(self.lib.zmq_setsockopt(self.socket, option,
                             ctypes.byref(setting), ctypes.sizeof(setting)), 0)
            for topic in topics:
                encoded = topic.encode()
                assert_equal(self.lib.zmq_setsockopt(self.socket, 6,
                             ctypes.c_char_p(encoded), len(encoded)), 0)  # SUBSCRIBE
            assert_equal(self.lib.zmq_connect(self.socket, endpoint.encode()), 0)
        except BaseException:
            self.close()
            raise

    def recv_multipart(self):
        frames = []
        while True:
            received = self.lib.zmq_recv(self.socket, self.buffer, len(self.buffer), 0)
            if received < 0:
                error = self.lib.zmq_errno()
                if not frames and error == errno.EAGAIN:
                    raise TimeoutError('No ZMQ message available')
                raise OSError(error, 'ZMQ receive failed')
            assert received <= len(self.buffer), 'ZMQ frame exceeds the bounded test buffer'
            frames.append(bytes(self.buffer[:received]))
            more = ctypes.c_int()
            length = ctypes.c_size_t(ctypes.sizeof(more))
            assert_equal(self.lib.zmq_getsockopt(self.socket, 13,
                         ctypes.byref(more), ctypes.byref(length)), 0)  # RCVMORE
            if not more.value:
                assert_equal(len(frames), 3)
                return frames
            assert len(frames) < 3, 'Unexpected extra ZMQ notification frame'

    def close(self):
        if self.socket:
            assert_equal(self.lib.zmq_close(self.socket), 0)
            self.socket = None
        if self.context:
            assert_equal(self.lib.zmq_ctx_term(self.context), 0)
            self.context = None


class TemplateLongpoll(threading.Thread):
    def __init__(self, node, timeout):
        super().__init__(daemon=True)
        self.previous = node.getblocktemplate({'rules': ['segwit']})
        self.rpc = get_rpc_proxy(node.url, node.index, timeout=timeout, coveragedir=node.coverage_dir)
        self.result = None
        self.error = None

    def run(self):
        try:
            self.result = self.rpc.getblocktemplate({'rules': ['segwit'], 'longpollid': self.previous['longpollid']})
        except Exception as error:
            self.error = error


class BC3ServicesTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.supports_cli = False
        self.rpc_timeout = 120
        self.wallet_names = [False, False]
        common = ['-testactivationheight=sha3@144', '-testactivationheight=bc3@288']
        if self.options.asert:
            common.append('-test=bc3asert')
        self.extra_args = [common + ['-bc3hashmode=compact', '-bc3hashcache=0'],
                           common + ['-bc3hashmode=fast', '-bc3hashcache=1']]

    def add_options(self, parser):
        parser.add_argument('--asert', action='store_true', help='Exercise the real ASERT test profile')

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()
        self.skip_if_no_bitcoind_zmq()
        self.zmq_library = ctypes.util.find_library('zmq')
        if self.zmq_library is None:
            raise SkipTest('System libzmq is required for the ZMQ subscriber')

    def start_notifications(self):
        socket_path = self.nodes[0].datadir_path / 'services.sock'
        assert len(str(socket_path).encode()) < 90, 'Use a shorter private test directory for the Unix socket'
        publisher = 'unix:' + str(socket_path)
        self.topics = ('hashblock', 'rawblock', 'hashtx', 'rawtx')
        self.restart_node(0, self.extra_args[0] + [f'-zmqpub{topic}={publisher}' for topic in self.topics])
        self.connect_nodes(1, 0)
        self.sync_all()
        self.subscriber = ZMQSubscriber(self.zmq_library, 'ipc://' + str(socket_path), self.topics)
        self.notifications = defaultdict(deque)
        self.sequences = {}
        configured = self.nodes[0].getzmqnotifications()
        assert_equal({entry['type'] for entry in configured}, {'pub' + topic for topic in self.topics})
        assert all(entry['address'] == 'ipc://' + str(socket_path) for entry in configured)

    def notification(self, topic, predicate, timeout=15):
        deadline = time.monotonic() + timeout * self.options.timeout_factor
        while time.monotonic() < deadline:
            for body in list(self.notifications[topic]):
                if predicate(body):
                    self.notifications[topic].remove(body)
                    return body
            try:
                received_topic, body, sequence = self.subscriber.recv_multipart()
            except TimeoutError:
                continue
            name = received_topic.decode()
            assert name in self.topics
            counter = struct.unpack('<I', sequence)[0]
            if name in self.sequences:
                assert_equal(counter, self.sequences[name])
            self.sequences[name] = counter + 1
            self.notifications[name].append(body)
            assert sum(map(len, self.notifications.values())) < 5000
        raise TimeoutError(f'Timed out waiting for ZMQ {topic}')

    def check_transaction_notification(self, txid):
        assert_equal(self.notification('hashtx', lambda body: body.hex() == txid).hex(), txid)

        def matches(body):
            tx = tx_from_hex(body.hex())

            return tx.txid_hex == txid

        raw = self.notification('rawtx', matches)
        decoded = self.nodes[0].decoderawtransaction(raw.hex())
        assert_equal(decoded['txid'], txid)

    def check_block_notification(self, block_hash, timeout=15):
        assert_equal(self.notification('hashblock', lambda body: body.hex() == block_hash, timeout).hex(), block_hash)
        expected_raw = self.nodes[0].getblock(block_hash, 0)
        raw = self.notification('rawblock', lambda body: body.hex() == expected_raw, timeout)
        block = CBlock()
        block.deserialize(BytesIO(raw))
        assert_equal(block.hash_hex, block_hash)
        info = self.nodes[0].getblock(block_hash)
        height = info['height']
        mask = 0x800 if height >= 288 else 0x1000 if height >= 144 else 0
        assert_equal(block.nVersion & 0x1800, mask)
        if height >= 144:
            assert hash256(raw[:80])[::-1].hex() != block_hash
        for txid in info['tx']:
            self.check_transaction_notification(txid)

    def mine(self, node, count=1):
        hashes = self.generatetoaddress(node, count, self.mining_address)
        for block_hash in hashes:
            self.check_block_notification(block_hash)
        return hashes

    def longpoll_after(self, action, height, mask, intermediate_heights=()):
        node = self.nodes[0]
        poll = TemplateLongpoll(node, 30 * self.options.timeout_factor)
        self.longpolls.append(poll)
        with node.assert_debug_log(['ThreadRPCServer method=getblocktemplate'], timeout=5):
            poll.start()
        poll.join(0.1)
        assert poll.is_alive(), 'GBT longpoll returned before the chain changed'
        result = action()
        poll.join(15 * self.options.timeout_factor)
        assert not poll.is_alive(), 'GBT longpoll did not wake after the chain changed'
        if poll.error is not None:
            raise poll.error
        template = poll.result
        # Reorganizations can wake longpoll between individual disconnects or
        # connects. Such a template is valid for its own parent; a subsequent
        # ordinary GBT must reflect the final active tip.
        assert template['height'] in (height, *intermediate_heights)
        notified_mask = 0x800 if template['height'] >= 288 else 0x1000 if template['height'] >= 144 else 0
        assert_equal(template['vbrequired'], notified_mask)
        assert_equal(template['version'] & 0x1800, notified_mask)
        assert_equal(node.getblockheader(template['previousblockhash'])['height'] + 1, template['height'])
        assert_equal(int(template['target'], 16), uint256_from_compact(int(template['bits'], 16)))
        assert template['longpollid'] != poll.previous['longpollid']
        final_template = node.getblocktemplate({'rules': ['segwit']})
        assert_equal(final_template['height'], height)
        assert_equal(final_template['vbrequired'], mask)
        assert_equal(final_template['version'] & 0x1800, mask)
        assert_equal(final_template['previousblockhash'], node.getbestblockhash())
        return result

    def run_test(self):
        self.subscriber = None
        self.longpolls = []
        try:
            self.test_services()
        finally:
            if any(poll.is_alive() for poll in self.longpolls):
                self.stop_node(0)
                for poll in self.longpolls:
                    poll.join(5)
            if self.subscriber is not None:
                self.subscriber.close()

    def test_services(self):
        n0, n1 = self.nodes
        n0.createwallet('alice', descriptors=True, load_on_startup=True)
        n1.createwallet('bob', descriptors=True, load_on_startup=True)
        alice = n0.get_wallet_rpc('alice')
        bob = n1.get_wallet_rpc('bob')
        self.mining_address = alice.getnewaddress('', 'bech32')
        self.generatetoaddress(n0, 138, self.mining_address)
        self.start_notifications()
        alice = n0.get_wallet_rpc('alice')

        # PUB/SUB subscription establishment is asynchronous. Synchronize with
        # real blocks before either activation; retries remain strictly bounded.
        for attempt in range(3):
            block_hash = self.generatetoaddress(n0, 1, self.mining_address)[0]
            try:
                self.check_block_notification(block_hash, timeout=1)
                break
            except TimeoutError:
                if attempt == 2:
                    raise
        self.mine(n0, 142 - n0.getblockcount())
        self.log.info('GBT longpoll changes from SHA256d to SHA3-256t; ZMQ preserves block IDs')
        self.longpoll_after(lambda: self.mine(n1), 144, 0x1000)
        self.longpoll_after(lambda: self.mine(n0), 145, 0x1000)
        self.mine(n0, 286 - n0.getblockcount())

        self.log.info('GBT longpoll changes to BC3Hash, including the required version bit and target')
        pre_fork = self.longpoll_after(lambda: self.mine(n1), 288, 0x800)[0]
        self.log.info('Create, fund and sign a wallet PSBT and relay a precise BC3 amount')
        bob_address = bob.getnewaddress('', 'bech32')
        amount = Decimal('1.25000001')
        funded = alice.walletcreatefundedpsbt([], [{bob_address: amount}], 0, {
                                              'fee_rate': Decimal('2'), 'replaceable': True})
        signed = alice.walletprocesspsbt(funded['psbt'])
        assert signed['complete']
        finalized = n0.finalizepsbt(signed['psbt'])
        assert finalized['complete']
        payment = n0.sendrawtransaction(finalized['hex'])
        self.sync_mempools()
        self.check_transaction_notification(payment)
        decoded = n0.decoderawtransaction(finalized['hex'])
        assert_equal(sum(output['value'] for output in decoded['vout']
                     if output['scriptPubKey'].get('address') == bob_address), amount)
        fee = n0.getmempoolentry(payment)['fees']['base']
        assert_equal(fee, funded['fee'])
        fee_units = fee * COIN
        assert fee_units == fee_units.to_integral_value()
        assert 2 * decoded['vsize'] <= fee_units <= 2 * (decoded['vsize'] + 2 * len(decoded['vin']) + 2)
        assert_equal(alice.gettransaction(payment)['amount'], -amount)
        assert_equal(alice.gettransaction(payment)['fee'], -fee)
        assert 'BC3' in alice.help('sendtoaddress')

        first_bc3 = self.longpoll_after(lambda: self.mine(n1), 289, 0x800)[0]
        assert_equal(n0.getblock(first_bc3)['height'], 288)
        assert_equal(bob.gettransaction(payment)['confirmations'], 1)
        assert_equal(bob.getbalance(), amount)
        self.log.info('Spend a confirmed post-fork wallet output; compact and fast nodes agree')
        returned = Decimal('0.5')
        return_address = alice.getnewaddress('', 'bech32')
        spend = bob.sendtoaddress(return_address, returned, fee_rate=Decimal('2'))
        self.sync_mempools()
        self.check_transaction_notification(spend)
        spend_fee = -bob.gettransaction(spend)['fee']
        self.mine(n0)
        assert_equal(bob.gettransaction(spend)['confirmations'], 1)
        assert_equal(alice.gettransaction(spend)['amount'], returned)
        assert_equal(bob.getbalance(), amount - returned - spend_fee)
        assert_equal(n0.getbc3hashinfo()['mode'], 'compact')
        assert_equal(n1.getbc3hashinfo()['mode'], 'fast')
        assert n0.getbc3hashinfo()['computations'] > 0
        assert n1.getbc3hashinfo()['computations'] > 0

        self.log.info('GBT and wallet state recover when a reorg crosses BC3 activation in both directions')
        self.disconnect_nodes(0, 1)
        self.longpoll_after(lambda: n0.invalidateblock(pre_fork), 287, 0x1000, (288, 289))
        assert_equal(n0.getblockcount(), 286)
        assert_equal(alice.gettransaction(payment)['confirmations'], 0)
        self.longpoll_after(lambda: n0.reconsiderblock(pre_fork), 290, 0x800, (288, 289))
        assert_equal(n0.getblockcount(), 289)
        assert_equal(alice.gettransaction(payment)['confirmations'], 2)
        assert_equal(alice.gettransaction(spend)['confirmations'], 1)
        self.connect_nodes(0, 1)
        self.sync_all()
        assert_equal(n0.getbestblockhash(), n1.getbestblockhash())


if __name__ == '__main__':
    BC3ServicesTest(__file__).main()
