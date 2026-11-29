// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
// Offline regression/benchmark tool. No network or wallet access.
#include <arith_uint256.h>
#include <crypto/common.h>
#include <consensus/params.h>
#include <primitives/bc3hash.h>
#include <primitives/block.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void Require(bool good, const char* message)
{
    if (!good) throw std::runtime_error(message);
}
CBlockHeader Decode(const bc3header::Serialized& b)
{
    CBlockHeader h;
    h.nVersion = static_cast<int32_t>(ReadLE32(b.data()));
    std::copy_n(b.data() + 4, 32, h.hashPrevBlock.begin());
    std::copy_n(b.data() + 36, 32, h.hashMerkleRoot.begin());
    h.nTime = ReadLE32(b.data() + 68);
    h.nBits = ReadLE32(b.data() + 72);
    h.nNonce = ReadLE32(b.data() + 76);
    return h;
}
bc3header::Serialized Unhex(const std::string& s)
{
    Require(s.size() == 160, "Expected exactly 160 hexadecimal characters");
    const auto digit = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        throw std::runtime_error("Invalid hex");
    };
    bc3header::Serialized b;
    for (size_t i = 0; i < b.size(); ++i)
        b[i] = digit(s[2 * i]) * 16 + digit(s[2 * i + 1]);
    return b;
}
std::string Hex(const bc3header::Serialized& b)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string s(160, '0');
    for (size_t i = 0; i < b.size(); ++i) {
        s[2 * i] = digits[b[i] >> 4];
        s[2 * i + 1] = digits[b[i] & 15];
    }
    return s;
}
void SelfTest(size_t budget)
{
    auto bytes = Unhex("00080020000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f00d2496bffff7f202a000000");
    const std::array<std::string, 4> ids{
        "02b886ab72677f07cfcb0931c01cfc55c047480752a2d48a07740e1a96ce75dc",
        "9283cf92ebc500e2f46fb6f260b58991caaccb48f6cee1633c89753c85dcd7ee",
        "0e16770d37f24bdb9eb9335099b058cdd427498211eabd199f71a14a93a6f9ee",
        "75398d43415c8d8d98f512e3d72cea73a4aa7c6afc60d4fd575a82baf7132b10"};
    auto base = Decode(bytes);
    for (unsigned mask = 0; mask < 4; ++mask) {
        auto h = base;
        h.nVersion = 0x20000000 | ((mask & 1) ? 0x1000 : 0) | ((mask & 2) ? 0x800 : 0);
        Require(h.GetHash().GetHex() == ids[mask], "Python header golden vector mismatch");
        Require(bc3header::Serialize(Decode(bc3header::Serialize(h))) == bc3header::Serialize(h), "Serialization mismatch");
    }
    const auto reference = bc3header::HashUncached(base);
    for (size_t i = 0; i < 80; ++i) {
        auto changed = bytes;
        changed[i] ^= 0x81;
        auto h = Decode(changed);
        const auto expected = bc3header::HashUncached(h);
        Require(expected != reference, "Byte mutation did not change digest");
        Require(bc3header::HashCached(h) == expected, "Mutation cached an incorrect digest");
        Require(bc3header::HashCached(Decode(changed)) == expected, "Object copy cache mismatch");
    }
    // Concurrent identical cold misses must share one computation when enabled.
    auto cold = base;
    cold.nNonce = 0xfedcba98;
    const auto cold_expected = bc3header::HashUncached(cold);
    auto before = bc3header::GetStats();
    std::barrier ready{4};
    std::array<uint256, 4> results;
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < 4; ++t)
        workers.emplace_back([&, t] {
            ready.arrive_and_wait();
            results[t] = cold.GetHash();
        });
    for (auto& worker : workers)
        worker.join();
    for (auto& result : results)
        Require(result == cold_expected, "Concurrent result mismatch");
    auto after = bc3header::GetStats();
    Require(after.computations - before.computations == (budget ? 1 : 4), "Duplicate miss computation count mismatch");
    // Memo remains correct across all 80-byte mutations and cache eviction.
    bc3header::Memo memo{1};
    memo.Compute(base);
    memo.Seal();
    before = bc3header::GetStats();
    {
        bc3header::MemoScope scope{memo};
        for (unsigned i = 0; i < 100; ++i)
            Require(base.GetHash() == reference, "Memo mismatch");
    }
    Require(bc3header::GetStats().computations == before.computations, "Memo recomputed a hash");
    if (budget == 1) {
        const auto entries = after.entries;
        std::vector<uint256> expected;
        expected.reserve(entries * 3);
        for (size_t i = 0; i < entries * 3; ++i) {
            auto h = base;
            h.nNonce = 100 + i;
            expected.push_back(h.GetHash());
        }
        for (size_t i = 0; i < entries * 3; i += 37) {
            auto h = base;
            h.nNonce = 100 + i;
            Require(h.GetHash() == expected[i], "Cache churn returned a stale digest");
        }
        Require(bc3header::GetStats().evictions > 0, "Churn did not exercise eviction");
    }
    after = bc3header::GetStats();
    Require(after.cache_bytes <= budget * 1024 * 1024, "Cache exceeded budget");
    bool frozen = false;
    try {
        bc3header::Initialize("invalid", budget);
    } catch (const std::exception&) {
        frozen = true;
    }
    Require(frozen, "Invalid configuration accepted");
    frozen = false;
    try {
        bc3header::Initialize("compact", budget + 1);
    } catch (const std::exception&) {
        frozen = true;
    }
    Require(frozen, "Cache configuration changed after initialization");
    std::cout << "selftest passed; cache_bytes=" << after.cache_bytes << " entries=" << after.entries << " computations=" << after.computations << " hits=" << after.hits << " evictions=" << after.evictions << '\n';
}
} // namespace
int main(int argc, char** argv)
{
    try {
        Require(argc >= 2, "Usage: bc3_header_tool hash|mine|audit|selftest [compact|fast] [cache MiB] [audit file] [expected tip]");
        const std::string operation = argv[1];
        const auto budget = argc > 3 ? std::stoul(argv[3]) : 0;
        bc3header::Initialize(argc > 2 ? argv[2] : "compact", budget);
        if (operation == "selftest") {
            SelfTest(budget);
            return 0;
        }
        if (operation == "audit") {
            Require(argc == 6, "audit requires corpus path and pinned tip");
            std::ifstream input(argv[4], std::ios::binary);
            Require(bool(input), "Cannot open corpus");
            uint256 previous;
            bc3header::Serialized bytes;
            size_t count = 0;
            while (input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
                const auto header = Decode(bytes);
                Require(header.hashPrevBlock == previous, "Historical parent or hash mismatch");
                Require((static_cast<uint32_t>(header.nVersion) & 0x800) == 0, "Historical bit11 set");
                previous = header.GetHash();
                ++count;
            }
            Require(input.eof() && input.gcount() == 0, "Partial header in corpus");
            Require(previous.GetHex() == argv[5], "Historical tip hash mismatch");
            std::cout << "verified " << count << " historical headers; tip=" << previous.GetHex() << '\n';
            return 0;
        }
        Require(operation == "hash" || operation == "mine", "Unknown operation");
        for (std::string line; std::getline(std::cin, line);) {
            auto header = Decode(Unhex(line));
            if (operation == "mine") {
                bool negative, overflow;
                arith_uint256 target;
                target.SetCompact(header.nBits, &negative, &overflow);
                Require(!negative && !overflow && target != 0, "Invalid mining target");
                uint64_t attempts = 0;
                const auto mining_hash = [&] {
                    return (static_cast<uint32_t>(header.nVersion) & BC3_VBIT) ? bc3header::HashUncached(header) : header.GetHash();
                };
                while (UintToArith256(mining_hash()) > target) {
                    ++header.nNonce;
                    Require(++attempts < 1000000, "Offline mining attempt bound exceeded");
                }
                std::cout << Hex(bc3header::Serialize(header)) << ' ';
            }
            std::cout << header.GetHash().GetHex() << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
