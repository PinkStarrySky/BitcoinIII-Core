// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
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
arith_uint256 ForkTarget(arith_uint256 previous, int64_t elapsed, const Consensus::Params& params)
{
    const auto limit = Widen(UintToArith256(params.powLimit));
    WideTarget ordinary = Widen(previous) * static_cast<uint64_t>(elapsed) / static_cast<uint64_t>(params.nPowTargetTimespan);
    ordinary = std::min(ordinary, limit);
    // Apply reciprocal difficulty factors before the single compact rounding.
    WideTarget scaled = ordinary * params.BC3HashFactorDenominator * params.BC3HashOccupancyDenominator;
    scaled /= WideTarget(params.BC3HashFactorNumerator) * params.BC3HashOccupancyNumerator;
    scaled = std::max(WideTarget{1}, std::min(scaled, limit));
    return Narrow(scaled);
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

unsigned int GetNextWorkRequired(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params& params)
{
    assert(pindexLast != nullptr);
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
    const bool bc3_fork = pindexLast->nHeight + 1 == params.BC3Height;
    if (params.fPowNoRetargeting) {
        if (!bc3_fork) return pindexLast->nBits;
        arith_uint256 previous;
        previous.SetCompact(pindexLast->nBits);
        return ForkTarget(previous, params.nPowTargetTimespan, params).GetCompact();
    }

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

    if (bc3_fork) return ForkTarget(bnNew, nActualTimespan, params).GetCompact();
    return OrdinaryTarget(bnNew, nActualTimespan, params).GetCompact();
}

// Check that on difficulty adjustments, the new difficulty does not increase
// or decrease beyond the permitted limits.
bool PermittedDifficultyTransition(const Consensus::Params& params, int64_t height, uint32_t old_nbits, uint32_t new_nbits)
{
    if (params.test_initial_nbits && height == 1) return new_nbits == params.test_initial_nbits;
    // The preceding target does not identify the epoch's base target under
    // minimum-difficulty rules (in particular BIP94). Contextual validation
    // still checks the exact result of GetNextWorkRequired.
    if (params.fPowAllowMinDifficultyBlocks) return true;
    if (height == params.BC3Height) {
        const auto old_target = DeriveTarget(old_nbits, params.powLimit);
        const auto new_target = DeriveTarget(new_nbits, params.powLimit);
        if (!old_target || !new_target) return false;
        const auto small = params.fPowNoRetargeting ? params.nPowTargetTimespan : params.nPowTargetTimespan / 4;
        const auto large = params.fPowNoRetargeting ? params.nPowTargetTimespan : params.nPowTargetTimespan * 4;
        arith_uint256 minimum, maximum;
        minimum.SetCompact(ForkTarget(*old_target, small, params).GetCompact());
        maximum.SetCompact(ForkTarget(*old_target, large, params).GetCompact());
        return *new_target >= minimum && *new_target <= maximum;
    }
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
