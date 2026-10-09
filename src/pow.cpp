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

// Ported from Bitcoin Cash Node v29.2.0, commit
// 07576013c91ff4a3a74acd85f189c69121cdad1b, src/pow.cpp (MIT).
// Keep the upstream 256-bit implementation for mainnet, testnet and testnet4.
// ASERT calculation function.
// Clamps to powLimit.
arith_uint256 CalculateASERT(const arith_uint256 &refTarget,
                             const int64_t nPowTargetSpacing,
                             const int64_t nTimeDiff,
                             const int64_t nHeightDiff,
                             const arith_uint256 &powLimit,
                             const int64_t nHalfLife) noexcept {

    // Input target must never be zero nor exceed powLimit.
    assert(refTarget > 0 && refTarget <= powLimit);

    // We need some leading zero bits in powLimit in order to have room to handle
    // overflows easily. 32 leading zero bits is more than enough.
    assert((powLimit >> 224) == 0);

    // Height diff should NOT be negative.
    assert(nHeightDiff >= 0);

    // It will be helpful when reading what follows, to remember that
    // nextTarget is adapted from anchor block target value.

    // Ultimately, we want to approximate the following ASERT formula, using only integer (fixed-point) math:
    //     new_target = old_target * 2^((blocks_time - IDEAL_BLOCK_TIME * (height_diff + 1)) / nHalfLife)

    // First, we'll calculate the exponent:
    assert( llabs(nTimeDiff - nPowTargetSpacing * nHeightDiff) < (1ll << (63 - 16)) );
    const int64_t exponent = ((nTimeDiff - nPowTargetSpacing * (nHeightDiff + 1)) * 65536) / nHalfLife;

    // Next, we use the 2^x = 2 * 2^(x-1) identity to shift our exponent into the [0, 1) interval.
    // The truncated exponent tells us how many shifts we need to do
    // Note1: This needs to be a right shift. Right shift rounds downward (floored division),
    //        whereas integer division in C++ rounds towards zero (truncated division).
    // Note2: This algorithm uses arithmetic shifts of negative numbers. This
    //        is unpecified but very common behavior for C++ compilers before
    //        C++20, and standard with C++20. We must check this behavior e.g.
    //        using static_assert.
    static_assert(int64_t(-1) >> 1 == int64_t(-1),
                  "ASERT algorithm needs arithmetic shift support");

    // Now we compute an approximated target * 2^(exponent/65536.0)

    // First decompose exponent into 'integer' and 'fractional' parts:
    int64_t shifts = exponent >> 16;
    const auto frac = uint16_t(exponent);
    assert(exponent == (shifts * 65536) + frac);

    // multiply target by 65536 * 2^(fractional part)
    // 2^x ~= (1 + 0.695502049*x + 0.2262698*x**2 + 0.0782318*x**3) for 0 <= x < 1
    // Error versus actual 2^x is less than 0.013%.
    const uint32_t factor = 65536 + ((
        + 195766423245049ull * frac
        + 971821376ull * frac * frac
        + 5127ull * frac * frac * frac
        + (1ull << 47)
        ) >> 48);
    // this is always < 2^241 since refTarget < 2^224
    arith_uint256 nextTarget = refTarget * factor;

    // multiply by 2^(integer part) / 65536
    shifts -= 16;
    if (shifts <= 0) {
        nextTarget >>= -shifts;
    } else {
        // Detect overflow that would discard high bits
        const auto nextTargetShifted = nextTarget << shifts;
        if ((nextTargetShifted >> shifts) != nextTarget) {
            // If we had wider integers, the final value of nextTarget would
            // be >= 2^256 so it would have just ended up as powLimit anyway.
            nextTarget = powLimit;
        } else {
            // Shifting produced no overflow, can assign value
            nextTarget = nextTargetShifted;
        }
    }

    if (nextTarget == 0) {
        // 0 is not a valid target, but 1 is.
        nextTarget = arith_uint256(1);
    } else if (nextTarget > powLimit) {
        nextTarget = powLimit;
    }

    // we return from only 1 place for copy elision
    return nextTarget;
}

// Regtest's 255-bit and signet's 234-bit powLimits cannot satisfy BCHN's
// headroom assertion.
// Its largest product needs 272 bits, so 512 bits suffice before shifting.
// Compare before left shifts; arbitrary timestamp/height gaps must saturate
// without wrapping even when the requested shift exceeds the integer width.
arith_uint256 CalculateASERTWide(const arith_uint256& refTarget,
                                 const int64_t nPowTargetSpacing,
                                 const int64_t nTimeDiff,
                                 const int64_t nHeightDiff,
                                 const arith_uint256& powLimit,
                                 const int64_t nHalfLife) noexcept
{
    assert(refTarget > 0 && refTarget <= powLimit);
    assert(nHeightDiff >= 0);
    assert(llabs(nTimeDiff - nPowTargetSpacing * nHeightDiff) < (1ll << (63 - 16)));
    const int64_t exponent = ((nTimeDiff - nPowTargetSpacing * (nHeightDiff + 1)) * 65536) / nHalfLife;
    int64_t shifts = (exponent >> 16) - 16;
    const auto frac = uint16_t(exponent);
    const uint32_t factor = 65536 + ((
        195766423245049ull * frac + 971821376ull * frac * frac +
        5127ull * frac * frac * frac + (1ull << 47)) >> 48);
    WideTarget next = Widen(refTarget) * factor;
    const WideTarget limit = Widen(powLimit);
    if (shifts <= 0) {
        next = shifts <= -512 ? WideTarget{0} : next >> -shifts;
    } else {
        if (shifts >= 256 || next > (limit >> shifts)) return powLimit;
        next <<= shifts;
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
