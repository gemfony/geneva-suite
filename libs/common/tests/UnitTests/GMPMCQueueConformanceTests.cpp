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
 * Conformance tests for the GMPMCQueueT facade run against BOTH backends (the std::deque-backed
 * GBlockingMPMCQueueT and the preallocated-ring GPreallocatedMPMCQueueT). Every test below is a
 * TEMPLATE_TEST_CASE parametrised over a backend tag, so the identical behaviour is asserted for
 * each backend -- this is what guarantees the two are interchangeable. Only bounded scenarios are
 * exercised here because the preallocated backend is bounded by construction; the unbounded (CAP==0,
 * deque-only) behaviour is covered by GBlockingMPMCQueueTTests.
 */

// Standard headers go here
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

// Catch2 headers go here
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/concurrency/GMPMCQueueT.hpp"

#include "GQueueTestPayloads.hpp"

using Gem::Common::Concurrency::GMPMCQueueT;
using Gem::Common::Tests::DequeTag;
using Gem::Common::Tests::GTracked;
using Gem::Common::Tests::MoveOnly;
using Gem::Common::Tests::PreallocTag;
using namespace std::chrono_literals;

/******************************************************************************/

namespace {

// A payload whose COPY constructor can be made to throw (its move constructor never throws, so the
// queue can still move it out on pop). Used to check that a failed push leaves capacity intact.
struct Thrower {
    static std::atomic<int> copies; // number of copy-constructions so far
    static std::atomic<int>
        throw_on; // throw on the copy whose 1-based index equals this (-1 = never)
    int v = 0;
    explicit Thrower(int v)
      : v(v) {
    }
    Thrower(Thrower const &o)
      : v(o.v) {
        if(copies.fetch_add(1) + 1 == throw_on.load()) {
            throw std::runtime_error("Thrower copy boom");
        }
    }
    Thrower(Thrower &&o) noexcept
      : v(o.v) {
    }
    Thrower &operator=(Thrower const &) = default;
    Thrower &operator=(Thrower &&) noexcept = default;
    ~Thrower() = default;
};
std::atomic<int> Thrower::copies{0};
std::atomic<int> Thrower::throw_on{-1};

} // namespace

#define MPMC_BACKENDS DequeTag, PreallocTag

/******************************************************************************/
// Compile-time observers + backend selection

TEMPLATE_TEST_CASE("GMPMCQueueT compile-time observers", "[GMPMCQueueT]", MPMC_BACKENDS) {
    using Q = TestType::template queue<int, 8>;
    STATIC_REQUIRE(Q::capacity() == 8);
    STATIC_REQUIRE(Q::bounded());
}

/******************************************************************************/
// Basic push/pop and FIFO ordering

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent linear push/pop/FIFO-order assertion sequence, macro-instantiated per backend by TEMPLATE_TEST_CASE; there is no seam within a single scenario to split on
TEMPLATE_TEST_CASE(
    "GMPMCQueueT basic try_push/try_pop and FIFO order",
    "[GMPMCQueueT]",
    MPMC_BACKENDS
) {
    typename TestType::template queue<int, 8> q;

    REQUIRE(q.empty());
    REQUIRE(q.size() == 0);
    REQUIRE_FALSE(q.try_pop().has_value());

    REQUIRE(q.try_push(10));
    REQUIRE(q.try_push(20));
    REQUIRE(q.try_push(30));
    REQUIRE(q.size() == 3);
    REQUIRE_FALSE(q.empty());

    auto a = q.try_pop();
    auto b = q.try_pop();
    auto c = q.try_pop();
    REQUIRE((a.has_value() && b.has_value() && c.has_value()));
    REQUIRE(a.value() == 10);
    REQUIRE(b.value() == 20);
    REQUIRE(c.value() == 30);
    REQUIRE(q.empty());
    REQUIRE_FALSE(q.try_pop().has_value());
}

/******************************************************************************/
// Bounded fullness behaviour (incl. wrap-around across the ring)

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent linear fill/drain/wrap-around assertion sequence, macro-instantiated per backend by TEMPLATE_TEST_CASE; there is no seam within a single scenario to split on
TEMPLATE_TEST_CASE("GMPMCQueueT bounded fullness and wrap-around", "[GMPMCQueueT]", MPMC_BACKENDS) {
    typename TestType::template queue<int, 3> q;
    REQUIRE(q.remaining_space() == 3);

    REQUIRE(q.try_push(1));
    REQUIRE(q.try_push(2));
    REQUIRE(q.try_push(3));
    REQUIRE(q.size() == 3);
    REQUIRE(q.remaining_space() == 0);
    REQUIRE_FALSE(q.try_push(4)); // full

    // Drain and refill repeatedly so the ring indices wrap around several times.
    int expected = 1;
    int next = 4;
    for(int round = 0; round < 10; ++round) {
        auto r = q.try_pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value() == expected++);
        REQUIRE(q.try_push(next++));
        REQUIRE(q.size() == 3);
    }
}

