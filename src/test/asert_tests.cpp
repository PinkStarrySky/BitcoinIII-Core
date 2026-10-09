// Copyright (c) 2017-2022 The Bitcoin developers
// Copyright (c) 2015-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
// BCHN arithmetic vectors ported from src/test/pow_tests.cpp at commit
// 07576013c91ff4a3a74acd85f189c69121cdad1b (v29.2.0).

#include <arith_uint256.h>
#include <chain.h>
#include <chainparams.h>
#include <pow.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>
#include <tinyformat.h>

#include <boost/test/unit_test.hpp>

#include <array>
#include <limits>

BOOST_FIXTURE_TEST_SUITE(asert_tests, BasicTestingSetup)

std::string StrPrintCalcArgs(const arith_uint256 refTarget,
                             const int64_t targetSpacing,
                             const int64_t timeDiff,
                             const int64_t heightDiff,
                             const arith_uint256 expectedTarget,
                             const uint32_t expectednBits) {
    return strprintf("\n"
                     "ref=         %s\n"
                     "spacing=     %d\n"
                     "timeDiff=    %d\n"
                     "heightDiff=  %d\n"
                     "expTarget=   %s\n"
                     "exp nBits=   0x%08x\n",
                     refTarget.ToString(),
                     targetSpacing,
                     timeDiff,
                     heightDiff,
                     expectedTarget.ToString(),
                     expectednBits);
}


