// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Copyright (c) 2017-2020 The Bitcoin developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <pow.h>

#include <arith_uint256.h>
#include <chain.h>
#include <primitives/block.h>
#include <uint256.h>
#include <util/check.h>

#include <boost/multiprecision/cpp_int.hpp>

#include <array>
#include <limits>

namespace {
using WideTarget = boost::multiprecision::uint512_t;
WideTarget Widen(arith_uint256 value)
{
    WideTarget result{0};
    for (unsigned i = 0; i < 4; ++i) {
        result |= WideTarget(value.GetLow64()) << (64 * i);
        value >>= 64;
    }
    return result;
}
arith_uint256 Narrow(const WideTarget& value)
{
    arith_uint256 result;
    for (unsigned i = 0; i < 4; ++i)
        result |= arith_uint256(static_cast<uint64_t>(value >> (64 * i))) << (64 * i);
    return result;
}
arith_uint256 OrdinaryTarget(arith_uint256 previous, int64_t elapsed, const Consensus::Params& params)
{
    const auto limit = UintToArith256(params.powLimit);
    if (params.test_initial_nbits) {
        // Real retargeting with regtest's nearly 256-bit easy targets would
        // overflow the historical multiplication. Widen only the explicit
        // synthetic fixture; do not change any public network's old rules.
        const WideTarget adjusted = Widen(previous) * static_cast<uint64_t>(elapsed) /
                                    static_cast<uint64_t>(params.nPowTargetTimespan);
        return Narrow(std::min(adjusted, Widen(limit)));
    }
    previous *= elapsed;
    previous /= params.nPowTargetTimespan;
    return std::min(previous, limit);
}
} // namespace

namespace {
constexpr uint64_t ASERT_SCALE{uint64_t{1} << 31};
// Degree-9 polynomial in Q31, in ascending order. The x^7 coefficient is
// adjusted to 32990 so that the integer coefficients sum to exactly 2 * 2^31.
constexpr std::array<uint32_t, 10> ASERT_COEFFICIENTS{
    2147483648U, 1488522236U, 515882495U, 119194168U, 20654757U,
    2863430U, 330624U, 32990U, 2640U, 308U,
};
static_assert([] { uint64_t sum{0}; for (auto c : ASERT_COEFFICIENTS) sum += c; return sum; }() == 2 * ASERT_SCALE);

// Evaluate by Horner's rule, rounding each multiplication to nearest, ties up.
// All coefficients are positive and their sum is 2^32. At each multiplication
// p <= 2^31 and fraction < 2^31, so the uint64_t intermediate cannot overflow.
constexpr uint32_t ASERTFractionalFactor(uint32_t fraction)
{
    uint64_t p{ASERT_COEFFICIENTS.back()};
    for (int i{8}; i >= 0; --i) {
        p = ASERT_COEFFICIENTS[i] + ((p * fraction + ASERT_SCALE / 2) >> 31);
    }
    return static_cast<uint32_t>(p);
}
static_assert(ASERTFractionalFactor(0) == ASERT_SCALE);
static_assert(ASERTFractionalFactor(ASERT_SCALE - 1) == 2 * ASERT_SCALE - 1);

// floor(remainder * 2^31 / denominator), without requiring native uint128_t.
// The fast path covers the two-day half-life. Binary long division also handles
// every positive int64_t half-life: doubling remainder < denominator <= INT64_MAX
// fits uint64_t at each step.
uint32_t ASERTFractionalQuotient(uint64_t remainder, uint64_t denominator)
{
    if (remainder <= (std::numeric_limits<uint64_t>::max() >> 31)) {
        return static_cast<uint32_t>((remainder << 31) / denominator);
    }
    uint32_t result{0};
    for (unsigned i{0}; i < 31; ++i) {
        remainder *= 2;
        result <<= 1;
        if (remainder >= denominator) {
            remainder -= denominator;
            result |= 1;
        }
    }
    return result;
}
// Exponents outside this interval saturate for every supported target. Bounding
// the exponent also keeps all subsequent shifts small and representable.
constexpr int64_t ASERT_EXPONENT_LIMIT{int64_t{256} << 31};

int64_t ASERTExponent(const int64_t spacing, const int64_t time_diff,
                     const int64_t height_diff, const int64_t half_life) noexcept
{
    // Check caller preconditions before any potentially overflowing arithmetic.
    Assert(spacing > 0 && half_life > 0);
    Assert(height_diff >= 0 && height_diff < std::numeric_limits<int64_t>::max());
    Assert(height_diff + 1 <= std::numeric_limits<int64_t>::max() / spacing);
    const int64_t scheduled{spacing * (height_diff + 1)};
    Assert(time_diff >= std::numeric_limits<int64_t>::min() + scheduled);
    const int64_t delta{time_diff - scheduled};

    // Exactly trunc(delta * 2^31 / half_life), including negative deltas.
    // Divide before scaling so the signed product cannot overflow.
    const int64_t whole{delta / half_life};
    const int64_t remainder{delta % half_life};
    if (whole >= 256) return ASERT_EXPONENT_LIMIT;
    if (whole <= -256) return -ASERT_EXPONENT_LIMIT;
    const uint64_t magnitude{static_cast<uint64_t>(remainder < 0 ? -remainder : remainder)};
    const int64_t fraction{ASERTFractionalQuotient(magnitude, static_cast<uint64_t>(half_life))};
    return whole * static_cast<int64_t>(ASERT_SCALE) + (remainder < 0 ? -fraction : fraction);
}
} // namespace

