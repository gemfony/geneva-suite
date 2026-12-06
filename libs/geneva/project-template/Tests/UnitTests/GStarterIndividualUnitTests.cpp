/**
 * @file GStarterIndividualUnitTests.cpp
 */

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

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <vector>

// The class to be tested
#include "GStarterIndividual.hpp"

// The standard tests of the installed collection, and the tests of a problem class
#include "common/testing/GStandardTests.hpp"
#include "geneva/testing/GIndividualTests.hpp"

using namespace Gem::Geneva;

/************************************************************************************************/

TEMPLATE_TEST_CASE(
    "checkRoundTrips -- GStarterIndividual",
    "[examples][starter][standard]",
    GStarterIndividual
) {
    STATIC_REQUIRE(Gem::Common::Testing::ModifiableForTest<TestType>);
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

TEMPLATE_TEST_CASE(
    "checkMisuse -- GStarterIndividual",
    "[examples][starter][standard]",
    GStarterIndividual
) {
    Gem::Common::Testing::checkMisuse<TestType>();
}

/************************************************************************************************/

// What only a problem class can get wrong: evaluation, copies through the archives, random start
// inside the bounds, registration; on individuals made with start values and bounds.
namespace {
/**
 * @brief An individual made as the factory makes it, from a configuration
 * @param config The start values, bounds and target function
 * @return The individual
 */
std::shared_ptr<GStarterIndividual> makeStarter(const GStarterIndividual::Config &config) {
    auto p = std::make_shared<GStarterIndividual>();
    p->setGenome(GStarterIndividual::buildGenome(config));
    GStarterIndividual::applyConfig(*p, config);
    return p;
}
} // namespace

TEST_CASE("checkIndividual -- GStarterIndividual", "[examples][starter][standard]") {
    Gem::Geneva::Testing::checkIndividual<GStarterIndividual>({.make_individual = [] {
        constexpr std::size_t N_ENTRIES = 10;
        return makeStarter(
            {.start_values = std::vector<double>(N_ENTRIES, 1.),
             .lower_boundaries = std::vector<double>(N_ENTRIES, -5.),
             .upper_boundaries = std::vector<double>(N_ENTRIES, 5.)}
        );
    }});
}

TEST_CASE(
    "GStarterIndividual: the genome has one parameter per start value",
    "[examples][starter]"
) {
    constexpr std::size_t N_ENTRIES = 100;
    std::vector<double> const start_values(N_ENTRIES, 1.);
    std::vector<double> const lower_boundaries(N_ENTRIES, 0.);
    std::vector<double> const upper_boundaries(N_ENTRIES, 2.);

    std::shared_ptr<GStarterIndividual> p_test;
    CHECK_NOTHROW(
        p_test = makeStarter(
            {.start_values = start_values,
             .lower_boundaries = lower_boundaries,
             .upper_boundaries = upper_boundaries}
        )
    );
    REQUIRE(p_test);
    CHECK(p_test->countParameters<double>() == N_ENTRIES);
}

TEST_CASE("GStarterIndividual: the target function can be set and read", "[examples][starter]") {
    GStarterIndividual p_test;

    CHECK_NOTHROW(p_test.setTargetFunction(TargetFunction::PARABOLA));
    CHECK(TargetFunction::PARABOLA == p_test.getTargetFunction());

    CHECK_NOTHROW(p_test.setTargetFunction(TargetFunction::NOISY_PARABOLA));
    CHECK(TargetFunction::NOISY_PARABOLA == p_test.getTargetFunction());
}

/************************************************************************************************/
