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

// Standard headers go here
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/concurrency/GBlockingMPMCQueueT.hpp"

#include "GQueueTestPayloads.hpp"

using Gem::Common::DEFAULT_BUFFER_SIZE;
using Gem::Common::Concurrency::GBlockingMPMCQueueT;
using Gem::Common::Tests::GTracked;
using Gem::Common::Tests::MoveOnly;
using namespace std::chrono_literals;

/******************************************************************************/

// GBlockingMPMCQueueT requires its element type to be move-constructible (static_assert):
// pop() moves elements out (into std::optional), so a "copyable but move-deleted" type is
// not supported and not tested.

/******************************************************************************/
// Compile-time observers

TEST_CASE("GBlockingMPMCQueueT compile-time observers", "[GBlockingMPMCQueueT]") {
    SECTION("bounded") {
        using Q = GBlockingMPMCQueueT<int, 8>;
        STATIC_REQUIRE(Q::capacity() == 8);
        STATIC_REQUIRE(Q::bounded());
    }
    SECTION("unbounded") {
        using Q = GBlockingMPMCQueueT<int, 0>;
        STATIC_REQUIRE(Q::capacity() == 0);
        STATIC_REQUIRE_FALSE(Q::bounded());
    }
}

/******************************************************************************/
// Basic push/pop and FIFO ordering

TEST_CASE("GBlockingMPMCQueueT basic try_push/try_pop and FIFO order", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 8> q;

    REQUIRE(q.empty());
    REQUIRE(q.empty());
    REQUIRE_FALSE(q.try_pop().has_value());

    REQUIRE(q.try_push(10));
    REQUIRE(q.try_push(20));
    REQUIRE(q.try_push(30));
    REQUIRE(q.size() == 3);
    REQUIRE_FALSE(q.empty());

    // FIFO: items come out in the order they went in
    auto a = q.try_pop();
    auto b = q.try_pop();
    auto c = q.try_pop();
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(c.has_value());
    REQUIRE(a.value() == 10);
    REQUIRE(b.value() == 20);
    REQUIRE(c.value() == 30);
    REQUIRE(q.empty());
    REQUIRE_FALSE(q.try_pop().has_value());
}

/******************************************************************************/
// Bounded fullness behaviour

TEST_CASE("GBlockingMPMCQueueT bounded fullness", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 3> q;
    REQUIRE(q.remaining_space() == 3);

    REQUIRE(q.try_push(1));
    REQUIRE(q.try_push(2));
    REQUIRE(q.try_push(3));
    REQUIRE(q.size() == 3);
    REQUIRE(q.remaining_space() == 0);

    // Full: try_push must fail without blocking
    REQUIRE_FALSE(q.try_push(4));
    REQUIRE(q.size() == 3);

    // Make room and push again
    REQUIRE(q.try_pop().has_value());
    REQUIRE(q.remaining_space() == 1);
    REQUIRE(q.try_push(4));
    REQUIRE(q.remaining_space() == 0);
}

/******************************************************************************/
// Unbounded behaviour (the remaining_space underflow fix)

TEST_CASE("GBlockingMPMCQueueT unbounded behaviour", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 0> q;

    // An unbounded queue reports SIZE_MAX, not an underflowed difference.
    REQUIRE(q.remaining_space() == (std::numeric_limits<std::size_t>::max)());

    for(int i = 0; i < 1000; ++i) {
        REQUIRE(q.try_push(i)); // never full
    }
    REQUIRE(q.size() == 1000);
    REQUIRE(q.remaining_space() == (std::numeric_limits<std::size_t>::max)());

    // push() never blocks on an unbounded queue
    REQUIRE(q.push(1234));
    REQUIRE(q.push_wait(5678, 1ms));
    REQUIRE(q.size() == 1002);
}

/******************************************************************************/
// Timeout semantics

