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
 * Convergence checks for the from-scratch Standard PSO 2011 (SPSO-2011) optimization algorithm on a
 * flat-genome sphere individual. SPSO-2011 is an FP-only swarm algorithm that needs no adaption config
 * (it samples positions from a hypersphere around a center of gravity rather than mutating via adaptors).
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <vector>

#include "geneva/oa/GStandardPSO2011.hpp"

#include "GSphereTestIndividual.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::bestSphere;
using Gem::Geneva::Tests::GFlatSphereT;

/******************************************************************************/

TEST_CASE("Standard PSO 2011 optimizes a 5-dim flat sphere", "[spso2011]") {
    auto const pop = std::make_shared<OA::GStandardPSO2011>();
    pop->settings().swarm_size = 40;
    pop->settings().max_iterations = 300;
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: run the full budget so the swarm fully converges
    pop->settings().report_interval = 100000;
    pop->push_back(GFlatSphereT<5>().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GFlatSphereT<5>>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.e-2); // far below the f = 5 * 9 = 45 start
}

/******************************************************************************/

TEST_CASE("Standard PSO 2011 optimizes a 10-dim flat sphere", "[spso2011]") {
    auto const pop = std::make_shared<OA::GStandardPSO2011>();
    pop->settings().swarm_size = 40;
    pop->settings().max_iterations = 600;
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: run the full budget so the swarm fully converges
    pop->settings().report_interval = 100000;
    pop->push_back(GFlatSphereT<10>().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GFlatSphereT<10>>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.0); // well below the f = 10 * 9 = 90 start
}

/******************************************************************************/

TEST_CASE("Standard PSO 2011 parameter validation", "[spso2011]") {
    auto pso = std::make_shared<OA::GStandardPSO2011>();

    pso->settings().swarm_size = 25;
    CHECK(pso->settings().swarm_size == 25);
    pso->settings().n_informants = 5;
    CHECK(pso->settings().n_informants == 5);

    // setSettings() refuses values that do not fit, and keeps the settings as they were
    const auto refused = [&pso](auto change) {
        auto s = pso->settings();
        change(s);
        CHECK_THROWS(pso->setSettings(s));
        CHECK(pso->settings().swarm_size == 25);
    };
    refused([](auto &s) { s.swarm_size = 1; });   // need at least 2 particles
    refused([](auto &s) { s.n_informants = 0; }); // need at least 1 informant
}

/******************************************************************************/
