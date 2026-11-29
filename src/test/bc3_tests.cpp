// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
#include <chain.h>
#include <chainparams.h>
#include <consensus/params.h>
#include <headerssync.h>
#include <pow.h>
#include <primitives/bc3hash.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>

#include <boost/test/unit_test.hpp>

#include <limits>

BOOST_FIXTURE_TEST_SUITE(bc3_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(version_mapping_and_fork_target)
{
    const auto params = CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus();
    BOOST_CHECK_EQUAL(params.BC3Height, 64360);
    BOOST_CHECK_EQUAL(params.nBitsBC3Height, 0x1c0ffff0U);
    BOOST_CHECK_EQUAL(params.nASERTHalfLife, 172800);
    BOOST_CHECK_NE(params.BC3Height % params.DifficultyAdjustmentInterval(), 0);
    for (const auto height : {0, 30239, 30240, 64359, 64360, 64361, 64512}) {
        for (unsigned mask = 0; mask < 4; ++mask) {
            const int32_t version = 0x20000000 | ((mask & 1) ? SHA3_VBIT : 0) | ((mask & 2) ? BC3_VBIT : 0);
            const bool expected = height >= 64360 ? bool(mask & 2) : height >= 30240 ? mask == 1 : mask == 0;
            BOOST_CHECK_EQUAL(Consensus::ValidPoWVersion(version, height, params), expected);
            const auto templ = Consensus::ApplyPoWVersionBits(version, height, params);
            BOOST_CHECK(Consensus::ValidPoWVersion(templ, height, params));
            if (height >= 64360) BOOST_CHECK_EQUAL(templ & SHA3_VBIT, version & SHA3_VBIT);
        }
    }
    CBlockIndex last;
    last.nHeight = params.SHA3Height - 1;
    last.nBits = 0x1b0404cb;
    last.nTime = 2'000'000'000;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&last, last.nTime - params.nPowTargetTimespan, params), params.nBitsSHA3Height);
    last.nHeight = params.BC3Height - 1;
    CBlockHeader candidate;
    for (const auto bits : {0x1d00ffffU, 0x1b0404cbU, 0x01010000U}) {
        last.nBits = bits;
        for (const auto timestamp : {uint32_t{0}, last.nTime, std::numeric_limits<uint32_t>::max()}) {
            candidate.nTime = timestamp;
            BOOST_CHECK_EQUAL(GetNextWorkRequired(&last, &candidate, params), params.nBitsBC3Height);
            BOOST_CHECK(PermittedDifficultyTransition(params, params.BC3Height, bits, params.nBitsBC3Height));
        }
    }
    for (const auto bits : {0U, 0x1d00ffffU, 0x1c0fffefU, 0x1c0ffff1U, 0x1c8ffff0U, 0x23000001U})
        BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, last.nBits, bits));
}

BOOST_AUTO_TEST_CASE(network_identity_and_activation_defaults)
{
    struct Network {
        ChainType chain;
        const char* genesis;
        int sha3_height;
        int bc3_height;
        int port;
    };
    const Network networks[]{
        {ChainType::MAIN,     "000000000c226a41e70717f6d4fbdcb6bfb4fdc40831ccc87fa9cfdd2c57bff6", 30240, 64360, 38338},
        {ChainType::TESTNET,  "0000000022d1be6a55d804e774153f263f29523ff058cb2a00376362da78a8f6", 2016, 64360, 28338},
        {ChainType::TESTNET4, "0000000011290b093f8422d064715932d33a17c7ff35a9f965feb3ac73b8dbdc", 2016, 64360, 58338},
        {ChainType::SIGNET,   "0000000002945238d1ab4bcc22adbf6cdd9f3f72c907d298d55d70a885657854", 2016, 64360, 48338},
        {ChainType::REGTEST, "000000004978cc1c47ca1c84eb26c3797691e8a3a5699736ddb57b04e8f947e5", 2016, 4032, 28448},
    };
    for (const auto& network : networks) {
        const auto chainparams{CreateChainParams(*m_node.args, network.chain)};
        const auto& params{chainparams->GetConsensus()};
        BOOST_CHECK_EQUAL(params.hashGenesisBlock.GetHex(), network.genesis);
        BOOST_CHECK(chainparams->GenesisBlock().GetHash() == params.hashGenesisBlock);
        BOOST_CHECK_EQUAL(chainparams->GetDefaultPort(), network.port);
        BOOST_CHECK_EQUAL(params.SHA3Height, network.sha3_height);
        BOOST_CHECK_EQUAL(params.BC3Height, network.bc3_height);
        BOOST_CHECK_EQUAL(params.nBitsBC3Height, network.chain == ChainType::REGTEST ? 0x207fffffU : 0x1c0ffff0U);
        BOOST_CHECK_EQUAL(params.fASERTUseWideArithmetic, network.chain == ChainType::REGTEST || network.chain == ChainType::SIGNET);
        BOOST_CHECK_EQUAL(params.nASERTHalfLife, 172800);
        BOOST_CHECK_EQUAL(params.SHA3Height % params.DifficultyAdjustmentInterval(), 0);
        BOOST_CHECK(!params.test_easy_mining);
        BOOST_CHECK_EQUAL(params.test_initial_nbits, 0);
        BOOST_CHECK_LE(chainparams->HeadersSync().redownload_buffer_size + 2000, bc3header::Memo::MAX_HEADERS);
        BOOST_CHECK_GE(chainparams->HeadersSync().redownload_buffer_size / chainparams->HeadersSync().commitment_period, 56);
    }
}

