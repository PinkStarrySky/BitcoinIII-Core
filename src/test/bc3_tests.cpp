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
    BOOST_CHECK_EQUAL(params.BC3Height, 64512);
    BOOST_CHECK_EQUAL(params.BC3Height % params.DifficultyAdjustmentInterval(), 0);
    BOOST_CHECK_EQUAL(params.BC3HashFactorNumerator, 1);
    BOOST_CHECK_EQUAL(params.BC3HashFactorDenominator, 800);
    BOOST_CHECK_EQUAL(params.BC3HashOccupancyNumerator, 1);
    BOOST_CHECK_EQUAL(params.BC3HashOccupancyDenominator, 64);
    for (const auto height : {0, 30239, 30240, 64511, 64512, 64513, 66528}) {
        for (unsigned mask = 0; mask < 4; ++mask) {
            const int32_t version = 0x20000000 | ((mask & 1) ? SHA3_VBIT : 0) | ((mask & 2) ? BC3_VBIT : 0);
            const bool expected = height >= 64512 ? bool(mask & 2) : height >= 30240 ? mask == 1 :
                                                                                       mask == 0;
            BOOST_CHECK_EQUAL(Consensus::ValidPoWVersion(version, height, params), expected);
            const auto templ = Consensus::ApplyPoWVersionBits(version, height, params);
            BOOST_CHECK(Consensus::ValidPoWVersion(templ, height, params));
            if (height >= 64512) BOOST_CHECK_EQUAL(templ & SHA3_VBIT, version & SHA3_VBIT);
        }
    }
    struct Vector {
        uint32_t previous;
        int64_t elapsed;
        uint32_t expected;
    };
    const Vector vectors[]{
#include <test/data/bc3_pow_vectors.h>
    };
    for (const auto& vector : vectors) {
        CBlockIndex last;
        last.nHeight = params.BC3Height - 1;
        last.nBits = vector.previous;
        last.nTime = 2'000'000'000;
        const auto result = CalculateNextWorkRequired(&last, int64_t(last.nTime) - vector.elapsed, params);
        BOOST_CHECK_EQUAL(result, vector.expected);
        BOOST_CHECK(PermittedDifficultyTransition(params, params.BC3Height, last.nBits, result));
        if (result != last.nBits) BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height + 1, last.nBits, result));
    }
    CBlockIndex last;
    last.nHeight = params.SHA3Height - 1;
    last.nBits = 0x1b0404cb;
    last.nTime = 2'000'000'000;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&last, last.nTime - params.nPowTargetTimespan, params), params.nBitsSHA3Height);
    last.nHeight = params.BC3Height + params.DifficultyAdjustmentInterval() - 1;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&last, last.nTime - params.nPowTargetTimespan, params), last.nBits);
    BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, 0, 0x1d00ffff));
    BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, 0x1b0404cb, 0x2100ffff));
    BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, 0x1b0404cb, 0x1b8404cb));

    // Force products beyond 256 bits, and both saturation endpoints.
    auto wide = params;
    wide.BC3HashFactorDenominator = std::numeric_limits<uint64_t>::max();
    wide.BC3HashOccupancyDenominator = std::numeric_limits<uint64_t>::max();
    last.nHeight = params.BC3Height - 1;
    last.nBits = 0x1d00ffff;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&last, last.nTime - params.nPowTargetTimespan, wide), 0x1d00ffffU);
    wide.BC3HashFactorNumerator = std::numeric_limits<uint64_t>::max();
    wide.BC3HashOccupancyNumerator = std::numeric_limits<uint64_t>::max();
    wide.BC3HashFactorDenominator = wide.BC3HashOccupancyDenominator = 1;
    last.nBits = 0x03000001;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&last, last.nTime - params.nPowTargetTimespan, wide), 0x01010000U);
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
        {ChainType::MAIN, "000000000c226a41e70717f6d4fbdcb6bfb4fdc40831ccc87fa9cfdd2c57bff6", 30240, 64512, 38338},
        {ChainType::TESTNET, "0000000022d1be6a55d804e774153f263f29523ff058cb2a00376362da78a8f6", 2016, 64512, 28338},
        {ChainType::TESTNET4, "0000000011290b093f8422d064715932d33a17c7ff35a9f965feb3ac73b8dbdc", 2016, 64512, 58338},
        {ChainType::SIGNET, "0000000002945238d1ab4bcc22adbf6cdd9f3f72c907d298d55d70a885657854", 2016, 64512, 48338},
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
        BOOST_CHECK_EQUAL(params.BC3HashFactorDenominator * params.BC3HashOccupancyDenominator, 51'200);
        BOOST_CHECK_EQUAL(params.SHA3Height % params.DifficultyAdjustmentInterval(), 0);
        BOOST_CHECK_EQUAL(params.BC3Height % params.DifficultyAdjustmentInterval(), 0);
        BOOST_CHECK(!params.test_easy_mining);
        BOOST_CHECK_EQUAL(params.test_initial_nbits, 0);
        BOOST_CHECK_LE(chainparams->HeadersSync().redownload_buffer_size + 2000, bc3header::Memo::MAX_HEADERS);
    }
}

