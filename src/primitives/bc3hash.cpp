// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
#include <primitives/bc3hash.h>

#include <bc3/bc3.hpp>
#include <consensus/params.h>
#include <crypto/common.h>
#include <crypto/siphash.h>
#include <primitives/block.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>

namespace bc3header {
namespace {
thread_local std::uint64_t thread_work{0};
struct alignas(64) Entry {
    Serialized key{};
    uint256 digest{};
    std::uint64_t age{0};
    enum State { EMPTY, COMPUTING, READY };
    State state{EMPTY};
};
static_assert(sizeof(Entry) == 128);
struct Bucket {
    std::array<Entry, 4> slots;
};
struct alignas(64) Shard {
    std::mutex mutex;
    std::condition_variable available;
    std::uint64_t clock{0};
};
struct Cache {
    std::array<Shard, 64> shards;
    std::unique_ptr<Bucket[]> buckets;
    std::size_t count{0}, accounted_bytes{0};
    std::uint64_t salt0, salt1;
    std::atomic<std::uint64_t> hits{0}, misses{0}, evictions{0}, computations{0}, waits{0};
    explicit Cache(std::size_t budget)
    {
        // Salt is used for hash-table placement only, never hash computation.
        // libstdc++/libc++ random_device uses the operating system entropy source.
        std::random_device random;
        salt0 = (std::uint64_t(random()) << 32) ^ random();
        salt1 = (std::uint64_t(random()) << 32) ^ random();
        // Include the object, all mutexes/condition variables and conservative
        // allocator bookkeeping/alignment allowance in the configured budget.
        constexpr auto overhead = sizeof(Cache) + 4096;
        if (budget > overhead) {
            count = (budget - overhead) / sizeof(Bucket);
            buckets = std::make_unique<Bucket[]>(count);
            accounted_bytes = overhead + count * sizeof(Bucket);
        }
    }
    uint256 Compute(const Serialized& bytes)
    {
        ++thread_work;
        computations.fetch_add(1, std::memory_order_relaxed);
        const auto digest = bc3::bc3hash(bytes.data(), bytes.size());
        uint256 result;
        std::copy(digest.begin(), digest.end(), result.begin());
        return result;
    }
    uint256 Get(const Serialized& bytes)
    {
        if (!count) {
            misses.fetch_add(1, std::memory_order_relaxed);
            return Compute(bytes);
        }
        const auto place = CSipHasher(salt0, salt1).Write(bytes).Finalize() % count;
        auto& bucket = buckets[place];
        auto& shard = shards[place % shards.size()];
        std::unique_lock<std::mutex> lock(shard.mutex);
        for (;;) {
            Entry* existing = nullptr;
            for (auto& entry : bucket.slots) {
                if (entry.state != Entry::EMPTY && entry.key == bytes) {
                    existing = &entry;
                    break;
                }
            }
            if (!existing) break;
            if (existing->state == Entry::READY) {
                hits.fetch_add(1, std::memory_order_relaxed);
                existing->age = ++shard.clock;
                return existing->digest;
            }
            // Share an in-flight result for the exact same 80 bytes. Entries
            // being computed cannot be evicted; wait releases the shard lock.
            waits.fetch_add(1, std::memory_order_relaxed);
            ++thread_work;
            shard.available.wait(lock);
        }
        misses.fetch_add(1, std::memory_order_relaxed);
        Entry* destination = nullptr;
        for (auto& entry : bucket.slots) {
            if (entry.state == Entry::COMPUTING) continue;
            if (entry.state == Entry::EMPTY) {
                destination = &entry;
                break;
            }
            if (!destination || entry.age < destination->age) destination = &entry;
        }
        if (!destination) {
            lock.unlock();
            return Compute(bytes);
        }
        if (destination->state == Entry::READY) evictions.fetch_add(1, std::memory_order_relaxed);
        destination->key = bytes;
        destination->state = Entry::COMPUTING;
        lock.unlock();
        try {
            const auto digest = Compute(bytes);
            lock.lock();
            destination->digest = digest;
            destination->age = ++shard.clock;
            destination->state = Entry::READY;
            lock.unlock();
            shard.available.notify_all();
            return digest;
        } catch (...) {
            lock.lock();
            destination->state = Entry::EMPTY;
            lock.unlock();
            shard.available.notify_all();
            throw;
        }
    }
};
std::mutex settings_mutex;
std::string_view selected_mode = "compact";
std::size_t selected_budget = DEFAULT_CACHE_MIB;
bool frozen = false;
std::atomic<Cache*> published{nullptr};
thread_local const Memo* current_memo = nullptr;
// Known-answer checks use raw digest byte order, not uint256 display order.
// The constants were computed with the Python reference.
// Raw library API used here: HashCached/GetHash would recurse into Instance.
void CheckKnownAnswers()
{
    const bc3::Block512 zero{};
    if (bc3::hex(bc3::bc3mix512(zero)) !=
        "92840aa612dc4108a72ecfec159db4166fa15b82f1646dc126a170a8664a3a54") {
        throw std::runtime_error("BC3Mix startup self-test failed; refusing to run this binary");
    }
    Serialized header;
    for (std::size_t i = 0; i < header.size(); ++i) header[i] = static_cast<std::uint8_t>(i);
    WriteLE32(header.data(), 0x20000800U);
    if (bc3::hex(bc3::bc3hash(header.data(), header.size())) !=
        "8ac68f8041fc6f33b708ee9cb86341c3b1595af0d284cbd778e4653998e92b5d") {
        throw std::runtime_error("BC3Hash startup self-test failed; refusing to run this binary");
    }
}
Cache& Instance()
{
    static std::unique_ptr<Cache> instance = [] {
        std::lock_guard<std::mutex> lock(settings_mutex);
        frozen = true;
        bc3::configure(selected_mode == "fast" ? bc3::Mode::fast : bc3::Mode::compact);
        bc3::initialize();
        CheckKnownAnswers();
        auto result = std::make_unique<Cache>(selected_budget << 20);
        published.store(result.get(), std::memory_order_release);
        return result;
    }();
    return *instance;
}
} // namespace
void Initialize(std::string_view mode, std::size_t cache_mib)
{
    if (mode != "compact" && mode != "fast") throw std::invalid_argument("-bc3hashmode must be compact or fast");
    if (cache_mib > 4096) throw std::invalid_argument("-bc3hashcache must be between 0 and 4096 MiB");
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        if (frozen && (selected_mode != mode || selected_budget != cache_mib)) throw std::logic_error("BC3 configuration is already initialized");
        selected_mode = mode == "fast" ? "fast" : "compact";
        selected_budget = cache_mib;
    }
    (void)Instance();
}
Serialized Serialize(const CBlockHeader& h)
{
    Serialized bytes;
    WriteLE32(bytes.data(), std::uint32_t(h.nVersion));
    std::copy(h.hashPrevBlock.begin(), h.hashPrevBlock.end(), bytes.begin() + 4);
    std::copy(h.hashMerkleRoot.begin(), h.hashMerkleRoot.end(), bytes.begin() + 36);
    WriteLE32(bytes.data() + 68, h.nTime);
    WriteLE32(bytes.data() + 72, h.nBits);
    WriteLE32(bytes.data() + 76, h.nNonce);
    return bytes;
}
uint256 HashUncached(const CBlockHeader& header) { return Instance().Compute(Serialize(header)); }
std::uint64_t ThreadWork() noexcept { return thread_work; }
uint256 HashCached(const CBlockHeader& header)
{
    const auto key = Serialize(header);
    if (current_memo) {
        if (const auto* digest = current_memo->Find(key)) return *digest;
    }
    return Instance().Get(key);
}
Memo::Memo(std::size_t capacity)
{
    if (capacity > MAX_HEADERS) throw std::length_error("BC3 headers memo exceeds presync buffer bound");
    hashes.reserve(capacity);
}
uint256 Memo::Compute(const CBlockHeader& header)
{
    if (sealed || hashes.size() == MAX_HEADERS) throw std::logic_error("BC3 headers memo is full or sealed");
    const auto digest = header.GetHash();
    if (static_cast<uint32_t>(header.nVersion) & BC3_VBIT) {
        if (hashes.size() == hashes.capacity()) hashes.reserve(std::min(MAX_HEADERS, std::max(std::size_t{32}, hashes.capacity() * 2)));
        hashes.emplace_back(Serialize(header), digest);
    }
    return digest;
}
void Memo::Seal()
{
    std::sort(hashes.begin(), hashes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    sealed = true;
}
Memo Memo::CopyFor(const std::vector<CBlockHeader>& headers) const
{
    if (!sealed) throw std::logic_error("Cannot copy an unsealed BC3 memo");
    Memo result{0};
    for (const auto& header : headers) {
        if (!(static_cast<uint32_t>(header.nVersion) & BC3_VBIT)) continue;
        const auto key = Serialize(header);
        const auto* digest = Find(key);
        if (!digest) throw std::logic_error("Missing locally computed presync header hash");
        if (result.hashes.size() == MAX_HEADERS) throw std::length_error("BC3 presync result is too large");
        if (result.hashes.size() == result.hashes.capacity()) result.hashes.reserve(std::min(MAX_HEADERS, std::max(std::size_t{32}, result.hashes.capacity() * 2)));
        result.hashes.emplace_back(key, *digest);
    }
    result.Seal();
    return result;
}
void Memo::Discard(const Memo& subset)
{
    hashes.erase(std::remove_if(hashes.begin(), hashes.end(), [&](const auto& entry) { return subset.Find(entry.first) != nullptr; }), hashes.end());
    sealed = false;
}
const uint256* Memo::Find(const Serialized& key) const
{
    const auto it = std::lower_bound(hashes.begin(), hashes.end(), key, [](const auto& a, const auto& b) { return a.first < b; });
    return it != hashes.end() && it->first == key ? &it->second : nullptr;
}
MemoScope::MemoScope(const Memo& memo) : previous(current_memo)
{
    if (!memo.sealed) throw std::logic_error("BC3 headers memo is not sealed");
    current_memo = &memo;
}
MemoScope::~MemoScope() { current_memo = previous; }
Stats GetStats()
{
    auto* cache = published.load(std::memory_order_acquire);
    if (!cache) return {};
    const auto info = bc3::build_info();
    return {true, cache->hits.load(std::memory_order_relaxed), cache->misses.load(std::memory_order_relaxed),
            cache->evictions.load(std::memory_order_relaxed), cache->computations.load(std::memory_order_relaxed),
            cache->waits.load(std::memory_order_relaxed), cache->accounted_bytes, cache->count * 4, info.mix_table_bytes, info.curve_window_bits};
}
} // namespace bc3header
