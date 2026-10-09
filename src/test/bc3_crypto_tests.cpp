// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
#include <bc3/bc3.hpp>
#include <crypto/bc3/constants.hpp>
#include <crypto/bc3/mix_internal.hpp>
#include <secp256k1.h>

#include <boost/multiprecision/cpp_int.hpp>

#include <algorithm>
#include <fstream>
#include <future>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <vector>

using boost::multiprecision::cpp_int;
using namespace bc3::detail;
using namespace bc3::detail::constants;
namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
template <class F>
void throws(F function)
{
    bool threw = false;
    try {
        function();
    } catch (const std::exception&) {
        threw = true;
    }
    require(threw, "Expected exception");
}
template <std::size_t L>
cpp_int big(UInt<L> a)
{
    cpp_int result = 0;
    for (std::size_t i = L; i--;) {
        result <<= 64;
        result += a.v[i];
    }
    return result;
}
std::string unhex(std::string_view hex)
{
    if (hex == "-") return {};
    require(hex.size() % 2 == 0, "Odd hex length");
    std::string result;
    for (std::size_t i = 0; i < hex.size(); i += 2)
        result += static_cast<char>(std::stoul(std::string(hex.substr(i, 2)), nullptr, 16));
    return result;
}
template <class M>
void arithmetic(std::mt19937_64& rng)
{
    using U = typename M::U;
    const auto p = big(M::modulus());
    const std::array<U, 8> edges{U(), U(1), U(2), M::modulus() - U(1), M::modulus(),
                                 M::modulus() + U(1), ~U(), ~U(1)};
    auto check = [&](const U& a, const U& b) {
        require(big(M::mul(a, b)) == (big(a) * big(b)) % p, "Modular multiplication");
        require(big(M::square(a)) == (big(a) * big(a)) % p, "Modular square");
    };
    for (const auto& a : edges)
        for (const auto& b : edges)
            check(a, b);
    for (unsigned i = 0; i < 4000; ++i) {
        U a, b;
        for (auto& x : a.v)
            x = rng();
        for (auto& x : b.v)
            x = rng();
        check(a, b);
        if (i < 12) {
            require(big(M::pow(a, b)) == boost::multiprecision::powm(big(a), big(b), p), "Modular exponentiation");
            FixedExponent<M> fixed(b);
            require(fixed(a) == M::pow(a, b), "Fixed exponent schedule");
            auto paired = fixed.pair(a, b);
            require(paired.first == fixed(a) && paired.second == fixed(b), "Paired fixed exponent");
        }
    }
    require(FixedExponent<M>(U())(U()) == U(1), "Zero exponent");
    require(FixedExponent<M>(U(1))(U(7)) == U(7), "Exponent one");
}
template <class M>
void fixed_power(const typename M::U& base, std::mt19937_64& rng)
{
    using U = typename M::U;
    FixedPower<M> power(base);
    for (unsigned i = 0; i < 24; ++i) {
        U exponent;
        for (auto& x : exponent.v)
            x = rng();
        if (i == 0) exponent = U();
        if (i == 1) exponent = ~U();
        require(big(power(exponent)) == boost::multiprecision::powm(big(base), big(exponent), big(M::modulus())), "Fixed-base exponentiation");
        auto paired = power.pair(exponent, ~exponent);
        require(paired.first == power(exponent) && paired.second == power(~exponent), "Paired fixed-base power");
    }
}
void inverses(std::mt19937_64& rng)
{
    auto check = [](U256 a) {
        auto inverse = inverse256(a);
        if (F256::normalize(a).zero())
            require(inverse.zero(), "Inverse of zero");
        else
            require((big(inverse) * big(a)) % big(F256::modulus()) == 1, "Independent modular inverse");
        require(inverse < F256::modulus(), "Canonical inverse");
    };
    for (unsigned i = 0; i < 512; ++i) {
        check(U256(i));
        check(F256::modulus() - U256(i));
        check(F256::modulus() + U256(i));
    }
    for (unsigned i = 0; i < 256; ++i) {
        U256 bit;
        bit.v[i / 64] = std::uint64_t(1) << (i % 64);
        check(bit);
    }
    // Stress quotient-boundary cases and long Euclidean continued fractions.
    U256 previous(1), current(1);
    for (unsigned i = 0; i < 370; ++i) {
        check(current);
        check(current - U256(1));
        check(current + U256(1));
        const auto next = previous + current;
        previous = current;
        current = next;
    }
    for (unsigned i = 0; i < 100000; ++i) {
        U256 a;
        for (auto& x : a.v)
            x = rng();
        check(a);
    }
}
void curve(std::mt19937_64& rng)
{
    constexpr auto order = U256::hex("fffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141");
    const std::array<std::pair<U256, U256>, 5> bases{{{H_x, H_y}, {J_x, J_y}, {K_x, K_y}, {L_x, L_y}, {U256::hex("79be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"), U256::hex("483ada7726a3c4655da4fbfc0e1108a8fd17b448a68554199c47d08ffb10d4b8")}}};
    secp256k1_selftest();
    for (unsigned point = 0; point < bases.size(); ++point) {
        unsigned char encoded[65] = {4};
        bases[point].first.store(encoded + 1);
        bases[point].second.store(encoded + 33);
        secp256k1_pubkey base;
        require(secp256k1_ec_pubkey_parse(secp256k1_context_static, &base, encoded, 65), "Curve base parse");
        const std::array<U256, 8> edges{U256(), U256(1), U256(2), order - U256(1), order, order + U256(1), ~U256(), U256(255)};
        for (unsigned i = 0; i < 48; ++i) {
            U256 scalar;
            for (auto& x : scalar.v)
                x = rng();
            if (i < edges.size()) scalar = edges[i];
            auto result = curve_multiply(point, scalar);
            scalar = scalar >= order ? scalar - order : scalar;
            if (scalar.zero()) {
                require(result == std::make_pair(INVALID_POINT_x, INVALID_POINT_y), "Invalid point sentinel");
                continue;
            }
            auto expected = base;
            unsigned char bytes[32];
            scalar.store(bytes);
            require(secp256k1_ec_pubkey_tweak_mul(secp256k1_context_static, &expected, bytes), "Curve reference multiply");
            std::size_t size = 65;
            require(secp256k1_ec_pubkey_serialize(secp256k1_context_static, encoded, &size, &expected, SECP256K1_EC_UNCOMPRESSED), "Curve reference serialize");
            require(result.first == U256::load(encoded + 1) && result.second == U256::load(encoded + 33), "Curve table multiplication");
        }
    }
}
void supplied_vectors()
{
    std::ifstream file(std::string(BC3_SOURCE_DIR) + "/doc/bc3/reference/params-testvecs");
    std::string line, input;
    unsigned passed = 0;
    while (std::getline(file, line)) {
        if (line.rfind("Vector = 0x", 0) == 0) input = unhex(line.substr(11));
        if (line.rfind("Vector = \"", 0) == 0) input = line.substr(10, line.size() - 11);
        if (line.rfind("BC3Mix = 0x", 0) == 0) {
            require(bc3::hex(bc3::bc3mix(input.data(), input.size())) == line.substr(11), "Supplied BC3Mix vector");
            ++passed;
        }
    }
    require(passed == 11, "Missing supplied vectors");
}
void extra_vectors()
{
    std::ifstream file(std::string(BC3_SOURCE_DIR) + "/doc/bc3/vectors/reference-vectors.tsv");
    std::string line;
    unsigned passed = 0;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream fields(line);
        std::string input, mix_hex, hash_hex;
        fields >> input >> mix_hex >> hash_hex;
        input = unhex(input);
        const auto mix = bc3::bc3mix(input.data(), input.size());
        const auto hash = bc3::bc3hash(input.data(), input.size());
        require(bc3::hex(mix) == mix_hex, "Python mix vector");
        require(bc3::hex(hash) == hash_hex, "Python hash vector");
        for (std::size_t chunk : {1, 7, 63, 64, 65, 127}) {
            bc3::Mix m;
            bc3::Hash h;
            m.update(nullptr, 0);
            h.update(nullptr, 0);
            for (std::size_t i = 0; i < input.size(); i += chunk) {
                const auto count = std::min(chunk, input.size() - i);
                m.update(input.data() + i, count);
                h.update(input.data() + i, count);
            }
            require(m.finish() == mix, "Streaming mix boundary");
            require(h.finish() == hash, "Streaming hash boundary");
            throws([&] { m.update(nullptr, 0); });
            throws([&] { h.finish(); });
        }
        // Deliberately unaligned input must work, including the fixed 512-bit API.
        auto unaligned = std::string(1, 'x') + input;
        require(bc3::bc3mix(unaligned.data() + 1, input.size()) == mix, "Unaligned input");
        if (input.size() == 64) require(bc3::bc3mix512(unaligned.data() + 1) == mix, "Fixed 512-bit API");
        ++passed;
    }
    require(passed == 14, "Missing Python vectors");
}
void threads()
{
    // Concurrent first-use initialization is tested before any serial hash call.
    constexpr const char* expected = "92840aa612dc4108a72ecfec159db4166fa15b82f1646dc126a170a8664a3a54";
    std::array<std::future<void>, 4> workers;
    for (auto& worker : workers)
        worker = std::async(std::launch::async, [=] {
            bc3::Block512 zero{};
            for (unsigned i = 0; i < 16; ++i)
                require(bc3::hex(bc3::bc3mix512(zero)) == expected, "Concurrent hashing");
        });
    for (auto& worker : workers)
        worker.get();
}
} // namespace
int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "fast") bc3::configure(bc3::Mode::fast);
    try {
        std::mt19937_64 rng(7);
        arithmetic<M64>(rng);
        arithmetic<F64>(rng);
        arithmetic<M128>(rng);
        arithmetic<F128>(rng);
        arithmetic<M256>(rng);
        arithmetic<F256>(rng);
        arithmetic<M512>(rng);
        arithmetic<F512>(rng);
        fixed_power<F64>(g64, rng);
        fixed_power<F128>(g128, rng);
        fixed_power<F256>(g256, rng);
        fixed_power<F512>(g512, rng);
        inverses(rng);
        threads();
        curve(rng);
        supplied_vectors();
        extra_vectors();
        throws([] { bc3::bc3mix512(nullptr); });
        throws([] { bc3::bc3mix(nullptr, 1); });
        throws([] { bc3::bc3hash(nullptr, 1); });
        bc3::Mix moved, destination(std::move(moved));
        throws([&] { moved.finish(); });
        require(destination.finish() == bc3::bc3mix(nullptr, 0), "Moved state");
        std::cout << "11 supplied + 14 Python vectors, arithmetic, curve edges, streaming, and concurrency passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