/******************************************************************************/
// Timeout semantics

TEMPLATE_TEST_CASE("GMPMCQueueT push_wait / pop_wait timeouts", "[GMPMCQueueT]", MPMC_BACKENDS) {
    SECTION("push_wait times out when full") {
        typename TestType::template queue<int, 1> q;
        REQUIRE(q.try_push(1));
        auto const t0 = std::chrono::steady_clock::now();
        REQUIRE_FALSE(q.push_wait(2, 30ms));
        REQUIRE(std::chrono::steady_clock::now() - t0 >= 25ms);
        REQUIRE(q.size() == 1);
    }
    SECTION("pop_wait times out when empty") {
        typename TestType::template queue<int, 4> q;
        auto const t0 = std::chrono::steady_clock::now();
        REQUIRE_FALSE(q.pop_wait(30ms).has_value());
        REQUIRE(std::chrono::steady_clock::now() - t0 >= 25ms);
    }
    SECTION("pop_wait returns an available item promptly") {
        typename TestType::template queue<int, 4> q;
        REQUIRE(q.try_push(42));
        auto r = q.pop_wait(1s);
        REQUIRE(r.has_value());
        REQUIRE(r.value() == 42);
    }
}

/******************************************************************************/
// Blocking pop wakes when an item is pushed
//
// Here and in the close() cases below, a sleep of 30 ms gives the other thread time to block. It
// makes the blocking path likely, not certain: the queues have no count of waiters to wait on. On a
// loaded host a case can run without blocking and then checks only the plain push and pop; it never
// turns red for that reason.

TEMPLATE_TEST_CASE(
    "GMPMCQueueT blocking pop wakes on push",
    "[GMPMCQueueT]",
    MPMC_THREADED_BACKENDS
) {
    typename TestType::template queue<int, 4> q;
    std::optional<int> popped;

    std::thread consumer([&] { popped = q.pop(); });
    std::this_thread::sleep_for(30ms);
    REQUIRE(q.push(99));
    consumer.join();

    REQUIRE(popped.has_value());
    REQUIRE(popped.value() == 99);
}

/******************************************************************************/
// Blocking push wakes when space appears

