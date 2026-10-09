// Benchmark the actual historical Core SHA3-256 implementation against the
// current BC3Hash wrapper. This program is a build/test tool, not node code.
#include <bc3/bc3.hpp>
#include <consensus/params.h>
#include <crypto/sha3.h>
#include <time.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <vector>

using Clock = std::chrono::steady_clock;
double cpu_ns()
{
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return double(t.tv_sec) * 1e9 + double(t.tv_nsec);
}
template <class F>
double measure(const char* name, F function, unsigned iterations)
{
    std::vector<double> times;
    bc3::Digest digest{};
    for (unsigned trial = 0; trial < 7; ++trial) {
        std::array<std::uint8_t, 80> header{};
        header[0] = 0;
        header[1] = 0x18;
        header[3] = 0x20;
        for (unsigned i = 0; i < 16; ++i) {
            digest = function(header);
            std::copy(digest.begin(), digest.end(), header.begin() + 4);
        }
        const auto before = cpu_ns();
        const auto wall = Clock::now();
        for (unsigned i = 0; i < iterations; ++i) {
            header[76] = std::uint8_t(i);
            header[77] = std::uint8_t(i >> 8);
            header[78] = std::uint8_t(i >> 16);
            header[79] = std::uint8_t(i >> 24);
            digest = function(header);
            std::copy(digest.begin(), digest.end(), header.begin() + 4);
        }
        const auto elapsed = cpu_ns() - before;
        times.push_back(elapsed / iterations);
        std::cout << name << " sample " << trial << " CPU ns/hash " << elapsed / iterations << " wall ns/hash "
                  << std::chrono::duration<double, std::nano>(Clock::now() - wall).count() / iterations << '\n';
    }
    std::sort(times.begin(), times.end());
    std::cout << name << " median CPU ns/hash " << times[3] << " checksum " << bc3::hex(digest) << '\n';
    return times[3];
}
int main(int argc, char** argv)
{
    const auto mode = argc > 1 ? std::string_view(argv[1]) : "compact";
    if (mode != "compact" && mode != "fast") return 1;
    bc3::configure(mode == "fast" ? bc3::Mode::fast : bc3::Mode::compact);
    bc3::initialize();
    std::cout << std::fixed << std::setprecision(3) << "Mode " << mode << "; changing serialized 80-byte headers; initialization excluded\n";
    const auto old = measure("Core SHA3-256t", [](const auto& bytes) {
        bc3::Digest result;
        SHA3_256 h;
        h.Write(bytes).Finalize(result);
        h.Reset().Write(result).Finalize(result);
        h.Reset().Write(result).Finalize(result);
        return result;
    }, 200000);
    const auto current = measure("BC3Hash", [](const auto& bytes) { return bc3::bc3hash(bytes.data(), bytes.size()); }, 1000);
    const Consensus::Params params{};
    const double occupancy_inverse = double(params.BC3HashOccupancyDenominator) / params.BC3HashOccupancyNumerator;
    const double consensus_multiplier = double(params.BC3HashFactorDenominator) / params.BC3HashFactorNumerator * occupancy_inverse;
    std::cout << std::setprecision(12) << "Measured hash-cost ratio = " << old / current << "; slowdown = " << current / old
              << "; illustrative measured target multiplier at occupancy " << params.BC3HashOccupancyNumerator << '/' << params.BC3HashOccupancyDenominator
              << " = " << occupancy_inverse * current / old << "; fixed consensus target multiplier = " << consensus_multiplier << '\n';
}
