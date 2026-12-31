/**
 * @file GHapStandardTests.cpp
 *
 * The unit tests of hap's public API: the factory (seeds, the producer count, its counters and
 * sizes), the proxies of the four sources (integer draws over a range, copy and move), the
 * distributions (parameters, reset(), certain outcomes) and the pool of proxies. Each case is either
 * deterministic or compares with a band that a sound source never leaves (Invariant 18); a red
 * names the behaviour the case states.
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

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <random>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include "GHapTestStatistics.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/testing/GStandardTests.hpp"
#include "hap/GHapEnums.hpp"
#include "hap/GRandomDefines.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GRandomProxyPool.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Hap;

namespace {
constexpr std::size_t N_DRAWS = 100'000;
constexpr std::size_t N_SEEDS = 100'000;

/**
 * @brief Checks that uniform_int(-10, 10) drawn through the proxy stays in the range and reaches
 * every value, both bounds included.
 *
 * @param gr The proxy to draw from
 */
void requireUniformIntCoversRange(GRandomBase &gr) {
    constexpr std::int32_t MIN_VALUE = -10;
    constexpr std::int32_t MAX_VALUE = 10;
    std::uniform_int_distribution<std::int32_t> uniform_int(MIN_VALUE, MAX_VALUE);
    std::vector<std::size_t> hits(MAX_VALUE - MIN_VALUE + 1, 0);
    for(std::size_t i = 0; i < N_DRAWS; i++) {
        const std::int32_t value = uniform_int(gr);
        REQUIRE((value >= MIN_VALUE && value <= MAX_VALUE));
        hits.at(static_cast<std::size_t>(value - MIN_VALUE)) += 1;
    }
    // 1e5 draws over 21 values: each is hit about 4800 times
    for(std::size_t const n : hits) {
        CHECK(n > 0);
    }
}
} // namespace

TEST_CASE("GHap factory seeds stay distinct across batch refills", "[hap][standard]") {
    // The factory makes its seeds in batches of DEFAULT_SEED_VECTOR_SIZE, each from fresh entropy.
    // A batch made from a seed sequence that is not given new entropy repeats the previous one, so
    // the seeds would repeat with the batch's period while every two neighbours still differ: the
    // case therefore counts the distinct seeds of a run that crosses many refills. Seeds carry 64
    // bits, so chance repeats among 1e5 are practically zero; the bound tolerates a few, while a
    // repeating batch (90 % duplicates and more) misses it by orders of magnitude.
    REQUIRE(N_SEEDS > DEFAULT_SEED_VECTOR_SIZE);
    std::set<seed_type> distinct_seeds;
    for(std::size_t s = 0; s < N_SEEDS; s++) {
        distinct_seeds.insert(randomFactory()->getSeed());
    }
    const std::size_t max_tolerated_repeats = 64;
    INFO(
        "distinct seeds: " << distinct_seeds.size() << " out of " << N_SEEDS
                           << " drawn (batch size " << DEFAULT_SEED_VECTOR_SIZE << ')'
    );
    CHECK(distinct_seeds.size() + max_tolerated_repeats >= N_SEEDS);
}

TEST_CASE("GHap uniform_int draws reach both bounds of a closed range", "[hap][standard]") {
    GRandomT<RandomSource::LOCAL> local;
    GRandomT<RandomSource::QUEUE> queue;
    requireUniformIntCoversRange(local);
    requireUniformIntCoversRange(queue);
}

TEST_CASE(
    "GHap uniform_int over the widest int32 range draws without throwing",
    "[hap][standard]"
) {
    // The distance between the bounds does not fit into int32_t; the draw must still work through
    // the proxies.
    std::uniform_int_distribution<std::int32_t> uniform_int(
        -std::numeric_limits<std::int32_t>::max(),
        std::numeric_limits<std::int32_t>::max()
    );
    GRandomT<RandomSource::LOCAL> local;
    GRandomT<RandomSource::QUEUE> queue;
    for(std::size_t i = 0; i < N_DRAWS; i++) {
        std::ignore = uniform_int(local);
        std::ignore = uniform_int(queue);
    }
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
    "GHap distributions: a generator of 32 bits gives uniform values and normal deviates",
    "[hap][standard]"
) {
    // The fast uniform draw scales the high bits of a 64-bit value; a generator with fewer bits
    // must still give values spread over [0,1). Guards against values below 2^-32 from
    // std::mt19937, with which the polar method of the normal distribution never ends.
    std::mt19937 engine(std::random_device{}());
    constexpr int N_DRAWS = 10000;
    double sum_double = 0.;
    double sum_float = 0.;
    for(int i = 0; i < N_DRAWS; ++i) {
        const auto d = Gem::Hap::fastUniform01<double>(engine);
        const auto f = Gem::Hap::fastUniform01<float>(engine);
        REQUIRE(d >= 0.);
        REQUIRE(d < 1.);
        REQUIRE(f >= 0.f);
        REQUIRE(f < 1.f);
        sum_double += d;
        sum_float += f;
    }
    // The mean of 10000 uniform values lies within 0.5 +- 0.03 (more than ten standard deviations)
    CHECK(std::abs((sum_double / N_DRAWS) - 0.5) < 0.03);
    CHECK(std::abs((sum_float / N_DRAWS) - 0.5) < 0.03);

    Gem::Hap::GNormalDistributionT<double> normal(0., 1.);
    double sum_normal = 0.;
    for(int i = 0; i < N_DRAWS; ++i) {
        sum_normal += normal(engine);
    }
    CHECK(std::abs(sum_normal / N_DRAWS) < 0.1);
}

