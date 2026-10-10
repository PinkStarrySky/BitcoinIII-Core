// Copyright (c) 2017-2022 The Bitcoin developers
// Copyright (c) 2015-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
// Arithmetic vectors adapted from BCHN src/test/pow_tests.cpp at commit
// 07576013c91ff4a3a74acd85f189c69121cdad1b (v29.2.0), updated for aserti9-2d.

#include <arith_uint256.h>
#include <chain.h>
#include <chainparams.h>
#include <pow.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>
#include <tinyformat.h>

#include <boost/test/unit_test.hpp>
#include <boost/multiprecision/cpp_int.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#ifndef WIN32
#include <cerrno>
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using boost::multiprecision::cpp_int;

cpp_int BigTarget(const arith_uint256& target)
{
    return cpp_int{"0x" + target.GetHex()};
}

// Deliberately use unbounded integers and direct division of delta * 2^31.
// This shares neither the production exponent decomposition/binary division
// nor its fixed-width multiplication, overflow checks, or shift operations.
arith_uint256 ASERTOracle(const arith_uint256& reference, int64_t spacing, int64_t time,
                         int64_t height, const arith_uint256& limit, int64_t half_life)
{
    const cpp_int scale{cpp_int{1} << 31};
    const cpp_int delta{cpp_int{time} - cpp_int{spacing} * (cpp_int{height} + 1)};
    const cpp_int exponent{delta * scale / half_life}; // Truncate toward zero.
    cpp_int whole{exponent / scale};
    cpp_int fraction{exponent % scale};
    if (fraction < 0) {
        --whole;
        fraction += scale;
    }
    if (whole >= 256) return limit;
    if (whole < -256) return arith_uint256{1};
    const std::array<uint32_t, 10> coefficients{
        2147483648U, 1488522236U, 515882495U, 119194168U, 20654757U,
        2863430U, 330624U, 32990U, 2640U, 308U,
    };
    cpp_int factor{0};
    for (auto it = coefficients.rbegin(); it != coefficients.rend(); ++it) {
        factor = *it + (factor * fraction + scale / 2) / scale;
    }
    cpp_int result{BigTarget(reference) * factor};
    const int shift{whole.convert_to<int>() - 31};
    if (shift < 0) result >>= -shift;
    else result <<= shift;
    if (result < 1) return arith_uint256{1};
    if (result > BigTarget(limit)) return limit;
    return UintToArith256(*uint256::FromUserHex(result.str(0, std::ios_base::hex)));
}

arith_uint256 CheckASERTOracle(const arith_uint256& reference, int64_t spacing, int64_t time,
                             int64_t height, const arith_uint256& limit, int64_t half_life)
{
    const auto expected{ASERTOracle(reference, spacing, time, height, limit, half_life)};
    const auto actual{CalculateASERTWide(reference, spacing, time, height, limit, half_life)};
    BOOST_CHECK_MESSAGE(actual == expected,
                        strprintf("ref=%s limit=%s spacing=%d time=%d height=%d half=%d expected=%s actual=%s",
                                  reference.GetHex(), limit.GetHex(), spacing, time, height, half_life,
                                  expected.GetHex(), actual.GetHex()));
    if ((limit >> 224) == 0) {
        const auto narrow{CalculateASERT(reference, spacing, time, height, limit, half_life)};
        BOOST_CHECK_MESSAGE(narrow == expected,
                            strprintf("narrow ref=%s limit=%s spacing=%d time=%d height=%d half=%d expected=%s actual=%s",
                                      reference.GetHex(), limit.GetHex(), spacing, time, height, half_life,
                                      expected.GetHex(), narrow.GetHex()));
    }
    return actual;
}