TEMPLATE_TEST_CASE(
    "GMPMCQueueT blocking push wakes on pop",
    "[GMPMCQueueT]",
    MPMC_THREADED_BACKENDS
) {
    typename TestType::template queue<int, 1> q;
    REQUIRE(q.try_push(1)); // full

    std::atomic<bool> pushed{false};
    std::thread producer([&] {
        (void)q.push(2);
        pushed.store(true);
    });

    std::this_thread::sleep_for(30ms);
    REQUIRE_FALSE(pushed.load());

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

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent linear close/drain assertion sequence, macro-instantiated per backend by TEMPLATE_TEST_CASE; there is no seam within a single scenario to split on
TEMPLATE_TEST_CASE(
    "GMPMCQueueT close rejects pushes and drains then ends",
    "[GMPMCQueueT]",
    MPMC_BACKENDS
) {
    typename TestType::template queue<int, 8> q;
    REQUIRE(q.try_push(1));
    REQUIRE(q.try_push(2));
    REQUIRE_FALSE(q.is_closed());

    q.close();
    REQUIRE(q.is_closed());

    REQUIRE_FALSE(q.try_push(3));
    REQUIRE_FALSE(q.push(3));
    REQUIRE_FALSE(q.push_wait(3, 1ms));

    auto a = q.pop();
    auto b = q.pop();
    REQUIRE((a.has_value() && b.has_value()));
    REQUIRE(a.value() == 1);
    REQUIRE(b.value() == 2);
    REQUIRE_FALSE(q.pop().has_value());
    REQUIRE_FALSE(q.pop_wait(1ms).has_value());
    REQUIRE_FALSE(q.try_pop().has_value());
}

TEMPLATE_TEST_CASE(
    "GMPMCQueueT close wakes a blocked consumer",
    "[GMPMCQueueT]",
    MPMC_THREADED_BACKENDS
) {
    typename TestType::template queue<int, 4> q;
    std::atomic<bool> returned_empty{false};

    std::thread consumer([&] {
        auto const r = q.pop();
        returned_empty.store(not r.has_value());
    });

    std::this_thread::sleep_for(30ms);
    q.close();
    consumer.join();
    REQUIRE(returned_empty.load());
}

TEMPLATE_TEST_CASE(
    "GMPMCQueueT close wakes a blocked producer",
    "[GMPMCQueueT]",
    MPMC_THREADED_BACKENDS
) {
    typename TestType::template queue<int, 1> q;
    REQUIRE(q.try_push(1)); // full
    std::atomic<bool> push_failed{false};

    std::thread producer([&] {
        bool const ok = q.push(2);
        push_failed.store(not ok);
    });

    std::this_thread::sleep_for(30ms);
    q.close();
    producer.join();
    REQUIRE(push_failed.load());
}

/**
 * close() wakes every thread blocked in the queue at once: three consumers in pop() and one in
 * pop_wait() of an empty queue, and three producers in push() and one in push_wait() of a full one,
 * each return within 250 ms of the close (the sleep of 10 ms before it is the one explained above).
 * Guards against waiters that notice a close only at their timeout of 10 s, or when they look again
 * after an interval of 250 ms or more. The bound leaves room for a ThreadSanitizer build on a loaded
 * host, where the woken threads, one after the other, take tens of milliseconds.
 */
TEMPLATE_TEST_CASE(
    "GMPMCQueueT close wakes every blocked thread at once",
    "[GMPMCQueueT]",
    MPMC_THREADED_BACKENDS
) {
    using clock = std::chrono::steady_clock;
    typename TestType::template queue<int, 1> empty_q;
    typename TestType::template queue<int, 1> full_q;
    REQUIRE(full_q.try_push(0));

    constexpr std::size_t N = 8;
    std::atomic<std::size_t> started{0};
    std::vector<clock::time_point> woke(N);
    std::vector<std::thread> threads;
    threads.reserve(N);
    for(std::size_t k = 0; k < N; ++k) {
        threads.emplace_back([&, k] {
            started.fetch_add(1);
            switch(k) {
            case 3:
                (void)empty_q.pop_wait(10s);
                break;
            case 7:
                (void)full_q.push_wait(1, 10s);
                break;
            default:
                if(k < 3) {
                    (void)empty_q.pop();
                }
                else {
                    (void)full_q.push(1);
                }
                break;
            }
            woke[k] = clock::now();
        });
    }
    while(started.load() < N) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(10ms);
    const auto closed_at = clock::now();
    empty_q.close();
    full_q.close();
    for(auto &t : threads) {
        t.join();
    }
    for(const auto &w : woke) {
        CHECK(w - closed_at < 250ms);
    }
}

TEMPLATE_TEST_CASE("GMPMCQueueT close is idempotent", "[GMPMCQueueT]", MPMC_BACKENDS) {
    typename TestType::template queue<int, 4> q;
    q.close();
    q.close();
    REQUIRE(q.is_closed());
}

/******************************************************************************/
// Move-only payloads (e.g. std::unique_ptr) round-trip

TEMPLATE_TEST_CASE("GMPMCQueueT supports move-only items", "[GMPMCQueueT]", MPMC_BACKENDS) {
    SECTION("custom move-only struct") {
        typename TestType::template queue<MoveOnly, 4> q;
        REQUIRE(q.try_push(MoveOnly{7}));
        auto r = q.try_pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value().v == 7);
    }
    SECTION("std::unique_ptr") {
        typename TestType::template queue<std::unique_ptr<int>, 4> q;
        REQUIRE(q.push(std::make_unique<int>(123)));
        auto r = q.pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value() != nullptr);
        REQUIRE(*r.value() == 123);
    }
}

/******************************************************************************/
// Copyable payloads (e.g. std::shared_ptr): copy vs. move

TEMPLATE_TEST_CASE(
    "GMPMCQueueT supports copyable items (copy and move)",
    "[GMPMCQueueT]",
    MPMC_BACKENDS
) {
    typename TestType::template queue<std::shared_ptr<int>, 4> q;
    auto const sp = std::make_shared<int>(5);

    REQUIRE(q.try_push(sp)); // lvalue -> copy
    REQUIRE(sp.use_count() == 2);

    auto sp2 = std::make_shared<int>(6);
    REQUIRE(q.try_push(std::move(sp2))); // rvalue -> move
    REQUIRE(sp2 == nullptr);

    auto a = q.try_pop();
    auto b = q.try_pop();
    REQUIRE((a.has_value() && b.has_value()));
    REQUIRE(*a.value() == 5);
    REQUIRE(*b.value() == 6);
}

