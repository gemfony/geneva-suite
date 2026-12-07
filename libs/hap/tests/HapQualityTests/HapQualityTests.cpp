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
 * The statistical quality of the numbers hap delivers, and the contract of its engines.
 *
 * The source cases draw a million words from a proxy of each source (QUEUE, LOCAL, STAGED,
 * QUARANTINE) and check what any sound generator shows: values uniform on [0,1)
 * (Kolmogorov-Smirnov), uniform top bits (chi-squared), no correlation of neighbours, half of all
 * bits set. They run through the shipped pipeline -- the producers, the shared pools, and the SIMD
 * bulk refill on hosts where it is compiled in -- so a broken lane, a package served in pieces, or a
 * pool refilled wrongly shows here. The distribution cases check that hap's own distributions draw
 * with the parameters they were given. The bounds are far outside what a sound source reaches (5 to
 * 20 standard errors, Invariant 18), so a red means a defect, not chance; heavier batteries (e.g.
 * TestU01) are out of scope.
 *
 * The engine cases are deterministic: they seed the scalar xoshiro256++ engine themselves and check
 * its contract (Invariant 18 concerns hap's stream, not an engine seeded by the test).
 */

#include <cmath>
#include <cstdint>
#include <random>
#include <tuple>
#include <vector>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include "GHapTestStatistics.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"
#include "hap/GXoshiro256pp.hpp"

using namespace Gem::Hap;
using namespace Gem::Hap::Testing;

namespace {
constexpr std::uint64_t N = 1'000'000;
} // namespace

TEMPLATE_TEST_CASE(
    "Hap quality: the words of a source are uniform and independent",
    "[hap][quality]",
    GRandomT<RandomSource::QUEUE>,
    GRandomT<RandomSource::LOCAL>,
    GRandomT<RandomSource::STAGED>,
    GRandomT<RandomSource::QUARANTINE>
) {
    // A million words cross many packages (QUEUE: 10000 words each), chunks and pool refills
    // (STAGED and QUARANTINE: 4096 words each), so the seams between them are checked as well.
    TestType rng;
    std::vector<std::uint64_t> words(N);
    for(auto &w : words) {
        w = rng();
    }
    std::vector<double> unit(N);
    for(std::size_t i = 0; i < N; ++i) {
        unit[i] = toUnit(words[i]);
    }

    // Critical value at alpha = 1e-3 is 1.95/sqrt(N) ~ 0.00195
    CHECK(ksDistanceToUniform(unit) < 0.0040);
    // chi^2(0.999, 255) ~ 330.5
    CHECK(chiSquaredOfTopByte(words) < 400.0);
    // Standard error 1/sqrt(N) = 1e-3: 5 standard errors
    CHECK(std::abs(lag1Correlation(unit)) < 0.005);
    // 6.4e7 bits, standard error 6.25e-5: 8 standard errors
    CHECK(std::abs(bitFraction(words) - 0.5) < 0.0005);
}

TEST_CASE(
    "Hap quality: the normal distribution draws both values of a pair with its parameters",
    "[hap][quality][distributions]"
) {
    // The polar method makes two values per step and keeps the second for the next call. Both
    // halves must have the distribution's mean and standard deviation: the second is checked on
    // its own, so that a cached value that misses the scale or the shift is seen.
    constexpr std::size_t N_PAIRS = 200'000;
    constexpr double MEAN = 2.;
    constexpr double SIGMA = 3.;
    GRandom rng;
    GNormalDistributionT<double> normal(MEAN, SIGMA);
    std::vector<double> first(N_PAIRS);
    std::vector<double> second(N_PAIRS);
    for(std::size_t i = 0; i < N_PAIRS; ++i) {
        first[i] = normal(rng);
        second[i] = normal(rng);
    }
    // Standard errors: mean 3/sqrt(2e5) ~ 0.0067, sd ~ 0.0047; the bands are 9 and 19 of them
    for(auto const *half : {&first, &second}) {
        auto const [mean, sd] = Gem::Common::standardDeviation(*half);
        CHECK(std::abs(mean - MEAN) < 0.06);
        CHECK(std::abs(sd - SIGMA) < 0.09);
    }
}

TEST_CASE(
    "Hap quality: each peak of the bi-normal distribution has its own position and width",
    "[hap][quality][distributions]"
) {
    // The peaks lie 40 apart around 0, with widths 1 (left) and 3 (right): a value of one peak
    // crosses 0 with a chance below 1e-10, so the sign tells the peaks apart. Each peak must sit at
    // its place with its own width, and half of the values must fall into each.
    constexpr std::size_t N_DRAWS = 200'000;
    GRandom rng;
    GBiNormalDistributionT<double> bi_normal(0., 1., 3., 40.);
    std::vector<double> left;
    std::vector<double> right;
    for(std::size_t i = 0; i < N_DRAWS; ++i) {
        double const x = bi_normal(rng);
        (x < 0. ? left : right).push_back(x);
    }
    // The fraction has a standard error of 0.0011; the band is 9 of them
    CHECK(std::abs(static_cast<double>(left.size()) / N_DRAWS - 0.5) < 0.01);
    auto const [left_mean, left_sd] = Gem::Common::standardDeviation(left);
    auto const [right_mean, right_sd] = Gem::Common::standardDeviation(right);
    // Standard errors for 1e5 values: means 0.0032 and 0.0095, widths 0.0022 and 0.0067
    CHECK(std::abs(left_mean + 20.) < 0.05);
    CHECK(std::abs(right_mean - 20.) < 0.1);
    CHECK(std::abs(left_sd - 1.) < 0.03);
    CHECK(std::abs(right_sd - 3.) < 0.09);
}

TEST_CASE("Hap quality: scalar xoshiro256++ engine contract", "[hap][quality]") {
    SECTION("reproducible from a fixed seed") {
        GXoshiro256pp a(12345ULL);
        GXoshiro256pp b(12345ULL);
        for(int i = 0; i < 1000; ++i) {
            REQUIRE(a() == b());
        }
    }
    SECTION("different seeds diverge") {
        GXoshiro256pp a(1ULL);
        GXoshiro256pp b(2ULL);
        bool differ = false;
        for(int i = 0; i < 1000 && !differ; ++i) {
            if(a() != b()) {
                differ = true;
            }
        }
        REQUIRE(differ);
    }
    SECTION("default construction uses one fixed seed") {
        GXoshiro256pp a;
        GXoshiro256pp b;
        GXoshiro256pp seeded(12345ULL);
        bool differs_from_seeded = false;
        for(int i = 0; i < 100; ++i) {
            auto const x = a();
            REQUIRE(x == b());
            differs_from_seeded = differs_from_seeded || (x != seeded());
        }
        CHECK(differs_from_seeded);
    }
    SECTION("discard(z) skips z draws") {
        GXoshiro256pp skipped(12345ULL);
        GXoshiro256pp drawn(12345ULL);
        skipped.discard(37);
        for(int i = 0; i < 37; ++i) {
            std::ignore = drawn();
        }
        for(int i = 0; i < 20; ++i) {
            REQUIRE(skipped() == drawn());
        }
    }
    SECTION("full 64-bit range advertised") {
        REQUIRE((GXoshiro256pp::min)() == 0ULL);
        REQUIRE((GXoshiro256pp::max)() == UINT64_MAX);
    }
}