// Tests of the CalculateASERT function.
BOOST_AUTO_TEST_CASE(calculate_asert_test) {
    const auto chainparams = CreateChainParams(*m_node.args, ChainType::MAIN);
    const Consensus::Params &params = chainparams->GetConsensus();
    const int64_t nHalfLife = params.nASERTHalfLife;

    const arith_uint256 powLimit = UintToArith256(params.powLimit);
    arith_uint256 initialTarget = powLimit >> 4;
    int64_t height = 0;

    // The CalculateASERT function uses the absolute ASERT formulation
    // and adds +1 to the height difference that it receives.
    // The time difference passed to it must factor in the difference
    // to the *parent* of the reference block.
    // We assume the parent is ideally spaced in time before the reference block.
    const int64_t parent_time_diff = params.nPowTargetSpacing;

    // Steady
    arith_uint256 nextTarget = CalculateASERT(initialTarget, params.nPowTargetSpacing, parent_time_diff + 600 /* nTimeDiff */, ++height, powLimit, nHalfLife);
    BOOST_CHECK(nextTarget == initialTarget);

    // A block that arrives in half the expected time
    nextTarget = CalculateASERT(initialTarget, params.nPowTargetSpacing, parent_time_diff + 600 + 300, ++height, powLimit, nHalfLife);
    BOOST_CHECK(nextTarget < initialTarget);

    // A block that makes up for the shortfall of the previous one, restores the target to initial
    arith_uint256 prevTarget = nextTarget;
    nextTarget = CalculateASERT(initialTarget, params.nPowTargetSpacing, parent_time_diff + 600 + 300 + 900, ++height, powLimit, nHalfLife);
    BOOST_CHECK(nextTarget > prevTarget);
    BOOST_CHECK(nextTarget == initialTarget);

    // Two days ahead of schedule should double the target (halve the difficulty)
    prevTarget = nextTarget;
    nextTarget = CalculateASERT(prevTarget, params.nPowTargetSpacing, parent_time_diff + 288*1200, 288, powLimit, nHalfLife);
    BOOST_CHECK(nextTarget == prevTarget * 2);

    // Two days behind schedule should halve the target (double the difficulty)
    prevTarget = nextTarget;
    nextTarget = CalculateASERT(prevTarget, params.nPowTargetSpacing, parent_time_diff + 288*0, 288, powLimit, nHalfLife);
    BOOST_CHECK(nextTarget == prevTarget / 2);
    BOOST_CHECK(nextTarget == initialTarget);

    // Ramp up from initialTarget to PowLimit - should only take 4 doublings...
    uint32_t powLimit_nBits = powLimit.GetCompact();
    uint32_t next_nBits;
    for (size_t k = 0; k < 3; k++) {
        prevTarget = nextTarget;
        nextTarget = CalculateASERT(prevTarget, params.nPowTargetSpacing, parent_time_diff + 288*1200, 288, powLimit, nHalfLife);
        BOOST_CHECK(nextTarget == prevTarget * 2);
        BOOST_CHECK(nextTarget < powLimit);
        next_nBits = nextTarget.GetCompact();
        BOOST_CHECK(next_nBits != powLimit_nBits);
    }

    prevTarget = nextTarget;
    nextTarget = CalculateASERT(prevTarget, params.nPowTargetSpacing, parent_time_diff + 288*1200, 288, powLimit, nHalfLife);
    next_nBits = nextTarget.GetCompact();
    BOOST_CHECK(nextTarget == prevTarget * 2);
    BOOST_CHECK(next_nBits == powLimit_nBits);

    // Fast periods now cannot increase target beyond POW limit, even if we try to overflow nextTarget.
    // prevTarget is a uint256, so 256*2 = 512 days would overflow nextTarget unless CalculateASERT
    // correctly detects this error
    nextTarget = CalculateASERT(prevTarget, params.nPowTargetSpacing, parent_time_diff + 512*144*600, 0, powLimit, nHalfLife);
    next_nBits = nextTarget.GetCompact();
    BOOST_CHECK(next_nBits == powLimit_nBits);

    // We also need to watch for underflows on nextTarget. We need to withstand an extra ~446 days worth of blocks.
    // This should bring down a powLimit target to the a minimum target of 1.
    nextTarget = CalculateASERT(powLimit, params.nPowTargetSpacing, 0, 2*(256-33)*144, powLimit, nHalfLife);
    next_nBits = nextTarget.GetCompact();
    BOOST_CHECK_EQUAL(next_nBits, arith_uint256(1).GetCompact());

    // Define a structure holding parameters to pass to CalculateASERT.
    // We are going to check some expected results  against a vector of
    // possible arguments.
    struct calc_params {
        arith_uint256 refTarget;
        int64_t targetSpacing;
        int64_t timeDiff;
        int64_t heightDiff;
        arith_uint256 expectedTarget;
        uint32_t expectednBits;
    };

    // Define some named input argument values
    const arith_uint256 SINGLE_300_TARGET{UintToArith256(uint256{"00000000ffb1ffffffffffffffffffffffffffffffffffffffffffffffffffff"})};
    const arith_uint256 FUNNY_REF_TARGET{UintToArith256(uint256{"000000008000000000000000000fffffffffffffffffffffffffffffffffffff"})};

    // Define our expected input and output values.
    // The timeDiff entries exclude the `parent_time_diff` - this is
    // added in the call to CalculateASERT in the test loop.
    const std::vector<calc_params> calculate_args = {

        /* refTarget, targetSpacing, timeDiff, heightDiff, expectedTarget, expectednBits */

        { powLimit, 600, 0, 2*144, powLimit >> 1, 0x1c7fffff },
        { powLimit, 600, 0, 4*144, powLimit >> 2, 0x1c3fffff },
        { powLimit >> 1, 600, 0, 2*144, powLimit >> 2, 0x1c3fffff },
        { powLimit >> 2, 600, 0, 2*144, powLimit >> 3, 0x1c1fffff },
        { powLimit >> 3, 600, 0, 2*144, powLimit >> 4, 0x1c0fffff },
        { powLimit, 600, 0, 2*(256-34)*144, 3, 0x01030000 },
        { powLimit, 600, 0, 2*(256-34)*144 + 119, 3, 0x01030000 },
        { powLimit, 600, 0, 2*(256-34)*144 + 120, 2, 0x01020000 },
        { powLimit, 600, 0, 2*(256-33)*144-1, 2, 0x01020000 },
        { powLimit, 600, 0, 2*(256-33)*144, 1, 0x01010000 },  // 1 bit less since we do not need to shift to 0
        { powLimit, 600, 0, 2*(256-32)*144, 1, 0x01010000 },  // more will not decrease below 1
        { 1, 600, 0, 2*(256-32)*144, 1, 0x01010000 },
        { powLimit, 600, 2*(512-32)*144, 0, powLimit, powLimit_nBits },
        { 1, 600, (512-64)*144*600, 0, powLimit, powLimit_nBits },
        { powLimit, 600, 300, 1, SINGLE_300_TARGET, 0x1d00ffb1 },  // clamps to powLimit
        { FUNNY_REF_TARGET, 600, 600*2*33*144, 0, powLimit, powLimit_nBits }, // confuses any attempt to detect overflow by inspecting result
        { 1, 600, 600*2*256*144, 0, powLimit, powLimit_nBits }, // overflow to exactly 2^256
        { 1, 600, 600*2*224*144 - 1, 0, arith_uint256(0xffff8) << 204, powLimit_nBits }, // just under powlimit (not clamped) yet over powlimit_nbits
    };

    for (auto& v : calculate_args) {
        nextTarget = CalculateASERT(v.refTarget, v.targetSpacing, parent_time_diff + v.timeDiff, v.heightDiff, powLimit, nHalfLife);
        next_nBits = nextTarget.GetCompact();
        const auto failMsg =
            StrPrintCalcArgs(v.refTarget, v.targetSpacing, parent_time_diff + v.timeDiff, v.heightDiff, v.expectedTarget, v.expectednBits)
            + strprintf("nextTarget=  %s\nnext nBits=  0x%08x\n", nextTarget.ToString(), next_nBits);
        BOOST_CHECK_MESSAGE(nextTarget == v.expectedTarget && next_nBits == v.expectednBits, failMsg);
        BOOST_CHECK(CalculateASERTWide(v.refTarget, v.targetSpacing, parent_time_diff + v.timeDiff, v.heightDiff, powLimit, nHalfLife) == v.expectedTarget);
    }
}