/******************************************************************************/
// Copy-vs-move semantics: lvalue push copies, rvalue push moves, pop moves out

TEMPLATE_TEST_CASE("GMPMCQueueT copy vs. move semantics", "[GMPMCQueueT]", MPMC_BACKENDS) {
    typename TestType::template queue<GTracked, 8> q;

    SECTION("lvalue push -> copy into the queue; pop -> move out") {
        GTracked const t(5);
        REQUIRE(q.try_push(t));
        REQUIRE(t.v == 5);

        auto r = q.try_pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value().v == 5);
        REQUIRE(r.value().was_copied());
        REQUIRE(r.value().was_moved());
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
        REQUIRE_FALSE(r.value().was_copied());
        REQUIRE(r.value().was_moved());
    }
}

/******************************************************************************/
// High-volume single-thread FIFO integrity with ring wrap-around

TEMPLATE_TEST_CASE("GMPMCQueueT high-volume FIFO integrity", "[GMPMCQueueT]", MPMC_BACKENDS) {
    constexpr std::size_t CAP = 64;
    constexpr std::size_t N = 100000; // many wrap-arounds through the CAP-slot ring
    typename TestType::template queue<std::size_t, CAP> q;

    std::size_t next_in = 0;
    std::size_t next_out = 0;
    while(next_out < N) {
        while(next_in < N && q.try_push(next_in)) {
            ++next_in;
        }
        auto r = q.try_pop();
        REQUIRE(r.has_value());
        REQUIRE(r.value() == next_out); // FIFO preserved across wrap-around
        ++next_out;
    }
    REQUIRE(q.empty());
}

/******************************************************************************/
// A push whose element constructor throws must leave the queue unchanged (strong guarantee):
// in particular it must NOT silently consume capacity.

TEMPLATE_TEST_CASE(
    "GMPMCQueueT a throwing element ctor preserves capacity",
    "[GMPMCQueueT]",
    MPMC_BACKENDS
) {
    constexpr int CAP = 4;
    typename TestType::template queue<Thrower, CAP> q;

    Thrower::copies.store(0);
    Thrower::throw_on.store(1); // the very next copy throws

    Thrower const src(7);
    bool threw = false;
    try {
        (void)q.try_push(src); // lvalue -> copy -> throws inside the queue's placement-new
    }
    catch(const std::runtime_error &) {
        threw = true;
    }
    REQUIRE(threw);
    REQUIRE(q.empty()); // nothing was stored

    // The reserved slot must have been handed back: the queue must still accept a full CAP items.
    Thrower::throw_on.store(-1); // no more throwing
    int accepted = 0;
    for(int i = 0; i < CAP; ++i) {
        Thrower const item(i);
        if(q.try_push(item)) { // copies (no throw now)
            ++accepted;
        }
    }
    REQUIRE(accepted == CAP);       // without the give-back, only CAP-1 would fit
    REQUIRE_FALSE(q.try_push(src)); // genuinely full now
}

/******************************************************************************/
// Multi-producer / multi-consumer conservation (correctness under concurrency)

TEMPLATE_TEST_CASE("GMPMCQueueT MPMC conservation", "[GMPMCQueueT]", MPMC_THREADED_BACKENDS) {
    constexpr int N_PRODUCERS = 4;
    constexpr int N_CONSUMERS = 4;
    constexpr int PER_PRODUCER = 20000;
    constexpr long long EXPECTED_COUNT = static_cast<long long>(N_PRODUCERS) * PER_PRODUCER;
    const long long expected_sum = static_cast<long long>(N_PRODUCERS) *
                                   (static_cast<long long>(PER_PRODUCER) * (PER_PRODUCER - 1) / 2);

    typename TestType::template queue<int, 256> q; // bounded -> exercises producer backpressure

    std::atomic<long long> total_sum{0};
    std::atomic<long long> total_count{0};

    std::vector<std::thread> consumers;
    consumers.reserve(N_CONSUMERS);
    for(int c = 0; c < N_CONSUMERS; ++c) {
        consumers.emplace_back([&] {
            long long local_sum = 0;
            long long local_count = 0;
            while(auto item = q.pop()) {
                local_sum += *item;
                ++local_count;
            }
            total_sum.fetch_add(local_sum);
            total_count.fetch_add(local_count);
        });
    }

    // Catch2 assertion macros are NOT thread-safe; workers record into atomics only.
    std::atomic<bool> all_pushes_ok{true};
    std::vector<std::thread> producers;
    producers.reserve(N_PRODUCERS);
    for(int p = 0; p < N_PRODUCERS; ++p) {
        producers.emplace_back([&] {
            for(int i = 0; i < PER_PRODUCER; ++i) {
                if(not q.push(i)) {
                    all_pushes_ok.store(false);
                }
            }
        });
    }

    for(auto &t : producers) {
        t.join();
    }
    REQUIRE(all_pushes_ok.load());
    q.close();
    for(auto &t : consumers) {
        t.join();
    }

    REQUIRE(total_count.load() == EXPECTED_COUNT);
    REQUIRE(total_sum.load() == expected_sum);
    REQUIRE(q.empty());
}

