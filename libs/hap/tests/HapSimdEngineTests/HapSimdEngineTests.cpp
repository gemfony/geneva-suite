/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

/*
 * Tests of the bulk engines that hap's producers fill their packages with: the SIMD engine
 * (GXoshiro256ppSimd: AVX2 on x86-64, NEON on AArch64) and the engine of standard C++
 * (Detail::GXoshiro256ppLanes, every architecture). The engines are private to the library, so
 * CMakeLists.txt compiles this file with the SIMD definition (and -mavx2) the library itself is built
 * with, where it has one, and with the library's private headers on the include path.
 *
 * An engine runs one xoshiro256++ stream per lane, seeded from one splitmix64 sequence: lane k
 * takes its four state words after the 4k words of the lanes before it, so it is the scalar engine
 * GXoshiro256pp seeded with seed + 4k * 0x9e3779b97f4a7c15 (splitmix64 adds that constant before each
 * output). Every lane is compared with that scalar engine bit for bit, so a wrong rotation or shift,
 * a lane that repeats another, or a mixed-up interleaving fails at once. Statistics cannot see these
 * faults: two equal lanes or a slightly wrong rotation still pass them. These engines are seeded by
 * the test, so the expected words are fixed (Invariant 18 concerns hap's stream). The statistical
 * case draws from engines seeded by std::random_device and checks what every sound generator shows,
 * with bands far outside chance (Invariant 18: no stochastic outcome is pinned to one run).
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <tuple>
#include <vector>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include "GHapTestStatistics.hpp"
#include "GXoshiro256ppLanes.hpp"
#include "hap/GXoshiro256pp.hpp"
#include "hap/GXoshiro256ppSIMD.hpp"

using namespace Gem::Hap;

namespace {
constexpr std::uint64_t SEED = 0xDEADBEEFCAFEF00DULL;
/// The constant splitmix64 adds to its state before each output
constexpr std::uint64_t SPLITMIX_STEP = 0x9e3779b97f4a7c15ULL;
constexpr std::size_t N_BLOCKS = 1000;

/**
 * The scalar engine that produces lane k of a SIMD engine seeded with seed.
 *
 * @param seed The seed of the SIMD engine
 * @param lane The lane
 * @return The scalar engine of that lane
 */
GXoshiro256pp laneReference(std::uint64_t seed, std::size_t lane) {
    return GXoshiro256pp(seed + (4 * lane * SPLITMIX_STEP));
}
} // namespace

TEST_CASE("Hap portable engine: every lane is the scalar engine of its seed", "[hap][simd]") {
    constexpr std::size_t PORTABLE_LANES = Detail::GXoshiro256ppLanes::LANES;
    Detail::GXoshiro256ppLanes engine(SEED);
    std::vector<std::uint64_t> words(N_BLOCKS * PORTABLE_LANES);
    engine.generate(words.data(), words.size()); // lane k writes positions k, k + LANES, ...
    for(std::size_t lane = 0; lane < PORTABLE_LANES; ++lane) {
        INFO("lane " << lane);
        auto reference = laneReference(SEED, lane);
        std::size_t n_mismatches = 0;
        for(std::size_t block = 0; block < N_BLOCKS; ++block) {
            if(words[(block * PORTABLE_LANES) + lane] != reference()) {
                ++n_mismatches;
            }
        }
        CHECK(n_mismatches == 0);
    }
}

TEST_CASE("Hap portable engine: a fill that ends inside a block keeps the order", "[hap][simd]") {
    // The words of fills of odd sizes, one after the other, are the words of one full fill
    constexpr std::size_t PORTABLE_LANES = Detail::GXoshiro256ppLanes::LANES;
    Detail::GXoshiro256ppLanes full(SEED);
    Detail::GXoshiro256ppLanes partial(SEED);
    std::vector<std::uint64_t> expected(4 * PORTABLE_LANES);
    std::vector<std::uint64_t> got((3 * PORTABLE_LANES) + 1);
    full.generate(expected.data(), expected.size());
    partial.generate(got.data(), got.size());
    CHECK(std::vector<std::uint64_t>(expected.begin(), expected.begin() + got.size()) == got);
}

#if defined(HAP_AVX2_BACKEND) || defined(HAP_NEON_BACKEND)
#define HAP_BULK_ENGINES Detail::GXoshiro256ppLanes, GXoshiro256ppSimd
#else
#define HAP_BULK_ENGINES Detail::GXoshiro256ppLanes
#endif