// Exercise every fractional exponent with both signs, several integer shifts,
// and anchor targets near both endpoints. This checks that the wider backend
// preserves the upstream result everywhere in its supported target range.
BOOST_AUTO_TEST_CASE(widened_matches_upstream)
{
    const arith_uint256 limit{UintToArith256(uint256{"00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff"})};
    for (const auto& target : std::array<arith_uint256, 3>{arith_uint256{1}, limit >> 127, limit}) {
        for (const int64_t whole : {-225, -17, -1, 0, 1, 17, 225}) {
            for (int64_t frac{0}; frac < 65536; ++frac) {
                const int64_t time{600 + whole * 65536 + frac};
                BOOST_REQUIRE(CalculateASERT(target, 600, time, 0, limit, 65536) ==
                              CalculateASERTWide(target, 600, time, 0, limit, 65536));
            }
        }
    }
}

// Full 255-bit target expectations calculated independently using Python's
// arbitrary-precision integer arithmetic. Compare exact targets, not only nBits.
BOOST_AUTO_TEST_CASE(widened_255_bit_vectors)
{
    const auto params{CChainParams::RegTest({.bc3_asert_test = true})->GetConsensus()};
    const arith_uint256 limit{UintToArith256(params.powLimit)};
    struct Vector { const char* reference; int64_t time; int64_t height; const char* expected; };
    const Vector vectors[]{
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 600, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 300, 0, "7fd8ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 900, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 1200, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", -172200, 0, "3fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 173400, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 0, 73344, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 44237400, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", -88473000, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 88474200, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 4294967295, 2147483646, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 600, 0, "70ffff0000000000000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 300, 0, "70dd91004e000000000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 900, 0, "7122ddffb1000000000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 1200, 0, "7145bcff62000000000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", -172200, 0, "387fff8000000000000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 173400, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 0, 73344, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 44237400, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", -88473000, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 88474200, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 4294967295, 2147483646, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 600, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 300, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 900, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 1200, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", -172200, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 173400, 0, "0000000000000000000000000000000000000000000000000000000000000002"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 0, 73344, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 44237400, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"0000000000000000000000000000000000000000000000000000000000000001", -88473000, 0, "0000000000000000000000000000000000000000000000000000000000000001"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 88474200, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"0000000000000000000000000000000000000000000000000000000000000001", 4294967295, 2147483646, "0000000000000000000000000000000000000000000000000000000000000001"},
    };
    for (const auto& v : vectors) {
        const auto target{UintToArith256(*uint256::FromHex(v.reference))};
        const auto expected{UintToArith256(*uint256::FromHex(v.expected))};
        BOOST_CHECK(CalculateASERTWide(target, params.nPowTargetSpacing, v.time, v.height,
                                       limit, params.nASERTHalfLife) == expected);
    }
}