arith_uint256 CalculateASERT(const arith_uint256& refTarget,
                             const int64_t nPowTargetSpacing,
                             const int64_t nTimeDiff,
                             const int64_t nHeightDiff,
                             const arith_uint256& powLimit,
                             const int64_t nHalfLife) noexcept
{
    Assert(refTarget > 0 && refTarget <= powLimit);
    // Mainnet, testnet and testnet4 retain BCHN's target-headroom contract.
    // Check even when an extreme exponent would otherwise return immediately.
    Assert((powLimit >> 224) == 0);
    const int64_t exponent{ASERTExponent(nPowTargetSpacing, nTimeDiff, nHeightDiff, nHalfLife)};
    if (exponent >= ASERT_EXPONENT_LIMIT) return powLimit;
    if (exponent <= -ASERT_EXPONENT_LIMIT) return arith_uint256{1};
    // C++20 signed right shift floors; exponent division truncates to zero.
    const int64_t shifts{(exponent >> 31) - 31};
    const uint32_t frac{static_cast<uint32_t>(exponent) & 0x7fffffffU};
    const uint32_t factor{ASERTFractionalFactor(frac)};

    // refTarget < 2^224 and factor < 2^32: the product fits in arith_uint256.
    // This public-network path uses only primitive types and arith_uint256.
    arith_uint256 next{refTarget * factor};
    if (shifts <= 0) {
        next >>= static_cast<unsigned>(-shifts);
    } else {
        // Compare before shifting to avoid wrapping the 256-bit result.
        if (next > (powLimit >> static_cast<unsigned>(shifts))) return powLimit;
        next <<= static_cast<unsigned>(shifts);
    }
    return std::max(arith_uint256{1}, std::min(next, powLimit));
}

arith_uint256 CalculateASERTWide(const arith_uint256& refTarget,
                                 const int64_t nPowTargetSpacing,
                                 const int64_t nTimeDiff,
                                 const int64_t nHeightDiff,
                                 const arith_uint256& powLimit,
                                 const int64_t nHalfLife) noexcept
{
    Assert(refTarget > 0 && refTarget <= powLimit);
    const int64_t exponent{ASERTExponent(nPowTargetSpacing, nTimeDiff, nHeightDiff, nHalfLife)};
    if (exponent >= ASERT_EXPONENT_LIMIT) return powLimit;
    if (exponent <= -ASERT_EXPONENT_LIMIT) return arith_uint256{1};
    const int64_t shifts{(exponent >> 31) - 31};
    const uint32_t frac{static_cast<uint32_t>(exponent) & 0x7fffffffU};
    const uint32_t factor{ASERTFractionalFactor(frac)};

    // Signet and regtest limits need up to 288 bits for the target product.
    // Only this backend uses Boost; exponent/factor rules remain shared.
    WideTarget next{Widen(refTarget) * factor};
    const WideTarget limit{Widen(powLimit)};
    if (shifts <= 0) {
        next >>= static_cast<unsigned>(-shifts);
    } else {
        if (next > (limit >> static_cast<unsigned>(shifts))) return powLimit;
        next <<= static_cast<unsigned>(shifts);
    }
    return Narrow(std::max(WideTarget{1}, std::min(next, limit)));
}

