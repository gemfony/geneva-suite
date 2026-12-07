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
 * @brief The tests of GBackoff, the pause between the repeated tries of a wait (the MPI polls, a
 * client that connects again, the wait for an MQTT broker). The cases pin that the pause doubles
 * from the shortest to the longest, that reset() starts short again, that the longest pause of the
 * type does not overflow, and that an invalid pair is refused. A red means a waiter spins without
 * pause or sleeps longer than it was told.
 */

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>
#include <type_traits>

#include "common/GExceptions.hpp"
#include "common/concurrency/GBackoff.hpp"

using Gem::Common::Concurrency::GBackoff;
using namespace std::chrono_literals;

/******************************************************************************/
TEST_CASE("GBackoff: the pauses double from the shortest to the longest", "[common][backoff]") {
    static_assert(std::is_copy_constructible_v<GBackoff>); // a value type
    GBackoff backoff{1us, 10us};
    CHECK(backoff.next() == 1us);
    CHECK(backoff.next() == 2us);
    CHECK(backoff.next() == 4us);
    CHECK(backoff.next() == 8us);
    CHECK(backoff.next() == 10us);
    CHECK(backoff.next() == 10us);

    GBackoff equal{5ms, 5ms};
    CHECK(equal.next() == 5ms);
    CHECK(equal.next() == 5ms);
}

/******************************************************************************/
TEST_CASE("GBackoff: reset() returns to the shortest pause", "[common][backoff]") {
    GBackoff backoff{250ms, 30s};
    CHECK(backoff.next() == 250ms);
    CHECK(backoff.next() == 500ms);
    backoff.reset();
    CHECK(backoff.next() == 250ms);
    CHECK(backoff.next() == 500ms);
    CHECK(backoff.next() == 1s);
}

/******************************************************************************/
TEST_CASE("GBackoff: the longest pause of the type does not overflow", "[common][backoff]") {
    constexpr auto LONGEST = GBackoff::duration::max();
    GBackoff backoff{LONGEST / 2 + GBackoff::duration{1}, LONGEST};
    CHECK(backoff.next() == LONGEST / 2 + GBackoff::duration{1});
    CHECK(backoff.next() == LONGEST);
    CHECK(backoff.next() == LONGEST);
}

/******************************************************************************/
TEST_CASE("GBackoff: an invalid pair of pauses is refused", "[common][backoff]") {
    using Gem::Common::GException;
    CHECK_THROWS_AS(GBackoff(0us, 1us), GException);
    CHECK_THROWS_AS(GBackoff(-1us, 1us), GException);
    CHECK_THROWS_AS(GBackoff(2us, 1us), GException);
    CHECK_THROWS_AS(GBackoff::check(2us, 1us), GException);
    CHECK_NOTHROW(GBackoff::check(1us, 1us));

    std::string text;
    try {
        GBackoff::check(500us, 100us);
    }
    catch(const GException &e) {
        text = e.what();
    }
    CHECK(text.contains("pause_min is 500 us and pause_max is 100 us"));
}