BOOST_AUTO_TEST_CASE(activation_boundary_and_transition_bounds)
{
    auto params{CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus()};
    std::vector<CBlockIndex> epoch(params.DifficultyAdjustmentInterval());
    for (size_t i = 0; i < epoch.size(); ++i) {
        auto& block{epoch[i]};
        block.nHeight = params.BC3Height - epoch.size() + i;
        block.nTime = 1'800'000'000 + 600 * i;
        block.nBits = 0x1a42dab4;
        block.pprev = i == 0 ? nullptr : &epoch[i - 1];
    }
    CBlockHeader candidate;
    candidate.nTime = epoch.back().nTime + 600;
    // Activation is selected by the parent height. The same branch retains
    // its prior target immediately before the fork, then applies the exact
    // adjustment once, with no early compact rounding.
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&epoch[epoch.size() - 2], &candidate, params), 0x1a42dab4U);
    epoch.back().nTime = epoch.front().nTime + params.nPowTargetTimespan + 1;
    candidate.nTime = epoch.back().nTime + 600;
    const auto fork_bits{GetNextWorkRequired(&epoch.back(), &candidate, params)};
    BOOST_CHECK_EQUAL(fork_bits, 0x1c343adfU);
    CBlockIndex fork;
    fork.nHeight = params.BC3Height;
    fork.nBits = fork_bits;
    fork.nTime = candidate.nTime;
    fork.pprev = &epoch.back();
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork, &candidate, params), fork_bits);

    // The height-only filter must admit exactly the endpoint envelope. Full
    // contextual validation separately selects the branch's exact nBits.
    constexpr uint32_t minimum{0x1c0d0eb7}, maximum{0x1d00d0eb};
    for (const auto bits : {minimum, maximum})
        BOOST_CHECK(PermittedDifficultyTransition(params, params.BC3Height, epoch.back().nBits, bits));
    for (const auto bits : {minimum - 1, maximum + 1, 0U, 0x1d80ffffU, 0x23000001U})
        BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, epoch.back().nBits, bits));

    // No-retarget networks still apply the activation factor exactly once,
    // using a unit timespan regardless of the supplied epoch timestamps.
    params.fPowNoRetargeting = true;
    for (const int64_t elapsed : {int64_t{-1}, params.nPowTargetTimespan * 10}) {
        BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&epoch.back(), epoch.back().nTime - elapsed, params), 0x1c343adcU);
    }
    BOOST_CHECK(PermittedDifficultyTransition(params, params.BC3Height, epoch.back().nBits, 0x1c343adc));
    BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, epoch.back().nBits, 0x1c343adb));
    BOOST_CHECK(!PermittedDifficultyTransition(params, params.BC3Height, epoch.back().nBits, 0x1c343add));
}

BOOST_AUTO_TEST_CASE(testnet4_activation_uses_epoch_first_target)
{
    const auto chainparams{CreateChainParams(*m_node.args, ChainType::TESTNET4)};
    auto params{chainparams->GetConsensus()};
    params.BC3Height = params.DifficultyAdjustmentInterval();
    params.SHA3Height = 0;
    // The preceding block may have the minimum target while BIP94 preserves
    // the epoch's harder target in its first block.
    std::vector<CBlockIndex> epoch(params.DifficultyAdjustmentInterval());
    for (size_t i = 0; i < epoch.size(); ++i) {
        auto& block{epoch[i]};
        block.nHeight = params.BC3Height - epoch.size() + i;
        block.nTime = 1'800'000'000 + 600 * i;
        block.nBits = i == 0 ? 0x190404cb : 0x1d00ffff;
        block.pprev = i == 0 ? nullptr : &epoch[i - 1];
        block.BuildSkip();
    }
    const auto target{CalculateNextWorkRequired(&epoch.back(), epoch.front().nTime, params)};
    BOOST_CHECK(target != epoch.back().nBits);
    BOOST_CHECK(PermittedDifficultyTransition(params, params.BC3Height, epoch.back().nBits, target));
    auto main_params{params};
    main_params.enforce_BIP94 = false;
    main_params.fPowAllowMinDifficultyBlocks = false;
    CBlockIndex base;
    base.nHeight = epoch.back().nHeight;
    base.nTime = epoch.back().nTime;
    base.nBits = epoch.front().nBits;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&base, epoch.front().nTime, main_params), target);
}

BOOST_AUTO_TEST_CASE(regtest_earlier_bc3_supersedes_sha3_reset)
{
    auto params{CChainParams::RegTest({.bc3_height = 144})->GetConsensus()};
    CBlockIndex previous;
    previous.nHeight = params.SHA3Height - 1;
    previous.nBits = 0x207fffff;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&previous, 0, params), previous.nBits);
    BOOST_CHECK(Consensus::ValidPoWVersion(BC3_VBIT, params.SHA3Height, params));
    BOOST_CHECK_THROW(CChainParams::RegTest({.bc3_height = -144}), std::runtime_error);
    BOOST_CHECK_THROW(CChainParams::RegTest({.sha3_height = 0}), std::runtime_error);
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