#ifndef WIN32
template <typename F>
void CheckAssertAbort(F&& action)
{
    const pid_t child{fork()};
    BOOST_REQUIRE(child >= 0);
    if (child == 0) {
        // Boost catches SIGABRT in the parent; restore normal abort handling
        // here, and prevent death tests leaving core files.
        std::signal(SIGABRT, SIG_DFL);
        const rlimit no_core{0, 0};
        if (setrlimit(RLIMIT_CORE, &no_core) != 0) _exit(2);
        action();
        _exit(0);
    }
    int status{0};
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited == -1 && errno == EINTR);
    BOOST_REQUIRE_EQUAL(waited, child);
    BOOST_REQUIRE(WIFSIGNALED(status));
    BOOST_CHECK_EQUAL(WTERMSIG(status), SIGABRT);
}
#endif

} // namespace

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
    const arith_uint256 SINGLE_300_TARGET{UintToArith256(uint256{"00000000ffb12ec4ffffffffffffffffffffffffffffffffffffffffffffffff"})};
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
        { powLimit, 600, 300, 1, SINGLE_300_TARGET, 0x1d00ffb1 },
        { FUNNY_REF_TARGET, 600, 600*2*33*144, 0, powLimit, powLimit_nBits }, // confuses any attempt to detect overflow by inspecting result
        { 1, 600, 600*2*256*144, 0, powLimit, powLimit_nBits }, // overflow to exactly 2^256
        { 1, 600, 600*2*224*144 - 1, 0, arith_uint256(0xffffbcb3) << 192, powLimit_nBits }, // just under powlimit (not clamped) yet over powlimit_nbits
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

// Every integer-second offset in one half-life on either side of the schedule.
// Compare full targets to a distinct oracle, including negative truncation and
// crossings at -1, 0 and +1 integer exponents, and check monotonicity throughout.
BOOST_AUTO_TEST_CASE(two_day_second_grid)
{
    // Exercise the entire grid with both the mainnet arithmetic and a target
    // that requires the wide backend; neither grid is truncated by its limit.
    for (const unsigned width : {224, 256}) {
        const arith_uint256 limit{~arith_uint256{0} >> (256 - width)};
        const arith_uint256 reference{arith_uint256{1} << (width - 3)};
        arith_uint256 previous{0};
        for (int64_t delta{-172800}; delta <= 172800; ++delta) {
            const auto result{CheckASERTOracle(reference, 600, 600 * 10001 + delta, 10000, limit, 172800)};
            BOOST_CHECK(result >= previous);
            previous = result;
        }
    }
}

BOOST_AUTO_TEST_CASE(q31_fractional_vectors_and_grid)
{
    const arith_uint256 limit{(arith_uint256{1} << 224) - 1};
    const arith_uint256 reference{arith_uint256{1} << 31};
    constexpr int64_t SCALE{int64_t{1} << 31};
    // Frozen independently with Python integer arithmetic. Half-grid values
    // exercise ties rounded upward, while neighboring values test all 31 bits.
    const std::array<std::pair<int64_t, uint32_t>, 11> vectors{{
        {0, 2147483648U}, {1, 2147483649U}, {2, 2147483649U}, {3, 2147483650U},
        {0x10000, 2147529075U}, {0x3fffffff, 3037000499U}, {0x40000000, 3037000500U},
        {0x40000001, 3037000501U}, {0x7ffffffd, 4294967292U},
        {0x7ffffffe, 4294967293U}, {0x7fffffff, 4294967295U},
    }};
    for (const auto& [fraction, expected] : vectors) {
        BOOST_CHECK(CalculateASERT(reference, 1, 1 + fraction, 0, limit, SCALE) == arith_uint256{expected});
        BOOST_CHECK(CalculateASERTWide(reference, 1, 1 + fraction, 0, limit, SCALE) == arith_uint256{expected});
    }
    // Sample the entire Q31 interval, alternating aligned and unaligned low
    // bits. This is a grid of 65536 samples, not an exhaustive Q31 enumeration.
    for (int64_t sample{0}; sample < 65536; ++sample) {
        const int64_t fraction{(sample << 15) + (sample & 1 ? 32767 : 0)};
        CheckASERTOracle(reference, 1, 1 + fraction, 0, limit, SCALE);
        CheckASERTOracle(reference, 1, 1 - fraction, 0, limit, SCALE);
    }
    // A negative delta smaller than one Q31 unit truncates to zero, not -1.
    for (const auto delta : {-1, 0, 1}) {
        const auto result{CheckASERTOracle(reference, 1, 1 + delta, 0, limit, SCALE + 1)};
        BOOST_CHECK(result == reference);
    }
}

