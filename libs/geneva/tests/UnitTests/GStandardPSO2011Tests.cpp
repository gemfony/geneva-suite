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
    // The swarm converges: from the f = 5 * 9 = 45 start below 0.01. A red means that the sampling
    // around the centres of gravity no longer refines. One run counts: measured over 20 runs the
    // largest result was 2.5e-23; the run takes about 0.1 s in a Debug build and stays in the
    // per-commit tests.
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
    CHECK(bestSphere(*best) < 1.e-2);
}

/******************************************************************************/

TEST_CASE("Standard PSO 2011 optimizes a 10-dim flat sphere", "[spso2011]") {
    // As above in ten dimensions (start f = 90, bar 1): measured over 20 runs the largest result
    // was 1.6e-35; about 0.25 s in a Debug build.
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
    CHECK(bestSphere(*best) < 1.0);
}

/******************************************************************************/

TEST_CASE("Standard PSO 2011 contracts the swarm in 30 dimensions", "[spso2011]") {
    // The trial point of a particle is drawn with the uniform radius of the specification, which
    // places it nearer the centre of gravity than the full radius, and the first velocities keep the
    // particles inside the box; together they let the swarm contract also in higher dimension. From
    // the f = 30 * 9 = 270 start the run ends below 1e-6: measured over 10 runs the largest result
    // was 7.8e-26. Guards against the swarm stalling far from the optimum, as it does when every
    // trial point sits at about the full radius (10 such runs ended
    // between f = 18 and f = 26).
    constexpr std::size_t N = 30;
    auto const pop = std::make_shared<OA::GStandardPSO2011>();
    pop->settings().swarm_size = 40;
    pop->settings().max_iterations = 1000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->push_back(GFlatSphereT<N>().clone());
    pop->optimize();

    INFO("best f " << pop->bestGlobalFitness().raw);
    CHECK(pop->bestGlobalFitness().raw < 1.e-6);
}

/******************************************************************************/
