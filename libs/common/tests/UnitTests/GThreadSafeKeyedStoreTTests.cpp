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
 * @brief The tests of GThreadSafeKeyedStoreT, the thread-safe map of the collection (courtier holds
 * the items in flight in it). The cases pin set, get, remove, take and drain, waitUntilEmpty() and
 * the wake-up of a waiter, and, under concurrency, that every entry is handed out exactly once and
 * keeps its value. A red means an item is lost or returned to the work queue twice, or a shutdown
 * waits its whole limit.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <latch>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/concurrency/GThreadSafeKeyedStoreT.hpp"

using namespace Gem::Common::Concurrency;

namespace {
using Store = GThreadSafeKeyedStoreT<std::string, int>;

using namespace std::chrono_literals;
constexpr auto WAIT_LIMIT = 10s; // what a wait may take at most
constexpr auto WAKE_BOUND = 3s;  // what it takes when it is woken: about 50 ms
} // namespace

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE(
    "GThreadSafeKeyedStoreT: non-copyable and default-constructible",
    "[common][keyed-store]"
) {
    static_assert(std::is_default_constructible_v<Store>);
    static_assert(not std::is_copy_constructible_v<Store>);
    static_assert(not std::is_copy_assignable_v<Store>);
    static_assert(KeyedStore<Store, std::string, int>);
}

// ---------------------------------------------------------------------------
// get / set

TEST_CASE(
    "GThreadSafeKeyedStoreT: set/get round-trip (out-param and optional)",
    "[common][keyed-store]"
) {
    Store s;
    CHECK(s.empty());
    s.set("a", 1);
    s.set("b", 2);
    CHECK_FALSE(s.empty());
    CHECK(s.size() == 2);
    CHECK(s.contains("a"));
    CHECK_FALSE(s.contains("c"));

    int v = -1;
    REQUIRE(s.get("a", v));
    CHECK(v == 1);

    auto ov = s.get("b");
    REQUIRE(ov.has_value());
    CHECK(ov.value() == 2);
}

TEST_CASE(
    "GThreadSafeKeyedStoreT: a miss leaves the out-param untouched and yields nullopt",
    "[common][keyed-store]"
) {
    Store s;
    s.set("known", 9);
    int v = 1234;
    CHECK_FALSE(s.get("unknown", v));
    CHECK(v == 1234); // untouched on miss
    CHECK_FALSE(s.get("unknown").has_value());
}

TEST_CASE(
    "GThreadSafeKeyedStoreT: set overwrites; setOnce refuses to overwrite",
    "[common][keyed-store]"
) {
    Store s;
    CHECK(s.setOnce("k", 10));
    CHECK(s.get("k").value() == 10);
    CHECK_FALSE(s.setOnce("k", 99)); // already present -> no-op
    CHECK(s.get("k").value() == 10);
    s.set("k", 99); // plain set overwrites
    CHECK(s.get("k").value() == 99);
}

TEST_CASE(
    "GThreadSafeKeyedStoreT: remove drops only present keys and reports correctly",
    "[common][keyed-store]"
) {
    Store s;
    s.set("a", 1);
    s.set("b", 2);
    CHECK(s.remove("a"));
    CHECK_FALSE(s.contains("a"));
    CHECK(s.size() == 1);
    CHECK_FALSE(s.remove("a")); // already gone
    CHECK_FALSE(s.remove("never"));
    CHECK(s.size() == 1);
}

// ---------------------------------------------------------------------------
// snapshots are in key order

TEST_CASE("GThreadSafeKeyedStoreT: keys() and values() are in key order", "[common][keyed-store]") {
    Store s;
    s.set("zeta", 3);
    s.set("alpha", 1);
    s.set("mu", 2);

    const auto keys = s.keys();
    REQUIRE(keys.size() == 3);
    CHECK(keys[0] == "alpha");
    CHECK(keys[1] == "mu");
    CHECK(keys[2] == "zeta");

    const auto vals = s.values();
    REQUIRE(vals.size() == 3);
    CHECK(vals[0] == 1); // alpha
    CHECK(vals[1] == 2); // mu
    CHECK(vals[2] == 3); // zeta
}

TEST_CASE("GThreadSafeKeyedStoreT: clear empties the store", "[common][keyed-store]") {
    Store s;
    s.set("a", 1);
    s.set("b", 2);
    s.clear();
    CHECK(s.empty());
    CHECK(s.empty());
    CHECK(s.keys().empty());
    CHECK(s.values().empty());
}

// ---------------------------------------------------------------------------
// waitUntilEmpty: at once when empty, on the last remove() (not on an earlier one), on clear(), and
// false at its limit. The waits that must end early have a long limit and a much shorter bound on
// the time they took, so a remove() or clear() that does not notify is seen as a bound exceeded.

