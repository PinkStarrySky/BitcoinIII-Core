// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_PRIMITIVES_BC3HASH_H
#define BITCOIN_PRIMITIVES_BC3HASH_H

#include <uint256.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

class CBlockHeader;
class HeadersSyncState;
namespace bc3header {
using Serialized = std::array<unsigned char, 80>;
constexpr std::size_t DEFAULT_CACHE_MIB{64};
// Initialization must precede peer/RPC worker startup. Later configuration
// changes fail. The default lazy initialization supports library consumers.
void Initialize(std::string_view mode = "compact", std::size_t cache_mib = DEFAULT_CACHE_MIB);
Serialized Serialize(const CBlockHeader& header);
uint256 HashUncached(const CBlockHeader& header);
uint256 HashCached(const CBlockHeader& header);
struct Stats {
    bool initialized;
    std::uint64_t hits, misses, evictions, computations, waits;
    std::size_t cache_bytes, entries, table_bytes;
    unsigned window_bits;
};
Stats GetStats();
// Per-thread work counter for scheduling only: uncached evaluations and waits
// for another thread's computation. Cache/memo hits do not consume this budget.
std::uint64_t ThreadWork() noexcept;
/** Bounded memo for one headers message. Every value is computed locally;
 * callers cannot insert a claimed digest. It also works with cache=0. */
class Memo
{
    friend class MemoScope;
    friend class ::HeadersSyncState;
    std::vector<std::pair<Serialized, uint256>> hashes;
    bool sealed{false};
    Memo CopyFor(const std::vector<CBlockHeader>& headers) const;
    void Discard(const Memo& subset);

public:
    // The largest network presync buffer plus one complete wire message.
    static constexpr std::size_t MAX_HEADERS{16'092 + 2'000};
    explicit Memo(std::size_t capacity);
    uint256 Compute(const CBlockHeader& header);
    void Seal();
    const uint256* Find(const Serialized& key) const;
};
class MemoScope
{
    const Memo* previous;

public:
    explicit MemoScope(const Memo& memo);
    ~MemoScope();
    MemoScope(const MemoScope&) = delete;
    MemoScope& operator=(const MemoScope&) = delete;
};
} // namespace bc3header
#endif
