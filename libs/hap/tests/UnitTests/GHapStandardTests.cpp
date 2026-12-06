/**
 * @file GHapStandardTests.cpp
 */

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

#include <random>
#include <tuple>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "GHapTests.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "hap/GRandomDefines.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomFactory.hpp"

TEST_CASE_METHOD(GHapTests, "GHap no_failure_expected", "[hap][standard]") {
    no_failure_expected();
}

TEST_CASE_METHOD(GHapTests, "GHap failures_expected", "[hap][standard][failures-expected]") {
    failures_expected();
}

// A request of 0 producer threads must auto-size to the hardware (not fall back to a fixed 2).
TEST_CASE("GHap autoProducerThreadCount is hardware-derived and clamped", "[hap][standard]") {
    const std::uint16_t n = Gem::Hap::autoProducerThreadCount();

    // Always within the documented clamp, and never zero (so producers actually start).
    REQUIRE(n >= Gem::Hap::DEFAULT_01_PRODUCER_THREADS);
    REQUIRE(n <= Gem::Hap::MAX_AUTO_PRODUCER_THREADS);

    // Exactly the clamp(hw / divisor, floor, cap) the helper documents, of the hardware threads
    // assigned to the process.
    const unsigned int hw = Gem::Common::getNHardwareThreads();
    const unsigned int scaled = std::max<unsigned int>(
        Gem::Hap::DEFAULT_01_PRODUCER_THREADS,
        hw / Gem::Hap::PRODUCER_THREADS_HW_DIVISOR
    );
    const std::uint16_t expected = static_cast<std::uint16_t>(
        std::min<unsigned int>(scaled, Gem::Hap::MAX_AUTO_PRODUCER_THREADS)
    );
    REQUIRE(n == expected);
}

TEST_CASE("GHap seeds carry more than 32 bits", "[hap][standard]") {
    // Every seed carries 64 bits, so that each engine -- a producer's or the private one of a LOCAL
    // proxy -- can start in more than 2^32 states (with only 2^32, two of many engines share a
    // stream). A 64-bit seed has a high half of zero with probability 2^-32; among 64 seeds that
    // does not happen for all of them.
    if(sizeof(Gem::Hap::seed_type) < 8) {
        SKIP("the seed type of this platform holds 32 bits");
    }
    bool high_bits_seen = false;
    for(int i = 0; i < 64; ++i) {
        const std::uint64_t seed = Gem::Hap::randomFactory()->getSeed();
        if((seed >> 32U) != 0U) {
            high_bits_seen = true;
        }
    }
    CHECK(high_bits_seen);
}

TEST_CASE("GHap factory exposes supply-health counters", "[hap][standard]") {
    auto const factory = Gem::Hap::randomFactory();

    // Draw a few containers; a healthy supply hands them out (producers auto-start on first access).
    bool got = false;
    for(int i = 0; i < 100 && not got; ++i) {
        if(auto const p = factory->getNewRandomContainer()) {
            got = true;
        }
    }
    REQUIRE(got);

    // The production counter must reflect that packages were produced to satisfy those draws.
    REQUIRE(factory->nPackagesProduced() > 0);

    // The starvation counter is readable and monotonic; we do not assert > 0 (a healthy supply may
    // never time out), only that it is queryable without side effects.
    const std::uint64_t t1 = factory->nGetTimeouts();
    const std::uint64_t t2 = factory->nGetTimeouts();
    REQUIRE(t2 >= t1);
}

// setNRandomNumberThreads() must record the new count even when the producer threads are already
// running. Guards against a getter that keeps the stale value, from which every subsequent grow
// request re-computes its delta, silently spawning duplicate producers.
TEST_CASE(
    "GHap setNRandomNumberThreads keeps its count in step with the running pool",
    "[hap][standard]"
) {
    auto const factory = Gem::Hap::randomFactory();

    // Ensure the producer threads are running (they start lazily on the first draw).
    bool got = false;
    for(int i = 0; i < 100 && not got; ++i) {
        if(auto const p = factory->getNewRandomContainer()) {
            got = true;
        }
    }
    REQUIRE(got);

    const std::uint16_t before = factory->nRandomNumberThreads();
    REQUIRE(before > 0);

    // Grow the running pool: the stored count must follow the request.
    const auto target = static_cast<std::uint16_t>(before + 2);
    factory->setNRandomNumberThreads(target);
    REQUIRE(factory->nRandomNumberThreads() == target);

    // Repeating the same request is a no-op (the delta is computed from the CURRENT pool size).
    factory->setNRandomNumberThreads(target);
    REQUIRE(factory->nRandomNumberThreads() == target);

    // A decrease while threads run is refused (warning) and leaves the count unchanged.
    factory->setNRandomNumberThreads(1);
    REQUIRE(factory->nRandomNumberThreads() == target);
}

TEST_CASE(
    "bi_normal_distribution: reset() forgets cached values and restoreParams() restores",
    "[hap][standard]"
) {
    // reset() restores the construction parameters and drops the cached second value of the
    // embedded normal distribution, as reset() does for the standard distributions, and the class
    // is assignable. A standard engine is used here (not hap): a copy of it repeats its draws, so
    // that two draws can be compared.
    using Gem::Hap::GBiNormalDistributionT;
    GBiNormalDistributionT<double> used(1., 2., 1., 3.);
    std::mt19937_64 engine(std::random_device{}());
    std::ignore = used(engine); // the normal distribution keeps the second value of its pair
    auto engine_copy = engine;
    used.reset();
    GBiNormalDistributionT<double> fresh(1., 2., 1., 3.);
    CHECK(used(engine) == fresh(engine_copy)); // nothing cached is used after reset()

    // reset() keeps the parameters; restoreParams() returns to those of the construction
    used.param(GBiNormalDistributionT<double>::param_type(0., 1., 1., 1.));
    used.reset();
    CHECK(used.mean() == 0.);
    used.restoreParams();
    CHECK(used.mean() == 1.);
    CHECK(used.distance() == 3.);

    CHECK(std::is_copy_assignable_v<GBiNormalDistributionT<double>>);
    if constexpr(std::is_copy_assignable_v<GBiNormalDistributionT<double>>) {
        GBiNormalDistributionT<double> assigned;
        assigned = fresh;
        CHECK(assigned == fresh);
    }
}
