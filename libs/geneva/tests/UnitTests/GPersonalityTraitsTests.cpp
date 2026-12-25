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
 * Tests of the algorithms' personality traits through their public interface: the parent/child state
 * and population position of the parent/child traits, and the swarm traits' neighborhood
 * and personal best.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "common/GExceptions.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"
#include "geneva/oa/GSwarmAlgorithmPersonalityTraits.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;

/******************************************************************************/

TEST_CASE(
    "GParentChildPersonalityTraits: an object can be marked as parent or child",
    "[geneva][traits]"
) {
    OA::GParentChildPersonalityTraits p_test;

    CHECK_NOTHROW(p_test.setIsParent());
    CHECK(p_test.isParent() == true);

    CHECK_NOTHROW(p_test.setIsChild());
    CHECK(p_test.isParent() == false);
}

TEST_CASE(
    "GParentChildPersonalityTraits: setIsParent and setIsChild return the role before the call",
    "[geneva][traits]"
) {
    OA::GParentChildPersonalityTraits p_test;

    CHECK_FALSE(p_test.setIsChild()); // a new individual is a child
    CHECK_FALSE(p_test.setIsParent());
    CHECK(p_test.setIsParent()); // a parent re-elected stays a parent
    CHECK(p_test.isParent());
    CHECK(p_test.setIsChild());
    CHECK_FALSE(p_test.isParent());
}

TEST_CASE(
    "GParentChildPersonalityTraits: the population position can be set and read",
    "[geneva][traits]"
) {
    OA::GParentChildPersonalityTraits p_test;

    for(std::size_t i = 0; i < 10; i++) {
        CHECK_NOTHROW(p_test.setPopulationPosition(i));
        CHECK(p_test.populationPosition() == i);
    }
}

TEST_CASE(
    "GParentChildPersonalityTraits: parent ids can be set read and unset",
    "[geneva][traits]"
) {
    OA::GParentChildPersonalityTraits p_test;

    for(std::size_t i = 0; i < 10; i++) {
        CHECK_NOTHROW(p_test.setParentId(i));
        CHECK(p_test.parentId() == i);
        CHECK(p_test.parentIdSet() == true);
        CHECK_NOTHROW(p_test.unsetParentId());
        CHECK(p_test.parentIdSet() == false);
    }
}

TEST_CASE(
    "GParentChildPersonalityTraits: every population position is a parent id",
    "[geneva][traits]"
) {
    // No setting bounds the number of parents. Guards against a parent id beyond a narrow integer
    // type being cut off, so that a child was compared with the wrong parent or counted as having none.
    for(std::size_t const id : {std::size_t{32767}, std::size_t{40000}, std::size_t{70000}}) {
        OA::GParentChildPersonalityTraits p_test;
        p_test.setParentId(id);
        REQUIRE(p_test.parentIdSet());
        CHECK(p_test.parentId() == id);

        for(auto const mode :
            {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
            OA::GParentChildPersonalityTraits restored;
            restored.fromString(p_test.toString(mode), mode);
            REQUIRE(restored.parentIdSet());
            CHECK(restored.parentId() == id);
        }
    }

    // An unset id survives the serialization as unset
    OA::GParentChildPersonalityTraits const unset;
    OA::GParentChildPersonalityTraits restored;
    restored.setParentId(5);
    restored.fromString(
        unset.toString(Gem::Common::SerializationMode::JSON),
        Gem::Common::SerializationMode::JSON
    );
    CHECK_FALSE(restored.parentIdSet());
}

TEST_CASE("GParentChildPersonalityTraits: reading an unset parent id throws", "[geneva][traits]") {
    OA::GParentChildPersonalityTraits p_test;

    CHECK_NOTHROW(p_test.unsetParentId());
    CHECK_THROWS_AS(p_test.parentId(), Gem::Common::GException);
}

/******************************************************************************/

TEST_CASE(
    "GSwarmAlgorithmPersonalityTraits: the neighborhood can be set and read",
    "[geneva][traits]"
) {
    OA::GSwarmAlgorithmPersonalityTraits p_test;

    for(std::size_t i = 0; i < 10; i++) {
        CHECK_NOTHROW(p_test.setNeighborhood(i));
        CHECK(p_test.neighborhood() == i);
    }
}

/******************************************************************************/

TEST_CASE(
    "GSwarmAlgorithmPersonalityTraits: a personal best can be taken back",
    "[geneva][traits]"
) {
    // The individual and its fitness go together: one without the other would rank a particle by
    // a value it does not hold
    Gem::Geneva::Individuals::GLineFitIndividual best({{0., 1.}});
    best.setParameterValues<double>(std::vector<double>{3., 2.}); // beside the point: 2
    best.process();
    OA::GSwarmAlgorithmPersonalityTraits traits;
    CHECK_FALSE(traits.hasPersonalBest());
    traits.registerPersonalBest(best);
    REQUIRE(traits.hasPersonalBest());
    CHECK(best.rawFitness(0) == 2.);
    CHECK(traits.personalBestQuality() == best.fitness());
    CHECK(traits.personalBest()->parameterValues<double>() == std::vector<double>{3., 2.});
    CHECK(traits.personalBest() != &best);

    traits.resetPersonalBest();
    CHECK_FALSE(traits.hasPersonalBest());
    CHECK(traits.personalBestQuality() == Gem::Geneva::Fitness{});
    CHECK_THROWS_AS(traits.personalBest(), Gem::Common::GException);
}