TEST_CASE(
    "GThreadSafeKeyedStoreT: waitUntilEmpty returns at once when the store is empty",
    "[common][keyed-store][concurrency]"
) {
    using namespace std::chrono_literals;
    Store const s;
    const auto begin = std::chrono::steady_clock::now();
    CHECK(s.waitUntilEmpty(0ms));
    CHECK(s.waitUntilEmpty(10s));
    CHECK(std::chrono::steady_clock::now() - begin < 1s);
}

TEST_CASE(
    "GThreadSafeKeyedStoreT: waitUntilEmpty is false at its limit while an entry stays",
    "[common][keyed-store][concurrency]"
) {
    using namespace std::chrono_literals;
    Store s;
    s.set("a", 1);
    const auto begin = std::chrono::steady_clock::now();
    CHECK_FALSE(s.waitUntilEmpty(50ms));
    CHECK(std::chrono::steady_clock::now() - begin >= 50ms);
    CHECK(s.size() == 1);
}

TEST_CASE(
    "GThreadSafeKeyedStoreT: waitUntilEmpty returns on the last remove and on clear",
    "[common][keyed-store][concurrency]"
) {
    using namespace std::chrono_literals;
    constexpr auto LIMIT = 10s; // what the waits may take at most
    constexpr auto BOUND = 3s;  // what they take with a notification: about 40 ms

    // Shared with the removing threads, which may still hold the store's mutex when the waiter
    // returns (the lifetime rule of waitUntilEmpty()).
    auto const s = std::make_shared<Store>();

    SECTION("the last of two removals ends the wait; the first does not") {
        s->set("a", 1);
        s->set("b", 2);
        std::jthread const remover([s] {
            std::this_thread::sleep_for(20ms);
            s->remove("a");
            std::this_thread::sleep_for(20ms);
            s->remove("b");
        });
        const auto begin = std::chrono::steady_clock::now();
        CHECK(s->waitUntilEmpty(LIMIT));
        CHECK(std::chrono::steady_clock::now() - begin < BOUND);
        CHECK(s->empty()); // not woken (or not returning) after the first removal
    }

    SECTION("clear() ends the wait") {
        s->set("c", 3);
        std::jthread const clearer([s] {
            std::this_thread::sleep_for(20ms);
            s->clear();
        });
        const auto begin = std::chrono::steady_clock::now();
        CHECK(s->waitUntilEmpty(LIMIT));
        CHECK(std::chrono::steady_clock::now() - begin < BOUND);
    }
}

// ---------------------------------------------------------------------------
// Concurrency: many writers + many readers stay consistent.

// NOLINTNEXTLINE(readability-function-size) -- one coherent concurrency stress-test kernel (spawns writer/reader threads sharing atomics + the store under test, joins, then asserts); splitting would only scatter the tightly-coupled thread lambdas
TEST_CASE(
    "GThreadSafeKeyedStoreT: concurrent set/get/snapshot remains consistent",
    "[common][keyed-store][concurrency]"
) {
    Store s;
    constexpr int K_WRITERS = 4;
    constexpr int K_PER_WRITER = 256;
    constexpr int K_READERS = 4;
    constexpr int K_READ_PASSES = 64;
    constexpr int K_MAX_VALUE = K_WRITERS * 1000 + K_PER_WRITER;

    std::latch go{1};
    std::atomic<int> out_of_range{0};
    std::vector<std::thread> ts;

    ts.reserve(K_WRITERS);
    for(int w = 0; w < K_WRITERS; ++w) {
        ts.emplace_back([w, &s, &go] {
            go.wait();
            for(int i = 0; i < K_PER_WRITER; ++i) {
                s.set("w" + std::to_string(w) + "_k" + std::to_string(i), w * 1000 + i);
            }
        });
    }
    for(int r = 0; r < K_READERS; ++r) {
        ts.emplace_back([&s, &go, &out_of_range] {
            go.wait();
            for(int i = 0; i < K_READ_PASSES; ++i) {
                for(int const v : s.values()) {
                    if(v < 0 || v >= K_MAX_VALUE) {
                        ++out_of_range;
                    }
                }
            }
        });
    }

    go.count_down();
    for(auto &t : ts) {
        t.join();
    }

    CHECK(out_of_range.load() == 0);
    CHECK(s.size() == static_cast<std::size_t>(K_WRITERS * K_PER_WRITER));
    // Every key holds the value written to it: a lost or swapped entry also holds an in-range value
    int wrong_values = 0;
    for(int w = 0; w < K_WRITERS; ++w) {
        for(int i = 0; i < K_PER_WRITER; ++i) {
            if(s.get("w" + std::to_string(w) + "_k" + std::to_string(i)) != w * 1000 + i) {
                ++wrong_values;
            }
        }
    }
    CHECK(wrong_values == 0);
}