TEMPLATE_TEST_CASE(
    "Hap bulk engines: the words are uniform and independent",
    "[hap][simd][quality]",
    HAP_BULK_ENGINES
) {
    // A million words from an engine with a seed of std::random_device, filled in blocks of the size
    // of a package, so that the seams between fills are checked as well. The bands are those of
    // HapQualityTests: 5 to 20 standard errors.
    constexpr std::size_t N = 1'000'000;
    constexpr std::size_t BLOCK = 10'000;
    std::random_device entropy;
    TestType engine((static_cast<std::uint64_t>(entropy()) << 32U) | entropy());
    std::vector<std::uint64_t> words(N);
    for(std::size_t i = 0; i < N; i += BLOCK) {
        engine.generate(words.data() + i, BLOCK);
    }
    std::vector<double> unit(N);
    for(std::size_t i = 0; i < N; ++i) {
        unit[i] = Testing::toUnit(words[i]);
    }
    CHECK(Testing::ksDistanceToUniform(unit) < 0.0040);
    CHECK(Testing::chiSquaredOfTopByte(words) < 400.0);
    CHECK(std::abs(Testing::lag1Correlation(unit)) < 0.005);
    CHECK(std::abs(Testing::bitFraction(words) - 0.5) < 0.0005);
}

#if defined(HAP_AVX2_BACKEND) || defined(HAP_NEON_BACKEND)
namespace {
constexpr std::size_t LANES = GXoshiro256ppSimd::LANES;
} // namespace

TEST_CASE("Hap SIMD engine: every lane is the scalar engine of its seed", "[hap][simd]") {
    GXoshiro256ppSimd engine(SEED);
    std::vector<std::uint64_t> words(N_BLOCKS * LANES);
    engine.generate(words.data(), words.size()); // lane k writes positions k, k + LANES, ...
    for(std::size_t lane = 0; lane < LANES; ++lane) {
        INFO("lane " << lane);
        auto reference = laneReference(SEED, lane);
        std::size_t n_mismatches = 0;
        for(std::size_t block = 0; block < N_BLOCKS; ++block) {
            if(words[(block * LANES) + lane] != reference()) {
                ++n_mismatches;
            }
        }
        CHECK(n_mismatches == 0);
    }
}

TEST_CASE("Hap SIMD engine: a fill that ends inside a block keeps the order", "[hap][simd]") {
    // The words of an odd-sized fill are the leading words of a full fill of the same engine
    GXoshiro256ppSimd full(SEED);
    GXoshiro256ppSimd partial(SEED);
    std::vector<std::uint64_t> expected(4 * LANES);
    std::vector<std::uint64_t> got((3 * LANES) + 1);
    full.generate(expected.data(), expected.size());
    partial.generate(got.data(), got.size());
    CHECK(std::vector<std::uint64_t>(expected.begin(), expected.begin() + got.size()) == got);
}

TEST_CASE("Hap SIMD engine: single draws follow the order of a fill", "[hap][simd]") {
    GXoshiro256ppSimd filled(SEED);
    GXoshiro256ppSimd single(SEED);
    std::vector<std::uint64_t> words(10 * LANES);
    filled.generate(words.data(), words.size());
    for(std::size_t i = 0; i < words.size(); ++i) {
        INFO("draw " << i);
        REQUIRE(single() == words[i]);
    }
}

TEST_CASE("Hap SIMD engine: discard and default construction", "[hap][simd]") {
    SECTION("discard(z) skips z single draws") {
        GXoshiro256ppSimd skipped(SEED);
        GXoshiro256ppSimd drawn(SEED);
        constexpr unsigned long long Z = (3 * LANES) + 1; // ends inside a block
        skipped.discard(Z);
        for(unsigned long long i = 0; i < Z; ++i) {
            std::ignore = drawn();
        }
        for(int i = 0; i < 20; ++i) {
            REQUIRE(skipped() == drawn());
        }
    }
    SECTION("default construction uses one fixed seed") {
        GXoshiro256ppSimd a;
        GXoshiro256ppSimd b;
        GXoshiro256ppSimd seeded(SEED);
        bool differs_from_seeded = false;
        for(int i = 0; i < 100; ++i) {
            auto const x = a();
            REQUIRE(x == b());
            differs_from_seeded = differs_from_seeded || (x != seeded());
        }
        CHECK(differs_from_seeded);
    }
    SECTION("full 64-bit range advertised") {
        CHECK((GXoshiro256ppSimd::min)() == 0ULL);
        CHECK((GXoshiro256ppSimd::max)() == UINT64_MAX);
    }
}
#endif