TEST_CASE(
    "bi_normal_distribution: reset() forgets cached values and restoreParams() restores",
    "[hap][standard]"
) {
    // reset() drops the cached second value of the embedded normal distribution, as reset() does for
    // the standard distributions, and keeps the current parameters; restoreParams() returns to those
    // of the construction, and the class is assignable. A standard engine is used here (not hap): a copy of it repeats its draws, so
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

TEST_CASE(
    "GHap Bernoulli distribution: probabilities 0 and 1 are certain and the parameters round-trip",
    "[hap][standard]"
) {
    // A draw is true when a uniform value in [0,1) lies below p: never for p = 0, always for p = 1.
    using Gem::Hap::GBernoulliDistributionT;
    using param_type = GBernoulliDistributionT::param_type;
    GRandomT<RandomSource::LOCAL> rng;
    GBernoulliDistributionT never(0.);
    GBernoulliDistributionT always(param_type(1.));
    for(int i = 0; i < 10'000; ++i) {
        REQUIRE_FALSE(never(rng));
        REQUIRE(always(rng));
    }

    GBernoulliDistributionT coin;
    CHECK(coin.p() == 0.5);
    coin.param(param_type(0.25));
    CHECK(coin.p() == 0.25);
    CHECK(coin.param() == param_type(0.25));
    coin.reset(); // holds nothing cached: the parameter stays
    CHECK(coin.p() == 0.25);
    // A parameter passed with the draw is used instead of the stored one
    CHECK(coin(rng, param_type(1.)));
    CHECK_FALSE(coin(rng, param_type(0.)));
}

// The parameters of a distribution, as the distributions of the standard library hold them: those
// given are those returned, by name and as a whole, and param() replaces all of them.
TEMPLATE_TEST_CASE(
    "GHap distributions return the parameters they were given",
    "[hap][standard]",
    float,
    double
) {
    SECTION("the normal distribution") {
        using distribution_type = GNormalDistributionT<TestType>;
        using param_type = distribution_type::param_type;
        distribution_type const standard;
        CHECK(standard.mean() == TestType(0));
        CHECK(standard.stddev() == TestType(1));
        distribution_type given(TestType(2), TestType(3));
        CHECK(given.mean() == TestType(2));
        CHECK(given.stddev() == TestType(3));
        CHECK(given.param() == param_type(TestType(2), TestType(3)));
        CHECK(distribution_type(given.param()).param() == given.param());
        given.param(param_type(TestType(4), TestType(5)));
        CHECK(given.mean() == TestType(4));
        CHECK(given.stddev() == TestType(5));
    }
    SECTION("the distribution of two adjacent normal distributions") {
        using distribution_type = GBiNormalDistributionT<TestType>;
        using param_type = distribution_type::param_type;
        distribution_type given(TestType(1), TestType(2), TestType(3), TestType(4));
        CHECK(given.mean() == TestType(1));
        CHECK(given.sigma1() == TestType(2));
        CHECK(given.sigma2() == TestType(3));
        CHECK(given.distance() == TestType(4));
        CHECK(given.param() == param_type(TestType(1), TestType(2), TestType(3), TestType(4)));
        CHECK(distribution_type(given.param()) == given);
        param_type const other(TestType(5), TestType(6), TestType(7), TestType(8));
        CHECK_FALSE(distribution_type(other) == given);
        given.param(other);
        CHECK(given.param() == other);
        CHECK(given.sigma1() == TestType(6));
        CHECK(given.sigma2() == TestType(7));
        CHECK(given.min() == std::numeric_limits<TestType>::lowest());
        CHECK(given.max() == std::numeric_limits<TestType>::max());
    }
}

// The name table of hap's enumeration has the spelling of each value (a file names it)
TEST_CASE("GHap RandomSource is named by its spelling", "[hap][standard][names]") {
    Gem::Common::Testing::checkEnumNamesAreSpellings<RandomSource>();
}

// The helpers and the case below use proxies after they were moved from on purpose: a moved-from
// proxy must stay usable.
// NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
namespace {
/**
 * @brief The next n raw words of a proxy.
 * @param rng The proxy @param n How many words
 * @return The words
 */
std::vector<std::uint64_t> wordsOf(GRandomBase &rng, std::size_t n) {
    std::vector<std::uint64_t> words(n);
    for(auto &w : words) {
        w = rng();
    }
    return words;
}

/**
 * @brief Checks that two proxies draw their own streams: both deliver words, and the words differ.
 *
 * QUEUE and LOCAL never hand a word out twice, so none of the words of one appears in the other;
 * STAGED and QUARANTINE may (a chunk can reach two proxies), so for them the two sequences must
 * merely not be the same.
 *
 * @tparam proxy_type The proxy type @param a One proxy @param b The other
 */
template <typename proxy_type>
void requireOwnStreams(proxy_type &a, proxy_type &b) {
    auto const wa = wordsOf(a, 100);
    auto const wb = wordsOf(b, 100);
    CHECK(wa != wb);
    if constexpr(
        std::is_same_v<proxy_type, GRandomT<RandomSource::QUEUE>> ||
        std::is_same_v<proxy_type, GRandomT<RandomSource::LOCAL>>
    ) {
        std::vector<std::uint64_t> both(wa);
        both.insert(both.end(), wb.begin(), wb.end());
        bool const distinct = Gem::Hap::Testing::allDistinct(std::move(both));
        CHECK(distinct);
    }
}
} // namespace

TEMPLATE_TEST_CASE(
    "GHap a copied or moved proxy and its source draw their own streams",
    "[hap][standard]",
    GRandomT<RandomSource::QUEUE>,
    GRandomT<RandomSource::LOCAL>,
    GRandomT<RandomSource::STAGED>,
    GRandomT<RandomSource::QUARANTINE>
) {
    // Copying or moving never makes two proxies share a stream (they would serve the same numbers
    // twice), and the object moved from keeps drawing. A QUEUE proxy hands its package to the object
    // it is moved into and takes a fresh one; the other sources give the new object fresh numbers.
    TestType a;
    std::ignore = a();
    SECTION("copy construction") {
        TestType b(a);
        requireOwnStreams(a, b);
    }
    SECTION("move construction") {
        TestType b(std::move(a));
        requireOwnStreams(a, b);
    }
    SECTION("copy assignment") {
        TestType b;
        b = a;
        requireOwnStreams(a, b);
    }
    SECTION("move assignment") {
        TestType b;
        b = std::move(a);
        requireOwnStreams(a, b);
    }
}
// NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)

TEST_CASE("GHap a moved lease returns its proxy to the pool once", "[hap][standard]") {
    // A lease moved into another hands the proxy on; the one moved from returns nothing, so the pool
    // gets exactly one proxy back: the next lease receives it, the one after that a new proxy.
    Gem::Hap::GRandomProxyPool pool;
    GRandomBase const *leased = nullptr;
    {
        auto lease = pool.acquire();
        leased = &*lease;
        auto const moved = std::move(lease);
        REQUIRE(moved.operator->() == leased);
        std::ignore = moved->operator()(); // draws through the lease
    }
    auto const first = pool.acquire();
    auto const second = pool.acquire();
    CHECK(&*first == leased);
    REQUIRE(second.operator->() != nullptr);
    CHECK(&*second != leased);
}

TEST_CASE("GHap the factory and its containers report sizes and positions", "[hap][standard]") {
    CHECK(std::string_view(Gem::Hap::cpuEngineName()) == "xoshiro256++");
    CHECK(GRandomFactory::currentArraySize() == DEFAULT_ARRAY_SIZE);
    CHECK(GRandomFactory::bufferSize() == DEFAULT_FACTORY_BUFFER_SIZE);
    CHECK(GRandomContainer::size() == DEFAULT_ARRAY_SIZE);
    CHECK(GRandomT<RandomSource::QUEUE>::threadId() == std::this_thread::get_id());

    // A container comes full; its position advances by one per word served
    auto const factory = randomFactory();
    std::unique_ptr<GRandomContainer> p;
    for(int i = 0; i < 100 && not p; ++i) {
        p = factory->getNewRandomContainer();
    }
    REQUIRE(p);
    CHECK(p->currentPosition() == 0);
    for(int i = 0; i < 7; ++i) {
        std::ignore = p->next();
    }
    CHECK(p->currentPosition() == 7);
    CHECK_FALSE(p->empty());
    factory->returnUsedPackage(std::move(p));
}