uint32_t GetNextASERTWorkRequired(const int parent_height,
                                 const int64_t parent_time,
                                 const uint32_t parent_nbits,
                                 const int64_t candidate_time,
                                 const int64_t reference_parent_time,
                                 const Consensus::Params& params)
{
    assert(parent_height >= params.BC3Height - 1);
    // The activation reset has priority over every DAA exception.
    if (parent_height == params.BC3Height - 1) return params.nBitsBC3Height;
    // Explicit regtest no-retarget mode remains fixed even after a long delay.
    if (params.fPowNoRetargeting) return parent_nbits;
    // BCHN's post-activation testnet exception. The next timely block returns
    // directly to the absolute schedule, without walking minimum-target blocks.
    if (params.fPowAllowMinDifficultyBlocks && candidate_time > parent_time + 2 * params.nPowTargetSpacing)
        return UintToArith256(params.powLimit).GetCompact();
    const arith_uint256 ref_target = arith_uint256().SetCompact(params.nBitsBC3Height);
    const auto calculate = params.fASERTUseWideArithmetic ? CalculateASERTWide : CalculateASERT;
    return calculate(ref_target, params.nPowTargetSpacing,
                     parent_time - reference_parent_time, parent_height - params.BC3Height,
                     UintToArith256(params.powLimit), params.nASERTHalfLife).GetCompact();
}

unsigned int GetNextWorkRequired(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params& params)
{
    assert(pindexLast != nullptr);
    if (pindexLast->nHeight >= params.BC3Height - 1) {
        // Reference lookup is always on this candidate parent's own branch.
        // F and its target are fixed; only the F-1 timestamp needs looking up.
        int64_t reference_parent_time{0};
        if (pindexLast->nHeight >= params.BC3Height && !params.fPowNoRetargeting) {
            const CBlockIndex* reference_parent = pindexLast->GetAncestor(params.BC3Height - 1);
            assert(reference_parent);
            reference_parent_time = reference_parent->GetBlockTime();
        }
        return GetNextASERTWorkRequired(pindexLast->nHeight, pindexLast->GetBlockTime(),
                                        pindexLast->nBits, pblock->GetBlockTime(), reference_parent_time, params);
    }
    unsigned int nProofOfWorkLimit = UintToArith256(params.powLimit).GetCompact();

    // Only change once per difficulty adjustment interval
    if ((pindexLast->nHeight+1) % params.DifficultyAdjustmentInterval() != 0)
    {
        // Opt-in synthetic regtest fixtures retain the real genesis identity
        // but begin easy mining at height one. Epoch/fork rules still run.
        if (params.test_initial_nbits && pindexLast->nHeight == 0)
            return params.test_initial_nbits;
        if (params.test_easy_mining && params.fPowNoRetargeting)
            return pindexLast->nHeight == 0 ? nProofOfWorkLimit : pindexLast->nBits;
        if (params.fPowAllowMinDifficultyBlocks)
        {
            // Special difficulty rule for testnet:
            // If the new block's timestamp is more than 2* 10 minutes
            // then it MUST be a min-difficulty block.
            if (pblock->GetBlockTime() > pindexLast->GetBlockTime() + params.nPowTargetSpacing*2)
                return nProofOfWorkLimit;
            else
            {
                // Return the last non-special-min-difficulty-rules-block
                const CBlockIndex* pindex = pindexLast;
                while (pindex->pprev && pindex->nHeight % params.DifficultyAdjustmentInterval() != 0 && pindex->nBits == nProofOfWorkLimit)
                    pindex = pindex->pprev;
                return pindex->nBits;
            }
        }
        return pindexLast->nBits;
    }

    // Go back by what we want to be 14 days worth of blocks
    int nHeightFirst = pindexLast->nHeight - (params.DifficultyAdjustmentInterval()-1);
    assert(nHeightFirst >= 0);
    const CBlockIndex* pindexFirst = pindexLast->GetAncestor(nHeightFirst);
    assert(pindexFirst);

    return CalculateNextWorkRequired(pindexLast, pindexFirst->GetBlockTime(), params);
}