TEST_CASE("GBlockingMPMCQueueT push_wait / pop_wait timeouts", "[GBlockingMPMCQueueT]") {
    SECTION("push_wait times out when full") {
        GBlockingMPMCQueueT<int, 1> q;
        REQUIRE(q.try_push(1));
        auto const t0 = std::chrono::steady_clock::now();
        REQUIRE_FALSE(q.push_wait(2, 30ms));
        REQUIRE(std::chrono::steady_clock::now() - t0 >= 25ms);
        REQUIRE(q.size() == 1);
    }
    SECTION("pop_wait times out when empty") {
        GBlockingMPMCQueueT<int, 4> q;
        auto const t0 = std::chrono::steady_clock::now();
        REQUIRE_FALSE(q.pop_wait(30ms).has_value());
        REQUIRE(std::chrono::steady_clock::now() - t0 >= 25ms);
    }
    SECTION("pop_wait returns an available item promptly") {
        GBlockingMPMCQueueT<int, 4> q;
        REQUIRE(q.try_push(42));
        auto r = q.pop_wait(1s);
        REQUIRE(r.has_value());
        REQUIRE(r.value() == 42);
    }
}

/******************************************************************************/
// Blocking pop wakes when an item is pushed

TEST_CASE("GBlockingMPMCQueueT blocking pop wakes on push", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 4> q;
    std::optional<int> popped;

    std::thread consumer([&] { popped = q.pop(); });
    std::this_thread::sleep_for(30ms); // let the consumer block
    REQUIRE(q.push(99));
    consumer.join();

    REQUIRE(popped.has_value());
    REQUIRE(popped.value() == 99);
}

/******************************************************************************/
// Blocking push wakes when space appears

TEST_CASE("GBlockingMPMCQueueT blocking push wakes on pop", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 1> q;
    REQUIRE(q.try_push(1)); // queue now full

    std::atomic<bool> pushed{false};
    std::thread producer([&] {
        (void)q.push(2); // blocks until the main thread pops
        pushed.store(true);
    });

    std::this_thread::sleep_for(30ms);
    REQUIRE_FALSE(pushed.load()); // still blocked

    auto first = q.try_pop();
    REQUIRE(first.has_value());
    REQUIRE(first.value() == 1);

    producer.join();
    REQUIRE(pushed.load());

    auto second = q.try_pop();
    REQUIRE(second.has_value());
    REQUIRE(second.value() == 2);
}

/******************************************************************************/
// close(): shutdown semantics

TEST_CASE(
    "GBlockingMPMCQueueT close rejects pushes and drains then ends",
    "[GBlockingMPMCQueueT]"
) {
    GBlockingMPMCQueueT<int, 8> q;
    REQUIRE(q.try_push(1));
    REQUIRE(q.try_push(2));
    REQUIRE_FALSE(q.is_closed());

    q.close();
    REQUIRE(q.is_closed());

    // No new items accepted
    REQUIRE_FALSE(q.try_push(3));
    REQUIRE_FALSE(q.push(3));
    REQUIRE_FALSE(q.push_wait(3, 1ms));

    // Remaining items still drain in FIFO order, then end-of-stream
    auto a = q.pop();
    auto b = q.pop();
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(a.value() == 1);
    REQUIRE(b.value() == 2);
    REQUIRE_FALSE(q.pop().has_value()); // closed + empty -> nullopt
    REQUIRE_FALSE(q.pop_wait(1ms).has_value());
    REQUIRE_FALSE(q.try_pop().has_value());
}

TEST_CASE("GBlockingMPMCQueueT close wakes a blocked consumer", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 4> q;
    std::atomic<bool> returned_empty{false};

    std::thread consumer([&] {
        auto const r = q.pop(); // blocks on the empty queue
        returned_empty.store(not r.has_value());
    });

    std::this_thread::sleep_for(30ms);
    q.close(); // must wake the consumer
    consumer.join();
    REQUIRE(returned_empty.load());
}

TEST_CASE("GBlockingMPMCQueueT close wakes a blocked producer", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 1> q;
    REQUIRE(q.try_push(1)); // full
    std::atomic<bool> push_failed{false};

    std::thread producer([&] {
        bool const ok = q.push(2); // blocks (full); must wake on close and return false
        push_failed.store(not ok);
    });

    std::this_thread::sleep_for(30ms);
    q.close();
    producer.join();
    REQUIRE(push_failed.load());
}

TEST_CASE("GBlockingMPMCQueueT close is idempotent", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<int, 4> q;
    q.close();
    q.close(); // must not throw or deadlock
    REQUIRE(q.is_closed());
}