BOOST_AUTO_TEST_CASE(full_width_target_boundaries)
{
    const arith_uint256 two224{arith_uint256{1} << 224};
    const arith_uint256 maximum{~arith_uint256{0}};
    const std::array<arith_uint256, 9> limits{
        arith_uint256{1}, arith_uint256{2}, two224 - 1, two224, two224 + 1,
        maximum >> 1, arith_uint256{1} << 255, maximum - 1, maximum,
    };
    for (const auto& limit : limits) {
        for (const auto& reference : std::array<arith_uint256, 5>{arith_uint256{1}, std::min(arith_uint256{2}, limit),
                                                                std::max<arith_uint256>(arith_uint256{1}, limit >> 1),
                                                                std::max<arith_uint256>(arith_uint256{1}, limit - 1), limit}) {
            for (const int64_t whole : {-513, -257, -256, -255, -225, -224, -223, -32, -31,
                                        -1, 0, 1, 30, 31, 32, 223, 224, 225, 254, 255, 256, 257, 513}) {
                for (const int64_t remainder : {-172799, -86400, -1, 0, 1, 86400, 172799}) {
                    CheckASERTOracle(reference, 600, 600 + whole * 172800 + remainder, 0, limit, 172800);
                }
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(narrow_product_and_shift_boundaries)
{
    const arith_uint256 limit{(arith_uint256{1} << 224) - 1};
    constexpr int64_t SCALE{int64_t{1} << 31};
    // At the largest narrow limit the Q31 product can occupy all 256 bits.
    // Compare exact targets for both directions around each shift boundary,
    // including left shifts that discard every bit or would wrap below limit.
    for (const auto& reference : std::array<arith_uint256, 5>{arith_uint256{1}, arith_uint256{2},
                                                            arith_uint256{1} << 223, limit - 1, limit}) {
        for (const int64_t whole : {-257, -256, -255, -225, -224, -223, -33, -32, -31,
                                    -1, 0, 1, 30, 31, 32, 223, 224, 225, 254, 255, 256, 257}) {
            for (const int64_t fraction : {int64_t{0}, int64_t{1}, SCALE / 2 - 1, SCALE / 2, SCALE - 2, SCALE - 1}) {
                CheckASERTOracle(reference, 1, 1 + whole * SCALE + fraction, 0, limit, SCALE);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(int64_and_fractional_division_boundaries)
{
    constexpr int64_t MIN{std::numeric_limits<int64_t>::min()};
    constexpr int64_t MAX{std::numeric_limits<int64_t>::max()};
    const std::array<int64_t, 13> halves{1, 2, 3, 65535, 65536, 65537, 172800,
                                        8589934591, 8589934592, 8589934593, 8589934594, int64_t{1} << 62, MAX};
    for (const unsigned width : {224, 256}) {
        const arith_uint256 limit{~arith_uint256{0} >> (256 - width)};
        const arith_uint256 reference{limit >> 1};
        for (const auto half : halves) {
            for (const auto time : std::array<int64_t, 17>{MIN + 1, MIN + 2, -(int64_t{1} << 62), -8589934593,
                                                          -8589934592, -8589934591, -1, 0, 1, 2, 8589934591,
                                                          8589934592, 8589934593, 8589934594, int64_t{1} << 62, MAX - 1, MAX}) {
                CheckASERTOracle(reference, 1, time, 0, limit, half);
            }
            // Largest valid scheduled product and exact INT64_MIN delta. These
            // stay valid even though delta * 2^31 would overflow a signed int64_t.
            CheckASERTOracle(reference, MAX, -1, 0, limit, half);
            CheckASERTOracle(reference, MAX, MAX, 0, limit, half);
            CheckASERTOracle(reference, 1, -1, MAX - 1, limit, half);
            CheckASERTOracle(reference, 1, MAX, MAX - 1, limit, half);
            CheckASERTOracle(reference, 2, MIN + MAX - 1, MAX / 2 - 1, limit, half);
        }
    }
}

BOOST_AUTO_TEST_CASE(deterministic_random_oracle)
{
    // Fixed SplitMix64 stream makes every failing input reproducible.
    uint64_t state{0x6a09e667f3bcc909ULL};
    const auto random = [&state]() {
        uint64_t z{state += 0x9e3779b97f4a7c15ULL};
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    };
    const auto random_target = [&random]() {
        arith_uint256 result{0};
        for (unsigned word{0}; word < 4; ++word) result = (result << 64) | arith_uint256{random()};
        return result;
    };
    for (unsigned i{0}; i < 8192; ++i) {
        arith_uint256 limit{random_target()};
        limit >>= random() % 256;
        limit = std::max(arith_uint256{1}, limit);
        const arith_uint256 raw_reference{random_target()};
        const arith_uint256 reference{std::max<arith_uint256>(arith_uint256{1}, raw_reference - (raw_reference / limit) * limit)};
        const int64_t spacing{1 + static_cast<int64_t>(random() % 1200)};
        const int64_t height{static_cast<int64_t>(random() % 1000001)};
        const std::array<int64_t, 8> halves{1, 3, 65536, 172800, 10000000, 8589934593,
                                           int64_t{1} << 62, std::numeric_limits<int64_t>::max()};
        const int64_t half{halves[random() % halves.size()]};
        const int64_t delta{static_cast<int64_t>(random() % 200000001) - 100000000};
        CheckASERTOracle(reference, spacing, spacing * (height + 1) + delta, height, limit, half);
    }
    // Unrestricted positive int64_t half-lives and signed timestamps exercise
    // the binary fractional-division path with many different large divisors.
    constexpr uint64_t MAX{std::numeric_limits<int64_t>::max()};
    const arith_uint256 limit{~arith_uint256{0}};
    for (unsigned i{0}; i < 4096; ++i) {
        const arith_uint256 reference{std::max(arith_uint256{1}, random_target())};
        const int64_t half{std::max<int64_t>(1, random() & MAX)};
        int64_t time{static_cast<int64_t>(random() & MAX)};
        if (random() & 1) time = -time;
        CheckASERTOracle(reference, 1, time, 0, limit, half);
        CheckASERTOracle(std::max<arith_uint256>(arith_uint256{1}, reference >> 32), 1, time, 0, limit >> 32, half);
    }
}

#ifndef WIN32
BOOST_AUTO_TEST_CASE(invalid_parameters_abort)
{
    constexpr int64_t MIN{std::numeric_limits<int64_t>::min()};
    constexpr int64_t MAX{std::numeric_limits<int64_t>::max()};
    struct Invalid { uint64_t reference; int64_t spacing; int64_t time; int64_t height; uint64_t limit; int64_t half; };
    const Invalid invalid[]{
        {0, 1, 1, 0, 1, 1}, {1, 1, 1, 0, 0, 1}, {2, 1, 1, 0, 1, 1},
        {1, 0, 1, 0, 1, 1}, {1, -1, 1, 0, 1, 1}, {1, MIN, 1, 0, 1, 1},
        {1, 1, 1, 0, 1, 0}, {1, 1, 1, 0, 1, -1}, {1, 1, 1, 0, 1, MIN},
        {1, 1, 1, -1, 1, 1}, {1, 1, 1, MIN, 1, 1}, {1, 1, 1, MAX, 1, 1},
        {1, 2, 1, MAX / 2, 1, 1}, {1, MAX, 1, 1, 1, 1},
        {1, 1, MIN, 0, 1, 1}, {1, 600, MIN + 599, 0, 1, 1},
        {1, MAX, -2, 0, 1, 1},
    };
    for (const auto calculate : {&CalculateASERT, &CalculateASERTWide}) {
        for (const auto& v : invalid) {
            CheckAssertAbort([&] {
                calculate(arith_uint256{v.reference}, v.spacing, v.time, v.height, arith_uint256{v.limit}, v.half);
            });
        }
    }
}

BOOST_AUTO_TEST_CASE(narrow_rejects_wide_limits)
{
    const arith_uint256 two224{arith_uint256{1} << 224};
    for (const auto& limit : std::array<arith_uint256, 4>{two224, two224 + 1,
                                                         arith_uint256{1} << 255, ~arith_uint256{0}}) {
        for (const auto& reference : {arith_uint256{1}, limit}) {
            // Validate the narrow limit even when the exponent would return
            // immediately with the minimum target or with powLimit.
            for (const int64_t time : {-1000, 1, 1000}) {
                CheckAssertAbort([&] {
                    CalculateASERT(reference, 1, time, 0, limit, 1);
                });
                CheckASERTOracle(reference, 1, time, 0, limit, 1);
            }
        }
    }
}
#endif

// Full 255-bit target expectations calculated independently using Python's
// arbitrary-precision integer arithmetic. Compare exact targets, not only nBits.
BOOST_AUTO_TEST_CASE(widened_255_bit_vectors)
{
    const auto params{CChainParams::RegTest({.bc3_asert_test = true})->GetConsensus()};
    const arith_uint256 limit{UintToArith256(params.powLimit)};
    struct Vector { const char* reference; int64_t time; int64_t height; const char* expected; };
    const Vector vectors[]{
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 600, 0, "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
        {"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", 300, 0, "7fd897627fffffffffffffffffffffffffffffffffffffffffffffffffffffff"},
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
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 300, 0, "70dd34a543d13b00000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 900, 0, "7122d413d7167a00000000000000000000000000000000000000000000000000"},
        {"70ffff0000000000000000000000000000000000000000000000000000000000", 1200, 0, "7145b3e4c214a000000000000000000000000000000000000000000000000000"},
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

BOOST_AUTO_TEST_CASE(network_arithmetic_selection_and_limit_endpoints)
{
    for (const auto network : {ChainType::MAIN, ChainType::TESTNET, ChainType::TESTNET4, ChainType::SIGNET, ChainType::REGTEST}) {
        const auto params{CreateChainParams(*m_node.args, network)->GetConsensus()};
        const arith_uint256 limit{UintToArith256(params.powLimit)};
        const bool expect_wide{network == ChainType::SIGNET || network == ChainType::REGTEST};
        BOOST_REQUIRE_EQUAL(params.fASERTUseWideArithmetic, expect_wide);
        BOOST_REQUIRE_EQUAL((limit >> 224) != 0, expect_wide);
        const auto calculate{params.fASERTUseWideArithmetic ? &CalculateASERTWide : &CalculateASERT};
        BOOST_CHECK(calculate(limit, params.nPowTargetSpacing, params.nPowTargetSpacing,
                              0, limit, params.nASERTHalfLife) == limit);
        BOOST_CHECK(calculate(limit, params.nPowTargetSpacing, params.nPowTargetSpacing - params.nASERTHalfLife,
                              0, limit, params.nASERTHalfLife) == limit >> 1);
        BOOST_CHECK(calculate(limit, params.nPowTargetSpacing, params.nPowTargetSpacing + params.nASERTHalfLife,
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
