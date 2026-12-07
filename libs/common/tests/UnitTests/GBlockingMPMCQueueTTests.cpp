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
 * @brief What only the deque backend GBlockingMPMCQueueT has: the unbounded queue (capacity 0) and
 * the default capacity. The bounded behaviour that both backends share -- FIFO order, fullness,
 * timeouts, wake-ups, close() and conservation under concurrency -- is checked for both in
 * GMPMCQueueConformanceTests.cpp, which runs on GBlockingMPMCQueueT through QueueBackend::DEQUE.
 */

// Standard headers go here
#include <chrono>
#include <cstddef>
#include <limits>
#include <memory>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/concurrency/GBlockingMPMCQueueT.hpp"

using Gem::Common::DEFAULT_BUFFER_SIZE;
using Gem::Common::Concurrency::GBlockingMPMCQueueT;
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
// An unbounded queue reports SIZE_MAX as its remaining space and never refuses a push.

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
    CHECK(q.size() == 0); // NOLINT(readability-container-size-empty): size() itself is checked
    CHECK(q.remaining_space() == 10);
    CHECK_FALSE(q.is_closed());
}

/******************************************************************************/
// High-volume single-thread FIFO integrity

TEST_CASE("GBlockingMPMCQueueT unbounded high-volume FIFO integrity", "[GBlockingMPMCQueueT]") {
    constexpr std::size_t N = 2 * DEFAULT_BUFFER_SIZE;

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