BOOST_AUTO_TEST_CASE(widened_network_limit_endpoints)
{
    for (const auto network : {ChainType::SIGNET, ChainType::REGTEST}) {
        const auto params{CreateChainParams(*m_node.args, network)->GetConsensus()};
        const arith_uint256 limit{UintToArith256(params.powLimit)};
        BOOST_REQUIRE(params.fASERTUseWideArithmetic);
        BOOST_REQUIRE((limit >> 224) != 0);
        BOOST_CHECK(CalculateASERTWide(limit, params.nPowTargetSpacing, params.nPowTargetSpacing,
                                      0, limit, params.nASERTHalfLife) == limit);
        BOOST_CHECK(CalculateASERTWide(limit, params.nPowTargetSpacing, params.nPowTargetSpacing - params.nASERTHalfLife,
                                      0, limit, params.nASERTHalfLife) == limit >> 1);
        BOOST_CHECK(CalculateASERTWide(limit, params.nPowTargetSpacing, params.nPowTargetSpacing + params.nASERTHalfLife,
                                      0, limit, params.nASERTHalfLife) == limit);
    }
}

BOOST_AUTO_TEST_CASE(fixed_reset_and_old_epoch_boundaries)
{
    for (const auto network : {ChainType::MAIN, ChainType::TESTNET, ChainType::TESTNET4, ChainType::SIGNET, ChainType::REGTEST}) {
        auto params{CreateChainParams(*m_node.args, network)->GetConsensus()};
        if (network == ChainType::REGTEST) params = CChainParams::RegTest({.bc3_asert_test = true})->GetConsensus();
        std::vector<CBlockIndex> blocks(2 * params.DifficultyAdjustmentInterval() + 2);
        CBlockHeader candidate;
        for (size_t i{0}; i < blocks.size(); ++i) {
            auto& block{blocks[i]};
            block.nHeight = params.BC3Height - 1 + i;
            block.nTime = 1'700'000'000 + params.nPowTargetSpacing * i;
            block.pprev = i ? &blocks[i - 1] : nullptr;
            if (!i) {
                block.nBits = 0x1b0404cb;
                continue;
            }
            candidate.nTime = block.nTime;
            block.nBits = GetNextWorkRequired(block.pprev, &candidate, params);
            // On the ideal schedule all targets stay at the fixed reference,
            // including F+1 and both old epoch boundaries after activation.
            BOOST_CHECK_EQUAL(block.nBits, params.nBitsBC3Height);
            BOOST_CHECK_EQUAL(block.nBits, GetNextASERTWorkRequired(block.pprev->nHeight,
                              block.pprev->GetBlockTime(), block.pprev->nBits, candidate.GetBlockTime(),
                              blocks.front().GetBlockTime(), params));
            if (!params.fPowAllowMinDifficultyBlocks) {
                candidate.nTime = std::numeric_limits<uint32_t>::max();
                BOOST_CHECK_EQUAL(GetNextWorkRequired(block.pprev, &candidate, params), block.nBits);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(branch_local_reference_parent)
{
    const auto params{CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus()};
    CBlockIndex common;
    common.nHeight = params.BC3Height - 2;
    common.nTime = 1'700'000'000;
    CBlockIndex parent_a, parent_b;
    parent_a.pprev = parent_b.pprev = &common;
    parent_a.nHeight = parent_b.nHeight = params.BC3Height - 1;
    parent_a.nTime = common.nTime + params.nPowTargetSpacing;
    parent_b.nTime = parent_a.nTime + params.nPowTargetSpacing;
    CBlockIndex fork_a, fork_b, fork_c;
    fork_a.nHeight = fork_b.nHeight = fork_c.nHeight = params.BC3Height;
    fork_a.nBits = fork_b.nBits = fork_c.nBits = params.nBitsBC3Height;
    // A/B share F-1 but differ at F. A/C share F timestamps but diverge
    // before F-1, so their reference-parent timestamps are different.
    fork_a.pprev = fork_b.pprev = &parent_a;
    fork_c.pprev = &parent_b;
    fork_a.nTime = fork_c.nTime = parent_a.nTime + params.nPowTargetSpacing;
    fork_b.nTime = fork_a.nTime + params.nPowTargetSpacing;
    CBlockHeader candidate;
    candidate.nTime = fork_b.nTime + params.nPowTargetSpacing;
    const auto a{GetNextWorkRequired(&fork_a, &candidate, params)};
    const auto b{GetNextWorkRequired(&fork_b, &candidate, params)};
    const auto c{GetNextWorkRequired(&fork_c, &candidate, params)};
    BOOST_CHECK_EQUAL(a, params.nBitsBC3Height);
    BOOST_CHECK_NE(a, b);
    BOOST_CHECK_NE(a, c);
    BOOST_CHECK_NE(b, c);
    for (unsigned repeat{0}; repeat < 20; ++repeat) {
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork_b, &candidate, params), b);
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork_a, &candidate, params), a);
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork_c, &candidate, params), c);
    }
}

