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
 * @brief The tests of GStopwatch and GTimeLimit, which measure the time of a run and decide when
 * its limit is reached.
 */

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

#include "common/GStopwatch.hpp"

using Gem::Common::GStopwatch;
using Gem::Common::GTimeLimit;
using namespace std::chrono_literals;

// The waits below are lower bounds only: a busy machine may sleep longer, never shorter. An upper
// bound is read from the steady clock around the call, so no check depends on how long the thread
// was descheduled.

/******************************************************************************/
TEST_CASE("GStopwatch: the elapsed time grows and restart() starts again", "[common][stopwatch]") {
    GStopwatch stopwatch;
    std::this_thread::sleep_for(20ms);
    CHECK(stopwatch.elapsed() >= 20ms);
    CHECK(stopwatch.elapsedSeconds() >= 0.02);

    // Started again, not from the first start: no longer than the time around restart()
    const auto before_restart = std::chrono::steady_clock::now();
    stopwatch.restart();
    const auto since_restart = stopwatch.elapsed();
    CHECK(since_restart <= std::chrono::steady_clock::now() - before_restart);
    const auto after_restart = stopwatch.elapsed();
    std::this_thread::sleep_for(5ms);
    CHECK(stopwatch.elapsed() >= after_restart + 5ms);
}

/******************************************************************************/
TEST_CASE("GTimeLimit: a limit of zero never expires", "[common][stopwatch]") {
    const GTimeLimit none;
    const GTimeLimit zero{GTimeLimit::duration::zero()};
    std::this_thread::sleep_for(5ms);
    CHECK_FALSE(none.expired());
    CHECK_FALSE(zero.expired());
    CHECK(none.remaining() == GTimeLimit::duration::max());
    CHECK(none.limit() == GTimeLimit::duration::zero());
    CHECK(none.elapsed() >= 5ms);
}

/******************************************************************************/
TEST_CASE("GTimeLimit: a limit of 10 ms has expired after 20 ms", "[common][stopwatch]") {
    const GTimeLimit limit{10ms};
    CHECK(limit.limit() == 10ms);
    std::this_thread::sleep_for(20ms);
    CHECK(limit.expired());
    CHECK(limit.remaining() == GTimeLimit::duration::zero());
}

/******************************************************************************/
TEST_CASE("GTimeLimit: remaining() falls and restart() fills it again", "[common][stopwatch]") {
    GTimeLimit limit{1h};
    const auto first = limit.remaining();
    CHECK(first <= 1h);
    std::this_thread::sleep_for(5ms);
    const auto second = limit.remaining();
    CHECK(second <= first - 5ms);
    CHECK_FALSE(limit.expired());

    // Filled again: at least the limit less the time around restart()
    const auto before_restart = std::chrono::steady_clock::now();
    limit.restart();
    const auto refilled = limit.remaining();
    CHECK(refilled >= 1h - (std::chrono::steady_clock::now() - before_restart));
}

/******************************************************************************/
TEST_CASE("GTimeLimit: setLimit() keeps the start", "[common][stopwatch]") {
    GTimeLimit limit; // none
    std::this_thread::sleep_for(20ms);
    CHECK_FALSE(limit.expired());
    limit.setLimit(10ms); // counted from the construction, so it has passed already
    CHECK(limit.expired());
    limit.setLimit(GTimeLimit::duration::zero());
    CHECK_FALSE(limit.expired());
}

/******************************************************************************/
TEST_CASE("GTimeLimit: deadline() is the point in time the limit ends at", "[common][stopwatch]") {
    using clock = std::chrono::steady_clock;
    CHECK_FALSE(GTimeLimit{}.deadline().has_value());
    CHECK_FALSE(GTimeLimit{-1s}.deadline().has_value());

    const auto before = clock::now();
    const GTimeLimit hour{1h};
    const auto after = clock::now();
    const auto deadline = hour.deadline();
    REQUIRE(deadline.has_value());
    // 1 us for the rounding of the limit, a double, to the clock's unit
    CHECK(deadline.value() >= before + 1h - 1us);
    CHECK(deadline.value() <= after + 1h + (clock::now() - after) + 1us);

    const GTimeLimit past{1ms};
    std::this_thread::sleep_for(5ms);
    const auto passed = past.deadline();
    REQUIRE(passed.has_value());
    CHECK(passed.value() <= clock::now());

    // A limit beyond what the clock can hold does not wrap round to a deadline in the past
    CHECK(GTimeLimit{GTimeLimit::duration{1e30}}.deadline() == clock::time_point::max());
}

/******************************************************************************/
TEST_CASE("GTimeLimit: a negative limit is none", "[common][stopwatch]") {
    const GTimeLimit limit{-1s};
    CHECK_FALSE(limit.expired());
    CHECK(limit.remaining() == GTimeLimit::duration::max());
}

/******************************************************************************/