/******************************************************************************/
TEST_CASE(
    "GThreadSafeKeyedStoreT: take hands one value over and wakes a waiter on the last",
    "[common][keyed-store]"
) {
    Store s;
    s.set("a", 1);
    s.set("b", 2);
    CHECK(s.take("a") == std::optional<int>{1});
    CHECK_FALSE(s.take("a").has_value());
    CHECK(s.size() == 1);
    // The wait returns the emptiness at its limit, so only its duration shows that take() woke it.
    // Guards against a server that waits for its items in flight sleeping its whole limit.
    std::jthread const taker([&s] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        static_cast<void>(s.take("b"));
    });
    auto const begin = std::chrono::steady_clock::now();
    CHECK(s.waitUntilEmpty(WAIT_LIMIT));
    CHECK(std::chrono::steady_clock::now() - begin < WAKE_BOUND);
}

TEST_CASE("GThreadSafeKeyedStoreT: drain wakes a waiter", "[common][keyed-store]") {
    Store s;
    s.set("a", 1);
    s.set("b", 2);
    std::jthread const drainer([&s] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        static_cast<void>(s.drain());
    });
    auto const begin = std::chrono::steady_clock::now();
    CHECK(s.waitUntilEmpty(WAIT_LIMIT));
    CHECK(std::chrono::steady_clock::now() - begin < WAKE_BOUND);
}

/******************************************************************************/
// One thread hands ids back one by one while another reclaims everything in flight, as a consumer
// does with the items it has given out when it shuts down. Every id must leave the store exactly
// once: an id handed out twice would return one item to the work queue twice.
TEST_CASE(
    "GThreadSafeKeyedStoreT: concurrent take and drain hand every entry out exactly once",
    "[common][keyed-store][concurrency]"
) {
    constexpr int K_IDS = 4096;
    GThreadSafeKeyedStoreT<int, int> s;
    for(int id = 0; id < K_IDS; ++id) {
        s.set(id, id);
    }

    std::latch go{2};
    std::vector<int> taken;
    std::vector<int> drained;
    {
        std::jthread const taker([&] {
            go.arrive_and_wait();
            for(int id = 0; id < K_IDS; ++id) {
                if(auto const v = s.take(id)) {
                    taken.push_back(*v);
                }
            }
        });
        std::jthread const drainer([&] {
            go.arrive_and_wait();
            while(not s.empty()) {
                for(auto const &[id, v] : s.drain()) {
                    drained.push_back(v);
                }
            }
        });
    }

    std::vector<int> all = taken;
    all.insert(all.end(), drained.begin(), drained.end());
    std::ranges::sort(all);
    std::vector<int> expected(K_IDS);
    std::ranges::iota(expected, 0);
    CHECK(all == expected);
    CHECK(s.empty());
}

/******************************************************************************/
TEST_CASE(
    "GThreadSafeKeyedStoreT: drain hands every entry over in key order and empties the store",
    "[common][keyed-store]"
) {
    Store s;
    s.set("b", 2);
    s.set("a", 1);
    const auto drained = s.drain();
    REQUIRE(drained.size() == 2);
    CHECK(drained[0] == std::pair<std::string, int>{"a", 1});
    CHECK(drained[1] == std::pair<std::string, int>{"b", 2});
    CHECK(s.empty());
    CHECK(s.waitUntilEmpty(std::chrono::milliseconds(0)));
    CHECK(s.drain().empty());
}

/******************************************************************************/
namespace {
/** @brief A mapped value without a default constructor. */
struct NoDefault {
    explicit NoDefault(int v)
      : value(v) { /* nothing */
    }
    int value;
};
} // namespace

TEST_CASE(
    "GThreadSafeKeyedStoreT: set and setOnce take a mapped type without a default constructor",
    "[common][keyed-store]"
) {
    GThreadSafeKeyedStoreT<std::string, NoDefault> s;
    s.set("a", NoDefault{1});
    s.set("a", NoDefault{2}); // overwrites
    CHECK(s.setOnce("b", NoDefault{3}));
    CHECK_FALSE(s.setOnce("b", NoDefault{4})); // left unchanged
    CHECK(s.get("a").value().value == 2);
    CHECK(s.get("b").value().value == 3);
}

TEST_CASE(
    "GThreadSafeKeyedStoreT: waitUntilEmpty waits with the longest limit",
    "[common][keyed-store][concurrency]"
) {
    using namespace std::chrono_literals;
    Store s;
    s.set("a", 1);
    std::jthread const remover([&s] {
        std::this_thread::sleep_for(50ms);
        s.clear();
    });
    CHECK(s.waitUntilEmpty(std::chrono::hours::max()));
}