BOOST_AUTO_TEST_CASE(testnet_exceptions_and_bip94)
{
    for (const auto network : {ChainType::TESTNET, ChainType::TESTNET4}) {
        auto params{CreateChainParams(*m_node.args, network)->GetConsensus()};
        params.SHA3Height = std::numeric_limits<int>::max();
        const uint32_t limit{UintToArith256(params.powLimit).GetCompact()};
        std::vector<CBlockIndex> epoch(params.DifficultyAdjustmentInterval());
        for (size_t i{0}; i < epoch.size(); ++i) {
            auto& block{epoch[i]};
            block.nHeight = i;
            block.pprev = i ? &epoch[i - 1] : nullptr;
            block.nTime = 1'700'000'000 + i * params.nPowTargetSpacing;
            block.nBits = i == 0 ? 0x1c0404cb : limit;
        }
        epoch.back().nTime = epoch.front().nTime + params.nPowTargetTimespan;
        CBlockHeader candidate;
        candidate.nTime = epoch.back().nTime + params.nPowTargetSpacing;
        // Before F, BIP94 uses the first epoch block's non-minimum target.
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&epoch.back(), &candidate, params), params.enforce_BIP94 ? epoch.front().nBits : limit);
        candidate.nTime = epoch[1].nTime + 2 * params.nPowTargetSpacing + 1;
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&epoch[1], &candidate, params), limit);
        candidate.nTime = epoch[1].nTime + 2 * params.nPowTargetSpacing;
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&epoch[1], &candidate, params), epoch.front().nBits);
        // Put activation directly on the old boundary: fixed reset wins over
        // both the epoch calculation and a delayed testnet candidate.
        params.BC3Height = epoch.size();
        candidate.nTime = epoch.back().nTime + 2 * params.nPowTargetSpacing + 1;
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&epoch.back(), &candidate, params), params.nBitsBC3Height);
        CBlockIndex fork;
        fork.pprev = &epoch.back();
        fork.nHeight = params.BC3Height;
        fork.nTime = epoch.back().nTime + params.nPowTargetSpacing;
        fork.nBits = params.nBitsBC3Height;
        candidate.nTime = fork.nTime + 2 * params.nPowTargetSpacing;
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork, &candidate, params), params.nBitsBC3Height);
        ++candidate.nTime;
        BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork, &candidate, params), limit);
        CBlockIndex delayed;
        delayed.pprev = &fork;
        delayed.nHeight = fork.nHeight + 1;
        delayed.nTime = candidate.nTime;
        delayed.nBits = limit;
        candidate.nTime += params.nPowTargetSpacing;
        const auto resumed{GetNextWorkRequired(&delayed, &candidate, params)};
        BOOST_CHECK_NE(resumed, limit);
        BOOST_CHECK_EQUAL(resumed, GetNextASERTWorkRequired(delayed.nHeight, delayed.GetBlockTime(), delayed.nBits,
                          candidate.GetBlockTime(), epoch.back().GetBlockTime(), params));
    }
}