/******************************************************************************/
// Move-only payloads (e.g. std::unique_ptr) round-trip

TEST_CASE("GBlockingMPMCQueueT supports move-only items", "[GBlockingMPMCQueueT]") {
    SECTION("custom move-only struct") {
        GBlockingMPMCQueueT<MoveOnly, 4> q;
        REQUIRE(q.try_push(MoveOnly{7}));
        auto r = q.try_pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value().v == 7);
    }
    SECTION("std::unique_ptr") {
        GBlockingMPMCQueueT<std::unique_ptr<int>, 4> q;
        REQUIRE(q.push(std::make_unique<int>(123)));
        auto r = q.pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value() != nullptr);
        REQUIRE(*r.value() == 123);
    }
}

/******************************************************************************/
// Copyable payloads (e.g. std::shared_ptr): copy vs. move

TEST_CASE("GBlockingMPMCQueueT supports copyable items (copy and move)", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<std::shared_ptr<int>, 4> q;
    auto const sp = std::make_shared<int>(5);

    // lvalue -> copy: the shared_ptr's use_count rises
    REQUIRE(q.try_push(sp));
    REQUIRE(sp.use_count() == 2);

    // rvalue -> move: no extra reference retained on the source
    auto sp2 = std::make_shared<int>(6);
    REQUIRE(q.try_push(std::move(sp2)));
    REQUIRE(sp2 == nullptr);

    auto a = q.try_pop();
    auto b = q.try_pop();
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(*a.value() == 5);
    REQUIRE(*b.value() == 6);
}

/******************************************************************************/
// Multi-producer / multi-consumer conservation (correctness under concurrency).
// Kept modest here; the heavy load test lives in the benchmark.

TEST_CASE("GBlockingMPMCQueueT MPMC conservation", "[GBlockingMPMCQueueT]") {
    constexpr int N_PRODUCERS = 4;
    constexpr int N_CONSUMERS = 4;
    constexpr int PER_PRODUCER = 20000;
    constexpr long long EXPECTED_COUNT = static_cast<long long>(N_PRODUCERS) * PER_PRODUCER;

    GBlockingMPMCQueueT<int, 256> q; // bounded -> exercises producer backpressure

    // Each producer pushes the values 0 .. PER_PRODUCER-1; sum is the closed form.
    const long long expected_sum = static_cast<long long>(N_PRODUCERS) *
                                   (static_cast<long long>(PER_PRODUCER) * (PER_PRODUCER - 1) / 2);

    std::atomic<long long> total_sum{0};
    std::atomic<long long> total_count{0};

    std::vector<std::thread> consumers;
    consumers.reserve(N_CONSUMERS);
    for(int c = 0; c < N_CONSUMERS; ++c) {
        consumers.emplace_back([&] {
            long long local_sum = 0;
            long long local_count = 0;
            while(auto item = q.pop()) { // ends when closed + drained
                local_sum += *item;
                ++local_count;
            }
            total_sum.fetch_add(local_sum);
            total_count.fetch_add(local_count);
        });
    }

    // NOTE: Catch2 assertion macros are NOT thread-safe, so worker threads must
    // never call REQUIRE/CHECK directly — they record results in atomics that the
    // main thread asserts on after the join.
    std::atomic<bool> all_pushes_ok{true};
    std::vector<std::thread> producers;
    producers.reserve(N_PRODUCERS);
    for(int p = 0; p < N_PRODUCERS; ++p) {
        producers.emplace_back([&] {
            for(int i = 0; i < PER_PRODUCER; ++i) {
                if(not q.push(i)) { // blocks under backpressure; never fails (not closed yet)
                    all_pushes_ok.store(false);
                }
            }
        });
    }

    for(auto &t : producers) {
        t.join();
    }
    REQUIRE(all_pushes_ok.load());
    q.close(); // signal end of stream to the consumers
    for(auto &t : consumers) {
        t.join();
    }

    REQUIRE(total_count.load() == EXPECTED_COUNT);
    REQUIRE(total_sum.load() == expected_sum);
    REQUIRE(q.empty());
}

/******************************************************************************/
// Construction at several capacities + observers

