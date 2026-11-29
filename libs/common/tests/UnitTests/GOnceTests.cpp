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

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <latch>
#include <thread>
#include <type_traits>
#include <vector>

#include "common/concurrency/GOnce.hpp"

using Gem::Common::Concurrency::GOnce;

/******************************************************************************/
TEST_CASE("GOnce: first() is true for the first call only", "[common][once]") {
    static_assert(not std::is_copy_constructible_v<GOnce>);
    static_assert(not std::is_move_constructible_v<GOnce>);

    GOnce once;
    CHECK(once.first());
    CHECK_FALSE(once.first());
    CHECK_FALSE(once.first());

    GOnce other; // each object has a first call of its own
    CHECK(other.first());
    CHECK_FALSE(once.first());
}

/******************************************************************************/
TEST_CASE("GOnce: of many threads that ask at once exactly one is the first", "[common][once]") {
    constexpr std::size_t N_THREADS = 16;
    constexpr std::size_t N_CALLS = 1000; // per thread
    constexpr std::size_t N_ROUNDS = 20;  // a fresh GOnce each round

    for(std::size_t round = 0; round < N_ROUNDS; ++round) {
        GOnce once;
        std::atomic<std::size_t> n_first{0};
        std::latch start(N_THREADS);
        std::vector<std::thread> threads;
        threads.reserve(N_THREADS);
        for(std::size_t t = 0; t < N_THREADS; ++t) {
            threads.emplace_back([&] {
                start.arrive_and_wait(); // all threads ask at the same time
                for(std::size_t i = 0; i < N_CALLS; ++i) {
                    if(once.first()) {
                        n_first.fetch_add(1);
                    }
                }
            });
        }
        for(auto &t : threads) {
            t.join();
        }
        CHECK(n_first.load() == 1);
    }
}
