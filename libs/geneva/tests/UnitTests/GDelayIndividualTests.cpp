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
 * @brief GDelayIndividual, the individual of the overhead measurements: what its setters take is what
 * its getters report, its evaluation sleeps for the time it is given (a fixed one, or one drawn from
 * its window) and throws as often as it is told, and create() builds it from the configuration the
 * measuring programs read. A measurement whose individual slept for another time, or never threw,
 * would measure something else.
 */

#include <chrono>
#include <cstddef>
#include <memory>
#include <tuple>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "courtier/GCourtierEnums.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"

using Gem::Geneva::Individuals::GDelayIndividual;
using namespace std::chrono_literals;

namespace {

/** @brief How long one evaluation of @p ind takes, in seconds @param ind The individual */
double evaluationSeconds(GDelayIndividual &ind) {
    ind.mark_as_due_for_processing();
    auto const start = std::chrono::steady_clock::now();
    (void)ind.process();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

/******************************************************************************/
TEST_CASE("GDelayIndividual reports what it was given", "[individuals][delay]") {
    GDelayIndividual ind;
    ind.setFixedSleepTime(0.25s);
    CHECK(ind.fixedSleepTime().count() == 0.25);

    ind.setMayCrash(true, 0.3);
    CHECK(ind.mayCrash());
    CHECK(ind.crashLikelihood() == 0.3);
    ind.setMayCrash(false, 0.);
    CHECK_FALSE(ind.mayCrash());

    ind.setRandomSleep(true, {0.1, 0.2});
    CHECK(ind.maySleepRandomly());
    CHECK(ind.sleepWindow() == std::tuple<double, double>{0.1, 0.2});
}

/******************************************************************************/
// A window that is empty, inverted or reaches below zero cannot be slept in
TEST_CASE(
    "GDelayIndividual refuses a window of random sleeps it cannot sleep in",
    "[individuals][delay]"
) {
    using Catch::Matchers::ContainsSubstring;
    GDelayIndividual ind;
    CHECK_THROWS_WITH(
        ind.setRandomSleep(true, {-0.1, 0.2}),
        ContainsSubstring("Got invalid boundaries for the sleep time: -0.1 / 0.2")
    );
    CHECK_THROWS_WITH(
        ind.setRandomSleep(true, {0.2, 0.2}),
        ContainsSubstring("Got invalid boundaries for the sleep time: 0.2 / 0.2")
    );
    CHECK_THROWS(ind.setRandomSleep(true, {0.3, 0.2}));
}

/******************************************************************************/
// The evaluation lasts at least the time it is given -- fixed, or drawn from the window
TEST_CASE(
    "GDelayIndividual sleeps for its fixed time or for a time from its window",
    "[individuals][delay]"
) {
    GDelayIndividual::Config c;
    c.n_variables = 2;
    auto const ind = GDelayIndividual::create(c, 50ms);
    CHECK(evaluationSeconds(*ind) >= 0.05);
    CHECK(ind->is_processed());

    ind->setRandomSleep(true, {0.06, 0.07});
    CHECK(evaluationSeconds(*ind) >= 0.06);
}

/******************************************************************************/
// A throw likelihood of 1 makes every evaluation fail, one of 0 none; a likelihood outside [0, 1]
// is held to it
TEST_CASE("GDelayIndividual throws as often as it is told", "[individuals][delay]") {
    GDelayIndividual::Config c;
    c.n_variables = 2;
    auto const ind = GDelayIndividual::create(c, 0ms);

    ind->setMayCrash(true, 1.5);
    CHECK(ind->crashLikelihood() == 1.);
    ind->mark_as_due_for_processing();
    CHECK_THROWS(ind->process());
    CHECK(ind->processingStatus() == Gem::Courtier::ProcessingStatus::EXCEPTION_CAUGHT);

    ind->setMayCrash(true, 0.);
    for(int i = 0; i < 20; ++i) {
        ind->mark_as_due_for_processing();
        CHECK_NOTHROW(ind->process());
    }
}

/******************************************************************************/
// create() builds the individual a measurement reads from its configuration: its delays, its genome
// of n_variables values and its throw behaviour
TEST_CASE(
    "GDelayIndividual is built from the configuration of a measurement",
    "[individuals][delay]"
) {
    GDelayIndividual::Config c;
    c.n_variables = 7;
    c.delays = "(0,10), (1,500)";
    c.may_crash = true;
    c.throw_probability = 0.25;
    c.sleep_randomly = true;
    c.lower_rand_sleep_boundary = 0.5;
    c.upper_rand_sleep_boundary = 0.75;

    auto const sleep_times = GDelayIndividual::parseSleepTimes(c);
    REQUIRE(sleep_times.size() == 2);
    CHECK(sleep_times[0] == std::tuple<unsigned int, unsigned int>{0, 10});
    CHECK(sleep_times[1] == std::tuple<unsigned int, unsigned int>{1, 500});
    CHECK(GDelayIndividual::tupleToTime(sleep_times[1]).count() == 1.5);

    auto const ind = GDelayIndividual::create(c, GDelayIndividual::tupleToTime(sleep_times[0]));
    CHECK(ind->fixedSleepTime().count() == 0.01);
    CHECK(ind->countParameters<double>() == 7);
    CHECK(ind->mayCrash());
    CHECK(ind->crashLikelihood() == 0.25);
    CHECK(ind->maySleepRandomly());
    CHECK(ind->sleepWindow() == std::tuple<double, double>{0.5, 0.75});
}
