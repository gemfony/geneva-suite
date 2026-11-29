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

#include <chrono>
#include <thread>

#include "common/GStopwatch.hpp"

using Gem::Common::GStopwatch;
using Gem::Common::GTimeLimit;
using namespace std::chrono_literals;

// The waits below are lower bounds only: a busy machine may sleep longer, never shorter, so no
// check depends on an exact time.

/******************************************************************************/
TEST_CASE("GStopwatch: the elapsed time grows and restart() starts again", "[common][stopwatch]") {
    GStopwatch stopwatch;
    std::this_thread::sleep_for(20ms);
    CHECK(stopwatch.elapsed() >= 20ms);
    CHECK(stopwatch.elapsedSeconds() >= 0.02);

    const auto before_restart = stopwatch.elapsed();
    stopwatch.restart();
    CHECK(stopwatch.elapsed() < before_restart); // started again, not from the first start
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

    limit.restart();
    CHECK(limit.remaining() > second);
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
TEST_CASE("GTimeLimit: a negative limit is none", "[common][stopwatch]") {
    const GTimeLimit limit{-1s};
    CHECK_FALSE(limit.expired());
    CHECK(limit.remaining() == GTimeLimit::duration::max());
}

/******************************************************************************/