TEST_CASE(
    "GBlockingMPMCQueueT construction and observers across capacities",
    "[GBlockingMPMCQueueT]"
) {
    CHECK_NOTHROW((GBlockingMPMCQueueT<int, 0>{}));
    CHECK_NOTHROW((GBlockingMPMCQueueT<int, 1>{}));
    CHECK_NOTHROW((GBlockingMPMCQueueT<int, 10>{}));
    CHECK_NOTHROW((GBlockingMPMCQueueT<int>{})); // default capacity
    CHECK_NOTHROW((GBlockingMPMCQueueT<std::unique_ptr<int>, 10>{}));
    CHECK_NOTHROW((GBlockingMPMCQueueT<std::shared_ptr<int>, 10>{}));

    STATIC_REQUIRE(GBlockingMPMCQueueT<int>::capacity() == DEFAULT_BUFFER_SIZE);
    STATIC_REQUIRE(GBlockingMPMCQueueT<int>::bounded());
    STATIC_REQUIRE(GBlockingMPMCQueueT<int, 0>::capacity() == 0);
    STATIC_REQUIRE_FALSE(GBlockingMPMCQueueT<int, 0>::bounded());

    GBlockingMPMCQueueT<int, 10> const q;
    CHECK(q.capacity() == 10);
    CHECK(q.bounded());
    CHECK(q.empty());
    CHECK(q.empty());
    CHECK(q.remaining_space() == 10);
    CHECK_FALSE(q.is_closed());
}

/******************************************************************************/
// High-volume single-thread FIFO integrity

TEST_CASE("GBlockingMPMCQueueT high-volume FIFO integrity", "[GBlockingMPMCQueueT]") {
    constexpr std::size_t N = 2 * DEFAULT_BUFFER_SIZE;

    SECTION("unbounded") {
        GBlockingMPMCQueueT<std::size_t, 0> q;
        for(std::size_t i = 0; i < N; ++i) {
            REQUIRE(q.try_push(i));
            REQUIRE(q.size() == i + 1);
        }
        for(std::size_t i = 0; i < N; ++i) {
            auto r = q.try_pop();
            REQUIRE(r.has_value());
            REQUIRE(r.value() == i); // FIFO: values come out in push order
            REQUIRE(q.size() == N - i - 1);
        }
        REQUIRE(q.empty());
    }

    SECTION("bounded (capacity == N)") {
        GBlockingMPMCQueueT<std::size_t, N> q;
        for(std::size_t i = 0; i < N; ++i) {
            REQUIRE(q.try_push(i));
        }
        REQUIRE(q.size() == N);
        REQUIRE_FALSE(q.try_push(12345)); // full
        for(std::size_t i = 0; i < N; ++i) {
            auto r = q.try_pop();
            REQUIRE(r.has_value());
            REQUIRE(r.value() == i);
        }
        REQUIRE(q.empty());
    }
}

/******************************************************************************/
// Copy-vs-move semantics: lvalue push copies, rvalue push moves, pop moves out

TEST_CASE("GBlockingMPMCQueueT copy vs. move semantics", "[GBlockingMPMCQueueT]") {
    GBlockingMPMCQueueT<GTracked, 8> q;

    SECTION("lvalue push -> copy into the queue; pop -> move out") {
        GTracked const t(5);
        REQUIRE(q.try_push(t)); // lvalue: must be copied into the queue
        REQUIRE(t.v == 5);      // source untouched by a copy

        auto r = q.try_pop(); // pop moves the stored element out
        REQUIRE(r.has_value());
        REQUIRE(r.value().v == 5);
        REQUIRE(r.value().was_copied()); // it was copied on the way in
        REQUIRE(r.value().was_moved());  // and moved on the way out
    }

    SECTION("rvalue push -> move into the queue; source is moved-from") {
        GTracked t(6);
        bool const pushed = q.try_push(std::move(t)); // rvalue: must be moved into the queue
        REQUIRE(pushed);
        // The moved-from source is what is tested
        REQUIRE(t.v == -1); // NOLINT(bugprone-use-after-move)

        auto r = q.try_pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value().v == 6);
        REQUIRE_FALSE(r.value().was_copied()); // never copied
        REQUIRE(r.value().was_moved());        // moved in, moved out
    }
}