unsigned int CalculateNextWorkRequired(const CBlockIndex* pindexLast, int64_t nFirstBlockTime, const Consensus::Params& params)
{
    if (pindexLast->nHeight + 1 == params.SHA3Height && params.SHA3Height < params.BC3Height) { // Difficulty adjustment at SHA3-256t fork height
        arith_uint256 bnNew;
        bnNew.SetCompact(params.nBitsSHA3Height);
        return bnNew.GetCompact();
    }
    // This helper is solely the historical epoch retarget. Post-F callers
    // must use GetNextWorkRequired, including at old epoch boundaries.
    assert(pindexLast->nHeight < params.BC3Height - 1);
    if (params.fPowNoRetargeting) return pindexLast->nBits;

    // Limit adjustment step
    int64_t nActualTimespan = pindexLast->GetBlockTime() - nFirstBlockTime;
    if (nActualTimespan < params.nPowTargetTimespan/4)
        nActualTimespan = params.nPowTargetTimespan/4;
    if (nActualTimespan > params.nPowTargetTimespan*4)
        nActualTimespan = params.nPowTargetTimespan*4;

    // Retarget
    arith_uint256 bnNew;

    // Special difficulty rule for Testnet4
    if (params.enforce_BIP94) {
        // Here we use the first block of the difficulty period. This way
        // the real difficulty is always preserved in the first block as
        // it is not allowed to use the min-difficulty exception.
        int nHeightFirst = pindexLast->nHeight - (params.DifficultyAdjustmentInterval()-1);
        const CBlockIndex* pindexFirst = pindexLast->GetAncestor(nHeightFirst);
        bnNew.SetCompact(pindexFirst->nBits);
    } else {
        bnNew.SetCompact(pindexLast->nBits);
    }

    return OrdinaryTarget(bnNew, nActualTimespan, params).GetCompact();
}

// Check that on difficulty adjustments, the new difficulty does not increase
// or decrease beyond the permitted limits.
bool PermittedDifficultyTransition(const Consensus::Params& params, int64_t height, uint32_t old_nbits, uint32_t new_nbits)
{
    // A target-only filter cannot prove ASERT's exact result. Callers must
    // additionally use the branch reference timestamp via GetNextASERTWorkRequired.
    if (height == params.BC3Height) return new_nbits == params.nBitsBC3Height;
    if (height > params.BC3Height) {
        if (!DeriveTarget(new_nbits, params.powLimit)) return false;
        return !params.fPowNoRetargeting || old_nbits == new_nbits;
    }
    if (params.test_initial_nbits && height == 1) return new_nbits == params.test_initial_nbits;
    // Minimum-difficulty and BIP94 epochs need full contextual validation.
    if (params.fPowAllowMinDifficultyBlocks) return true;
    if (height == params.SHA3Height && height < params.BC3Height)
        return new_nbits == params.nBitsSHA3Height;

    if (height % params.DifficultyAdjustmentInterval() == 0) {
        int64_t smallest_timespan = params.nPowTargetTimespan/4;
        int64_t largest_timespan = params.nPowTargetTimespan*4;

        arith_uint256 observed_new_target;
        observed_new_target.SetCompact(new_nbits);

        // Calculate the largest difficulty value possible:
        arith_uint256 largest_difficulty_target;
        largest_difficulty_target.SetCompact(old_nbits);
        largest_difficulty_target = OrdinaryTarget(largest_difficulty_target, largest_timespan, params);

        // Round and then compare this new calculated value to what is
        // observed.
        arith_uint256 maximum_new_target;
        maximum_new_target.SetCompact(largest_difficulty_target.GetCompact());
        if (maximum_new_target < observed_new_target) return false;

        // Calculate the smallest difficulty value possible:
        arith_uint256 smallest_difficulty_target;
        smallest_difficulty_target.SetCompact(old_nbits);
        smallest_difficulty_target = OrdinaryTarget(smallest_difficulty_target, smallest_timespan, params);

        // Round and then compare this new calculated value to what is
        // observed.
        arith_uint256 minimum_new_target;
        minimum_new_target.SetCompact(smallest_difficulty_target.GetCompact());
        if (minimum_new_target > observed_new_target) return false;
    } else if (old_nbits != new_nbits) {
        return false;
    }
    return true;
}

// Bypasses the actual proof of work check during fuzz testing with a simplified validation checking whether
// the most significant bit of the last byte of the hash is set.
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    if (EnableFuzzDeterminism()) return (hash.data()[31] & 0x80) == 0;
    return CheckProofOfWorkImpl(hash, nBits, params);
}

std::optional<arith_uint256> DeriveTarget(unsigned int nBits, const uint256 pow_limit)
{
    bool fNegative;
    bool fOverflow;
    arith_uint256 bnTarget;

    bnTarget.SetCompact(nBits, &fNegative, &fOverflow);

    // Check range
    if (fNegative || bnTarget == 0 || fOverflow || bnTarget > UintToArith256(pow_limit))
        return {};

    return bnTarget;
}

bool CheckProofOfWorkImpl(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    auto bnTarget{DeriveTarget(nBits, params.powLimit)};
    if (!bnTarget) return false;

    // Check proof of work matches claimed amount
    if (UintToArith256(hash) > bnTarget)
        return false;

    return true;
}
