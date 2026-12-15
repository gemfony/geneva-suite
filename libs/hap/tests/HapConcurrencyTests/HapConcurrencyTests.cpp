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
 * Many proxies of hap draw at once, each on a thread of its own. Built normally, the cases check
 * what a defect of the shared machinery (the factory's producer threads and bounded buffers)
 * changes in the numbers a thread gets: a word served twice, a stuck or zeroed buffer, a
 * distribution off its parameters. Built with -fsanitize=thread or -fsanitize=address, the same
 * runs are the race and memory check of that machinery. A red means that some thread got numbers a
 * sound source does not deliver; the message names the check.
 */

#include <atomic>
#include <cmath>
#include <cstdint>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "GHapTestStatistics.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Hap;
using namespace Gem::Hap::Testing;

namespace {
constexpr unsigned K_THREADS = 16;
constexpr std::uint64_t K_RAW_PER = 500'000;
/// How many leading words of a thread must all differ (they come from one chunk or package)
constexpr std::size_t K_DISTINCT_PREFIX = 1'000;
/// The band around 0.5 for the fraction of set bits of K_RAW_PER words (over 20 standard errors)
constexpr double K_BIT_BAND = 0.002;

/**
 * Runs K_THREADS threads, each with a proxy of its own that draws K_RAW_PER raw words, and returns
 * the words of each thread.
 *
 * @tparam proxy_type The proxy each thread draws from
 * @return The words, one vector per thread
 */
template <typename proxy_type>
std::vector<std::vector<std::uint64_t>> drawRawWordsInThreads() {
    std::vector<std::vector<std::uint64_t>> words(K_THREADS);
    std::vector<std::thread> threads;
    threads.reserve(K_THREADS);
    for(unsigned t = 0; t < K_THREADS; ++t) {
        threads.emplace_back([&words, t] {
            proxy_type rng;
            auto &mine = words[t];
            mine.reserve(K_RAW_PER);
            for(std::uint64_t i = 0; i < K_RAW_PER; ++i) {
                mine.push_back(rng());
            }
        });
    }
    for(auto &th : threads) {
        th.join();
    }
    return words;
}

/**
 * Checks the words of each thread: the first K_DISTINCT_PREFIX all differ, and half of all their
 * bits are set.
 *
 * @param words The words, one vector per thread
 */
void requireSoundWordsPerThread(std::vector<std::vector<std::uint64_t>> const &words) {
    for(std::size_t t = 0; t < words.size(); ++t) {
        INFO("thread " << t);
        REQUIRE(allDistinct({words[t].begin(), words[t].begin() + K_DISTINCT_PREFIX}));
        REQUIRE(std::abs(bitFraction(words[t]) - 0.5) < K_BIT_BAND);
    }
}
} // namespace

TEST_CASE("Hap concurrency: 16 QUEUE proxies never get the same word", "[hap][concurrency]") {
    // QUEUE hands every package to one proxy only, so among the 8 million words of all threads
    // none repeats: a package served twice, or a stuck one, does.
    auto const words = drawRawWordsInThreads<GRandomT<RandomSource::QUEUE>>();
    requireSoundWordsPerThread(words);
    std::vector<std::uint64_t> all;
    all.reserve(K_THREADS * K_RAW_PER);
    for(auto const &w : words) {
        all.insert(all.end(), w.begin(), w.end());
    }
    bool const distinct = allDistinct(std::move(all));
    REQUIRE(distinct);
}

TEST_CASE(
    "Hap concurrency: 16 proxies draw distributions with their parameters",
    "[hap][concurrency]"
) {
    // Each thread draws from the uniform, the normal and the bi-normal distribution through its own
    // proxy of the default source; the mean and spread of each thread's draws must be those of the
    // parameters. The bands are 9 to 15 standard errors wide.
    constexpr std::size_t N = 200'000;
    std::atomic<unsigned> n_off{0};
    std::vector<std::thread> threads;
    threads.reserve(K_THREADS);
    for(unsigned t = 0; t < K_THREADS; ++t) {
        threads.emplace_back([&n_off] {
            GRandom rng;
            std::uniform_real_distribution<double> u(0., 1.);
            GNormalDistributionT<double> n(0., 1.);
            // Peaks at -0.5 (sigma 2) and 2.5 (sigma 1): mean 1, standard deviation sqrt(4.75)
            GBiNormalDistributionT<double> bn(1., 2., 1., 3.);
            std::vector<double> a(N);
            std::vector<double> b(N);
            std::vector<double> c(N);
            for(std::size_t i = 0; i < N; ++i) {
                a[i] = u(rng);
                b[i] = n(rng);
                c[i] = bn(rng);
            }
            auto const [a_mean, a_sd] = Gem::Common::standardDeviation(a);
            auto const [b_mean, b_sd] = Gem::Common::standardDeviation(b);
            auto const [c_mean, c_sd] = Gem::Common::standardDeviation(c);
            bool const sound = std::abs(a_mean - 0.5) < 0.01 && std::abs(b_mean) < 0.02 &&
                               std::abs(b_sd - 1.) < 0.05 && std::abs(c_mean - 1.) < 0.05 &&
                               std::abs(c_sd - std::sqrt(4.75)) < 0.1;
            if(not sound) {
                n_off.fetch_add(1);
            }
        });
    }
    for(auto &th : threads) {
        th.join();
    }
    REQUIRE(n_off.load() == 0);
}