/******************************************************************************/
// The longest time limits: added to the time now they overflow the clock, and the wait must not end
// at once for it

TEST_CASE("waitLimit() cuts a limit to what the clock can hold", "[GMPMCQueueT]") {
    using Gem::Common::Concurrency::waitLimit;
    using clock_duration = std::chrono::steady_clock::duration;
    constexpr auto LONGEST = clock_duration::max() / 2;
    STATIC_REQUIRE(waitLimit(std::chrono::hours::max()) == LONGEST);
    STATIC_REQUIRE(waitLimit(std::chrono::nanoseconds::max()) == LONGEST);
    STATIC_REQUIRE(waitLimit(std::chrono::duration<double>::max()) == LONGEST);
    STATIC_REQUIRE(waitLimit(250ms) == 250ms);
    STATIC_REQUIRE(waitLimit(std::chrono::duration<double>(0.5)) == 500ms);
    STATIC_REQUIRE(waitLimit(std::chrono::hours::min()) == clock_duration::zero());
    STATIC_REQUIRE(waitLimit(-1ms) == clock_duration::zero());
}

TEMPLATE_TEST_CASE(
    "GMPMCQueueT the longest wait waits for an item",
    "[GMPMCQueueT]",
    MPMC_THREADED_BACKENDS
) {
    typename TestType::template queue<int, 1> q;
    {
        std::jthread const producer([&q] {
            std::this_thread::sleep_for(50ms);
            (void)q.push(1);
        });
        CHECK(q.pop_wait(std::chrono::hours::max()) == 1);
    }
    REQUIRE(q.push(2));
    std::jthread const consumer([&q] {
        std::this_thread::sleep_for(50ms);
        (void)q.pop();
    });
    CHECK(q.push_wait(3, std::chrono::hours::max()));
}

namespace {
/** A payload whose first move throws; a copy starts anew, what was moved moves on without a throw */
struct GThrowingMove {
    explicit GThrowingMove(int v)
      : v(v) {
    }
    GThrowingMove(GThrowingMove const &) = default;
    // NOLINTNEXTLINE(performance-noexcept-move-constructor,bugprone-exception-escape): a move that throws is tested
    GThrowingMove(GThrowingMove &&cp)
      : v(cp.v)
      , armed(false) {
        if(std::exchange(cp.armed, false)) {
            throw std::runtime_error("the move fails");
        }
    }
    GThrowingMove &operator=(GThrowingMove const &) = delete;
    GThrowingMove &operator=(GThrowingMove &&) = delete;
    ~GThrowingMove() = default;

    int v;
    bool armed = true;
};
} // namespace

TEMPLATE_TEST_CASE(
    "GMPMCQueueT an item whose move throws at a pop stays in the queue",
    "[GMPMCQueueT]",
    MPMC_BACKENDS
) {
    typename TestType::template queue<GThrowingMove, 4> q;
    GThrowingMove const first(1);
    GThrowingMove const second(2);
    REQUIRE(q.push(first)); // copied, so still armed
    REQUIRE(q.push(second));
    CHECK_THROWS_AS(q.try_pop(), std::runtime_error);
    CHECK(q.size() == 2);
    auto const again = q.try_pop();
    REQUIRE(again.has_value());
    CHECK(again.value().v == 1);
    CHECK_THROWS_AS(q.try_pop(), std::runtime_error);
    CHECK(q.try_pop().has_value());
    CHECK(q.empty());
}
