// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
#include <crypto/bc3/standard_hashes.hpp>

#include <algorithm>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
using namespace bc3::standard;
template <class Array>
void output(const Array& a)
{
    constexpr char digits[] = "0123456789abcdef";
    for (auto byte : a)
        std::cout << digits[byte >> 4] << digits[byte & 15];
    std::cout << ' ';
}
int main()
{
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream row(line);
        std::string hex;
        std::size_t chunk;
        unsigned personal;
        if (!(row >> hex >> chunk >> personal) || !chunk) return 1;
        std::vector<std::uint8_t> input;
        if (hex != "-")
            for (std::size_t i = 0; i < hex.size(); i += 2)
                input.push_back(std::uint8_t(std::stoul(hex.substr(i, 2), nullptr, 16)));
        std::array<std::uint8_t, 8> ps{};
        std::array<std::uint8_t, 16> pb{};
        if (personal) {
            for (unsigned i = 0; i < 8; ++i)
                ps[i] = std::uint8_t(i * 29 + 3);
            for (unsigned i = 0; i < 16; ++i)
                pb[i] = std::uint8_t(i * 17 + 11);
        }
        Sha3 a(224), b(256), c(384), d(512);
        Sha512 e;
        Ripemd160 f;
        Blake2s g(ps);
        Blake2b h(pb);
        for (std::size_t pos = 0; pos < input.size(); pos += chunk) {
            const auto n = std::min(chunk, input.size() - pos);
            const auto* p = input.data() + pos;
            a.update(p, n);
            b.update(p, n);
            c.update(p, n);
            d.update(p, n);
            e.update(p, n);
            f.update(p, n);
            g.update(p, n);
            h.update(p, n);
        }
        // Empty updates must preserve a pending full BLAKE2 final block.
        a.update(nullptr, 0);
        b.update(nullptr, 0);
        c.update(nullptr, 0);
        d.update(nullptr, 0);
        e.update(nullptr, 0);
        f.update(nullptr, 0);
        g.update(nullptr, 0);
        h.update(nullptr, 0);
        std::array<std::uint8_t, 28> da;
        std::array<std::uint8_t, 32> db;
        std::array<std::uint8_t, 48> dc;
        std::array<std::uint8_t, 64> dd;
        a.finish(da.data());
        b.finish(db.data());
        c.finish(dc.data());
        d.finish(dd.data());
        output(da);
        output(db);
        output(dc);
        output(dd);
        output(e.finish());
        output(f.finish());
        output(g.finish());
        output(h.finish());
        std::cout << '\n';
    }
}
