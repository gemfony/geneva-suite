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
 * @brief The tests of GCompletionLatch, the latch a waiter uses for the completions of one batch
 * (GThreadPool::blocking_for_each). The cases pin the count, wait() and wait_for(), re-arming, a
 * count_down beyond the armed count, and that each waiter is released by its own batch only. A red
 * means a batch is reported complete too early or never.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/concurrency/GCompletionLatch.hpp"

using namespace Gem::Common::Concurrency;
using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE("GCompletionLatch: non-copyable", "[common][latch]") {
    static_assert(not std::is_copy_constructible_v<GCompletionLatch>);
    static_assert(not std::is_copy_assignable_v<GCompletionLatch>);
}

// ---------------------------------------------------------------------------
// Single-threaded count-down semantics

TEST_CASE(
    "GCompletionLatch: count_down reports the last completion and reaches zero",
    "[common][latch]"
) {
    GCompletionLatch latch(3);
    CHECK(latch.remaining() == 3);
    CHECK_FALSE(latch.count_down()); // 3 -> 2
    CHECK(latch.remaining() == 2);
    CHECK_FALSE(latch.count_down()); // 2 -> 1
    CHECK(latch.count_down());       // 1 -> 0  (the last)
    CHECK(latch.remaining() == 0);
}

TEST_CASE("GCompletionLatch: a latch armed for zero is already complete", "[common][latch]") {
    GCompletionLatch latch(0);
    CHECK(latch.remaining() == 0);
    latch.wait();               // returns immediately, no hang
    CHECK(latch.wait_for(0ms)); // already complete -> true
}

TEST_CASE(
    "GCompletionLatch: wait() returns once the count is fully drained (single thread)",
    "[common][latch]"
) {
    GCompletionLatch latch(2);
    latch.count_down();
    latch.count_down();
    latch.wait(); // must not block
    CHECK(latch.remaining() == 0);
}

// ---------------------------------------------------------------------------
// wait_for timeout behaviour

TEST_CASE(
    "GCompletionLatch: wait_for times out while completions are outstanding",
    "[common][latch]"
) {
    GCompletionLatch latch(1);
    CHECK_FALSE(latch.wait_for(20ms)); // still 1 outstanding -> timeout
    latch.count_down();
    CHECK(latch.wait_for(20ms)); // now drained -> success without waiting
}

// ---------------------------------------------------------------------------
// Re-arm for reuse

TEST_CASE("GCompletionLatch: arm() re-uses the latch for a fresh round", "[common][latch]") {
    GCompletionLatch latch(1);
    CHECK(latch.count_down());
    CHECK(latch.remaining() == 0);

    latch.arm(2);
    CHECK(latch.remaining() == 2);
    CHECK_FALSE(latch.count_down());
    CHECK(latch.count_down());
    latch.wait();
    CHECK(latch.remaining() == 0);
}

// ---------------------------------------------------------------------------
// The real use: N worker threads count down, one waiter blocks until all done.
// This is the per-batch pattern of GThreadPool::blocking_for_each(). The latch is held
// via shared_ptr by every worker AND the waiter, mirroring the consumer, so it
// outlives the last count_down() (see the lifetime note on the primitive).

TEST_CASE(
    "GCompletionLatch: waiter unblocks only after every worker counts down",
    "[common][latch][concurrency]"
) {
    constexpr std::size_t K_WORKERS = 64;
    auto const latch = std::make_shared<GCompletionLatch>(K_WORKERS);
    std::atomic<std::size_t> done{0};

    std::vector<std::thread> workers;
    workers.reserve(K_WORKERS);
    for(std::size_t i = 0; i < K_WORKERS; ++i) {
        workers.emplace_back([latch, &done] {
            // A little jitter so completions genuinely interleave with the waiter.
            std::this_thread::sleep_for(1ms);
            done.fetch_add(1, std::memory_order_relaxed);
            latch->count_down();
        });
    }

    latch->wait();
    // When wait() returns, every worker must have passed its count_down().
    CHECK(done.load() == K_WORKERS);
    CHECK(latch->remaining() == 0);

    for(auto &t : workers) {
        t.join();
    }
}

TEST_CASE(
    "GCompletionLatch: stress -- repeated batches each release exactly their own waiter",
    "[common][latch][concurrency]"
) {
    constexpr int K_ROUNDS = 200;
    constexpr std::size_t K_BATCH = 16;

    for(int round = 0; round < K_ROUNDS; ++round) {
        auto const latch = std::make_shared<GCompletionLatch>(K_BATCH);
        std::atomic<std::size_t> completed{0};

        std::vector<std::thread> ts;
        ts.reserve(K_BATCH);
        for(std::size_t i = 0; i < K_BATCH; ++i) {
            ts.emplace_back([latch, &completed] {
                completed.fetch_add(1, std::memory_order_relaxed);
                latch->count_down();
            });
        }

        latch->wait();
        REQUIRE(completed.load() == K_BATCH); // no early wakeup across 200 rounds

        for(auto &t : ts) {
            t.join();
        }
    }
}

TEST_CASE("GCompletionLatch: a count_down beyond the armed count is refused", "[common][latch]") {
    // The count does not wrap below zero, where wait() would never return
    GCompletionLatch latch(1);
    CHECK(latch.count_down());
    CHECK_THROWS_AS(latch.count_down(), Gem::Common::GException);
    CHECK(latch.remaining() == 0);
    CHECK(latch.wait_for(0ms));

    GCompletionLatch never_armed;
    CHECK_THROWS_AS(never_armed.count_down(), Gem::Common::GException);
    CHECK(never_armed.remaining() == 0);
}

TEST_CASE("GCompletionLatch: the longest limit waits for the completion", "[common][latch]") {
    auto const latch = std::make_shared<GCompletionLatch>(1);
    std::jthread const worker([latch] {
        std::this_thread::sleep_for(50ms);
        latch->count_down();
    });
    CHECK(latch->wait_for(std::chrono::hours::max()));
}
