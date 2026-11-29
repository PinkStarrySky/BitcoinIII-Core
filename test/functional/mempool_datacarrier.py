#!/usr/bin/env python3
# Copyright (c) 2020-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test datacarrier functionality"""
from test_framework.messages import (
    CTxOut,
    MAX_OP_RETURN_RELAY,
)
from test_framework.script import (
    CScript,
    OP_RETURN,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import TestNode
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)
from test_framework.wallet import MiniWallet

from random import randbytes

# Exercise a configured limit above the restored 83-byte default.
CUSTOM_DATACARRIER_ARG = 100

class DataCarrierTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 4
        self.extra_args = [
            [], # default is one NULL_DATA output of at most 83 script bytes
            ["-datacarrier=0"], # no relay of datacarrier
            ["-datacarrier=1", f"-datacarriersize={CUSTOM_DATACARRIER_ARG}"],
            ["-datacarrier=1", "-datacarriersize=2"],
        ]

    def test_null_data_outputs(self, node: TestNode, payloads, success: bool, reject_reason="datacarrier") -> None:
        # Use confirmed inputs so differing relay policies do not make success
        # depend on the propagation of a previous test transaction's parent.
        tx = self.wallet.create_self_transfer(fee_rate=0, confirmed_only=True)["tx"]
        for payload in payloads:
            data = [] if payload is None else [payload]
            tx.vout.append(CTxOut(nValue=0, scriptPubKey=CScript([OP_RETURN] + data)))
        tx.vout[0].nValue -= tx.get_vsize()  # simply pay 1sat/vbyte fee

        tx_hex = tx.serialize().hex()
        if success:
            self.wallet.sendrawtransaction(from_node=node, tx_hex=tx_hex)
            assert tx.txid_hex in node.getrawmempool(True), f'{tx_hex} not in mempool'
        else:
            assert_raises_rpc_error(-26, reject_reason, self.wallet.sendrawtransaction, from_node=node, tx_hex=tx_hex)

    def test_null_data_transaction(self, node: TestNode, data, success: bool) -> None:
        self.test_null_data_outputs(node, [data], success)

    def run_test(self):
        self.wallet = MiniWallet(self.nodes[0])

        # Test that bare multisig is allowed by default. Do it here rather than create a new test for it.
        assert_equal(self.nodes[0].getmempoolinfo()["permitbaremultisig"], True)

        assert_equal(MAX_OP_RETURN_RELAY, 83)
        assert_equal(self.nodes[0].getmempoolinfo()["maxdatacarriersize"], MAX_OP_RETURN_RELAY)
        assert_equal(self.nodes[1].getmempoolinfo()["maxdatacarriersize"], 0)
        assert_equal(self.nodes[2].getmempoolinfo()["maxdatacarriersize"], CUSTOM_DATACARRIER_ARG)
        assert_equal(self.nodes[3].getmempoolinfo()["maxdatacarriersize"], 2)

        # These payload sizes need OP_RETURN plus two pushdata bytes.
        default_size_data = randbytes(80)
        default_too_long_data = randbytes(81)
        custom_size_data = randbytes(CUSTOM_DATACARRIER_ARG - 3)
        too_long_data = randbytes(CUSTOM_DATACARRIER_ARG - 2)
        extremely_long_data = randbytes(1000)
        one_byte = randbytes(1)
        zero_bytes = b""

        self.log.info("Testing the default 83-byte script limit: 80 payload bytes pass; 81 fail.")
        assert_equal(len(CScript([OP_RETURN, default_size_data])), 83)
        assert_equal(len(CScript([OP_RETURN, default_too_long_data])), 84)
        self.test_null_data_transaction(node=self.nodes[0], data=default_size_data, success=True)
        self.test_null_data_transaction(node=self.nodes[0], data=default_too_long_data, success=False)
        self.test_null_data_transaction(node=self.nodes[0], data=extremely_long_data, success=False)

        self.log.info("Testing that the byte limit can be raised explicitly.")
        self.test_null_data_transaction(node=self.nodes[2], data=default_too_long_data, success=True)

        self.log.info("Testing a null data transaction with -datacarrier=false.")
        self.test_null_data_transaction(node=self.nodes[1], data=custom_size_data, success=False)

        self.log.info("Testing a null data transaction with a size larger than accepted by -datacarriersize.")
        self.test_null_data_transaction(node=self.nodes[2], data=too_long_data, success=False)

        self.log.info("Testing a null data transaction with a size equal to -datacarriersize.")
        self.test_null_data_transaction(node=self.nodes[2], data=custom_size_data, success=True)

        self.log.info("Testing a null data transaction with no data.")
        self.test_null_data_transaction(node=self.nodes[0], data=None, success=True)
        self.test_null_data_transaction(node=self.nodes[1], data=None, success=False)
        self.test_null_data_transaction(node=self.nodes[2], data=None, success=True)
        self.test_null_data_transaction(node=self.nodes[3], data=None, success=True)

        self.log.info("Testing a null data transaction with zero bytes of data.")
        self.test_null_data_transaction(node=self.nodes[0], data=zero_bytes, success=True)
        self.test_null_data_transaction(node=self.nodes[1], data=zero_bytes, success=False)
        self.test_null_data_transaction(node=self.nodes[2], data=zero_bytes, success=True)
        self.test_null_data_transaction(node=self.nodes[3], data=zero_bytes, success=True)

        self.log.info("Testing a null data transaction with one byte of data.")
        self.test_null_data_transaction(node=self.nodes[0], data=one_byte, success=True)
        self.test_null_data_transaction(node=self.nodes[1], data=one_byte, success=False)
        self.test_null_data_transaction(node=self.nodes[2], data=one_byte, success=True)
        self.test_null_data_transaction(node=self.nodes[3], data=one_byte, success=False)

        self.log.info("Testing multiple NULL_DATA outputs below the default aggregate byte budget.")
        for payloads in ([None, None], [b"", b""], [randbytes(20), randbytes(20)]):
            self.test_null_data_outputs(
                node=self.nodes[0], payloads=payloads, success=False, reject_reason="multi-op-return",
            )

        self.log.info("Testing that a larger byte budget does not permit multiple NULL_DATA outputs.")
        self.test_null_data_outputs(
            node=self.nodes[2], payloads=[randbytes(40), randbytes(40)],
            success=False, reject_reason="multi-op-return",
        )

if __name__ == '__main__':
    DataCarrierTest(__file__).main()
