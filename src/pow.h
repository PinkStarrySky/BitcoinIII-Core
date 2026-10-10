// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_POW_H
#define BITCOIN_POW_H

#include <consensus/params.h>

#include <cstdint>

class CBlockHeader;
class CBlockIndex;
class uint256;
class arith_uint256;

/**
 * Convert nBits value to target.
 *
 * @param[in] nBits     compact representation of the target
 * @param[in] pow_limit PoW limit (consensus parameter)
 *
 * @return              the proof-of-work target or nullopt if the nBits value
 *                      is invalid (due to overflow or exceeding pow_limit)
 */
std::optional<arith_uint256> DeriveTarget(unsigned int nBits, uint256 pow_limit);

unsigned int GetNextWorkRequired(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params&);
/** Historical epoch calculation, only valid for candidate heights below BC3Height. */
unsigned int CalculateNextWorkRequired(const CBlockIndex* pindexLast, int64_t nFirstBlockTime, const Consensus::Params&);

/** Degree-9/Q31 aserti9-2d arithmetic, clamped to [1, powLimit].
 * Uses primitive types and arith_uint256; requires powLimit < 2^224.
 * Aborts on invalid caller parameters:
 * require 0 < refTarget <= powLimit, positive spacing and half-life, and
 * 0 <= heightDiff < INT64_MAX. Both spacing * (heightDiff + 1) and
 * timeDiff - spacing * (heightDiff + 1) must fit int64_t.
 */
arith_uint256 CalculateASERT(const arith_uint256& refTarget, int64_t nPowTargetSpacing,
                            int64_t nTimeDiff, int64_t nHeightDiff,
                            const arith_uint256& powLimit, int64_t nHalfLife) noexcept;
/** Same degree-9/Q31 rules using 512-bit target intermediates for signet/regtest.
 * Supports the full 256-bit target range. Same caller preconditions as
 * CalculateASERT, except that powLimit need not be less than 2^224.
 */
arith_uint256 CalculateASERTWide(const arith_uint256& refTarget, int64_t nPowTargetSpacing,
                                int64_t nTimeDiff, int64_t nHeightDiff,
                                const arith_uint256& powLimit, int64_t nHalfLife) noexcept;
/** Exact F-or-later target using compact branch context, shared with headersync.
 * reference_parent_time is the timestamp of F-1 on the parent's branch.
 * It is unused at F and in explicit no-retarget mode. */
uint32_t GetNextASERTWorkRequired(int parent_height, int64_t parent_time, uint32_t parent_nbits,
                                 int64_t candidate_time, int64_t reference_parent_time,
                                 const Consensus::Params& params);

/** Check whether a block hash satisfies the proof-of-work requirement specified by nBits */
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params&);
bool CheckProofOfWorkImpl(uint256 hash, unsigned int nBits, const Consensus::Params&);

/**
 * Return false if the proof-of-work requirement specified by new_nbits at a
 * given height is not possible, given the proof-of-work on the prior block as
 * specified by old_nbits.
 *
 * Before F this is the historical epoch envelope (permissive on testnets).
 * At F it requires the exact fixed target. After F it checks only target range
 * and no-retarget consistency: ASERT needs timestamps and reference context.
 * It MUST NOT substitute for GetNextASERTWorkRequired / GetNextWorkRequired.
 */
bool PermittedDifficultyTransition(const Consensus::Params& params, int64_t height, uint32_t old_nbits, uint32_t new_nbits);

#endif // BITCOIN_POW_H