BOOST_AUTO_TEST_CASE(regtest_earlier_bc3_supersedes_sha3_reset)
{
    auto params{CChainParams::RegTest({.bc3_height = 17})->GetConsensus()};
    CBlockIndex previous;
    previous.nHeight = params.SHA3Height - 1;
    previous.nBits = 0x207fffff;
    CBlockHeader candidate;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&previous, &candidate, params), previous.nBits);
    BOOST_CHECK(Consensus::ValidPoWVersion(BC3_VBIT, params.SHA3Height, params));
    BOOST_CHECK_THROW(CChainParams::RegTest({.bc3_height = -144}), std::runtime_error);
    BOOST_CHECK_THROW(CChainParams::RegTest({.bc3_height = 0}), std::runtime_error);
    BOOST_CHECK_THROW(CChainParams::RegTest({.sha3_height = 0}), std::runtime_error);
    const auto asert{CChainParams::RegTest({.bc3_asert_test = true, .bc3_height = 17})->GetConsensus()};
    BOOST_CHECK(!asert.fPowAllowMinDifficultyBlocks);
    BOOST_CHECK(!asert.fPowNoRetargeting);
    BOOST_CHECK_EQUAL(asert.nBitsBC3Height, 0x2070ffffU);
    BOOST_CHECK_EQUAL(asert.test_initial_nbits, 0x207fffffU);
    const auto alias{CChainParams::RegTest({.bc3_retarget_test = true})->GetConsensus()};
    BOOST_CHECK_EQUAL(alias.nBitsBC3Height, asert.nBitsBC3Height);
    BOOST_CHECK(!alias.fPowAllowMinDifficultyBlocks);
    BOOST_CHECK(!alias.fPowNoRetargeting);
}

BOOST_AUTO_TEST_CASE(presync_retains_computed_bc3_hashes)
{
    const auto chainparams = CreateChainParams(*m_node.args, ChainType::REGTEST);
    auto params = chainparams->GetConsensus();
    params.BC3Height = 144;
    params.SHA3Height = 0;
    CBlockHeader first;
    first.nVersion = 0x20001800;
    first.nBits = 0x207fffff;
    first.nTime = 1'800'000'000;
    const auto first_hash = first.GetHash();
    CBlockIndex start{first};
    start.phashBlock = &first_hash;
    start.nHeight = 144;
    CBlockIndex reference_parent;
    reference_parent.phashBlock = &first.hashPrevBlock;
    reference_parent.nHeight = 143;
    reference_parent.nTime = first.nTime - params.nPowTargetSpacing;
    start.pprev = &reference_parent;
    start.nChainWork = 2;
    std::vector<CBlockHeader> headers;
    auto previous = first_hash;
    for (unsigned i = 0; i < 40; ++i) {
        auto h = first;
        h.hashPrevBlock = previous;
        h.nTime += i + 1;
        while (!CheckProofOfWork(h.GetHash(), h.nBits, params))
            ++h.nNonce;
        previous = h.GetHash();
        headers.push_back(h);
    }
    HeadersSyncState sync{1, params, chainparams->HeadersSync(), start, arith_uint256{82}};
    auto pre = sync.ProcessNextHeaders(headers, true);
    BOOST_REQUIRE(pre.success);
    BOOST_REQUIRE(sync.GetState() == HeadersSyncState::State::REDOWNLOAD);
    // Split redownload across batches, so the final memo must include old
    // buffered entries as well as the final received message.
    auto partial = sync.ProcessNextHeaders({headers.begin(), headers.begin() + 20}, true);
    BOOST_REQUIRE(partial.success);
    BOOST_CHECK(partial.pow_validated_headers.empty());
    auto final = sync.ProcessNextHeaders({headers.begin() + 20, headers.end()}, false);
    BOOST_REQUIRE(final.success);
    BOOST_REQUIRE_EQUAL(final.pow_validated_headers.size(), 40);
    const auto before = bc3header::GetStats().computations;
    {
        bc3header::MemoScope scope{final.bc3_memo};
        for (unsigned i = 0; i < 40; ++i) {
            const auto hash = final.pow_validated_headers[i].GetHash();
            BOOST_CHECK(hash == (i == 39 ? previous : headers[i + 1].hashPrevBlock));
        }
    }
    BOOST_CHECK_EQUAL(bc3header::GetStats().computations, before);
}

BOOST_AUTO_TEST_SUITE_END()