BOOST_AUTO_TEST_CASE(no_retarget_mode_after_fixed_reset)
{
    const auto params{CChainParams::RegTest({.bc3_height = 17})->GetConsensus()};
    CBlockIndex parent;
    parent.nHeight = params.BC3Height - 1;
    parent.nTime = 1'700'000'000;
    parent.nBits = 0x1d00ffff;
    CBlockHeader candidate;
    candidate.nTime = std::numeric_limits<uint32_t>::max();
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&parent, &candidate, params), params.nBitsBC3Height);
    parent.nHeight = params.BC3Height;
    parent.nBits = params.nBitsBC3Height;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&parent, &candidate, params), parent.nBits);
    parent.nHeight = params.DifficultyAdjustmentInterval() - 1;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&parent, &candidate, params), parent.nBits);
    BOOST_CHECK(!PermittedDifficultyTransition(params, parent.nHeight + 1, parent.nBits, parent.nBits - 1));
}

BOOST_AUTO_TEST_CASE(activation_at_height_one)
{
    const auto chainparams{CChainParams::RegTest({.bc3_asert_test = true, .bc3_height = 1})};
    const auto& params{chainparams->GetConsensus()};
    CBlockIndex genesis{chainparams->GenesisBlock()};
    genesis.nHeight = 0;
    CBlockHeader candidate;
    candidate.nTime = genesis.nTime + params.nPowTargetSpacing;
    // Activation also overrides the synthetic initial-target rule at height 1.
    BOOST_CHECK_NE(params.nBitsBC3Height, params.test_initial_nbits);
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&genesis, &candidate, params), params.nBitsBC3Height);
    CBlockIndex fork{candidate};
    fork.pprev = &genesis;
    fork.nHeight = 1;
    fork.nBits = params.nBitsBC3Height;
    candidate.nTime += params.nPowTargetSpacing;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(&fork, &candidate, params), params.nBitsBC3Height);
}

BOOST_AUTO_TEST_CASE(configured_spacing_is_used)
{
    auto params{CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus()};
    params.nPowTargetSpacing = 90;
    const int64_t parent_time{1'700'000'000};
    BOOST_CHECK_EQUAL(GetNextASERTWorkRequired(params.BC3Height, parent_time + 90, params.nBitsBC3Height,
                      parent_time + 180, parent_time, params), params.nBitsBC3Height);
    BOOST_CHECK_NE(GetNextASERTWorkRequired(params.BC3Height, parent_time + 600, params.nBitsBC3Height,
                   parent_time + 690, parent_time, params), params.nBitsBC3Height);
}

BOOST_AUTO_TEST_SUITE_END()
