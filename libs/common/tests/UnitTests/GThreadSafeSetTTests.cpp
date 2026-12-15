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

/**
 * @file
 * @brief The tests of GThreadSafeSetT, a thread-safe set of ids: insert, erase, drain, and that
 * concurrent erasing and draining hand every id out exactly once.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <latch>
#include <numeric>
#include <thread>
#include <type_traits>
#include <vector>

#include "common/concurrency/GThreadSafeSetT.hpp"

using namespace Gem::Common::Concurrency;

namespace {
using Set = GThreadSafeSetT<std::uint64_t>;
} // namespace

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE("GThreadSafeSetT: non-copyable", "[common][ts-set]") {
    static_assert(not std::is_copy_constructible_v<Set>);
    static_assert(not std::is_copy_assignable_v<Set>);
}

// ---------------------------------------------------------------------------
// Membership

TEST_CASE("GThreadSafeSetT: insert/erase/contains report set semantics", "[common][ts-set]") {
    Set s;
    CHECK(s.empty());
    CHECK(s.insert(7));
    CHECK_FALSE(s.insert(7)); // already present -> no-op, reports false
    CHECK(s.size() == 1);
    CHECK(s.contains(7));
    CHECK_FALSE(s.contains(8));

    CHECK(s.erase(7));
    CHECK_FALSE(s.erase(7)); // already gone
    CHECK(s.empty());
}

// ---------------------------------------------------------------------------
// drain

TEST_CASE(
    "GThreadSafeSetT: drain returns every element (ascending) and empties the set",
    "[common][ts-set]"
) {
    Set s;
    s.insert(30);
    s.insert(10);
    s.insert(20);

    const auto out = s.drain();
    REQUIRE(out.size() == 3);
    CHECK(out[0] == 10);
    CHECK(out[1] == 20);
    CHECK(out[2] == 30);
    CHECK(s.empty());

    CHECK(s.drain().empty()); // draining an empty set is fine
}

TEST_CASE("GThreadSafeSetT: clear empties the set", "[common][ts-set]") {
    Set s;
    s.insert(1);
    s.insert(2);
    s.clear();
    CHECK(s.empty());
}

// ---------------------------------------------------------------------------
// Concurrency: one thread hands ids out, one returns them, and another reclaims everything in
// flight. Every id is either erased (returned normally) or drained (reclaimed) exactly once:
// nothing is lost or double-counted.

TEST_CASE(
    "GThreadSafeSetT: concurrent insert/erase/drain conserves every id",
    "[common][ts-set][concurrency]"
) {
    Set s;
    constexpr std::uint64_t K_IDS = 100000;

    // Each thread records the ids it removed; the main thread checks them after the joins.
    std::vector<std::uint64_t> erased;
    std::vector<std::uint64_t> drained;
    std::atomic<bool> inserting{true};
    std::latch go{1};

    // Inserter: hand out ids 0..K_IDS-1.
    std::thread inserter([&s, &inserting, &go] {
        go.wait();
        for(std::uint64_t id = 0; id < K_IDS; ++id) {
            s.insert(id);
        }
        inserting.store(false, std::memory_order_release);
    });
    // Eraser: returns some of them normally (records only ids it actually removed).
    std::thread eraser([&s, &erased, &go] {
        go.wait();
        for(std::uint64_t id = 0; id < K_IDS; id += 2) { // try to erase the evens
            if(s.erase(id)) {
                erased.push_back(id);
            }
        }
    });
    // Drainer: periodically reclaims whatever is currently in flight.
    std::thread drainer([&s, &drained, &inserting, &go] {
        go.wait();
        while(inserting.load(std::memory_order_acquire)) {
            for(auto const id : s.drain()) {
                drained.push_back(id);
            }
            std::this_thread::yield();
        }
    });

    go.count_down();
    inserter.join();
    eraser.join();
    drainer.join();

    // Mop up anything inserted after the drainer's last pass.
    for(auto const id : s.drain()) {
        drained.push_back(id);
    }

    // Every id inserted left exactly once: either erased normally or drained for reclaim. A count
    // would let one id drained twice hide another that was lost.
    std::vector<std::uint64_t> all = erased;
    all.insert(all.end(), drained.begin(), drained.end());
    std::ranges::sort(all);
    std::vector<std::uint64_t> expected(K_IDS);
    std::ranges::iota(expected, std::uint64_t{0});
    CHECK(all == expected);
    CHECK(s.empty());
}
