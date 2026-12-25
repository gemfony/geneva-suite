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
 * Convergence checks for the from-scratch continuous Ant Colony Optimization (ACOR, Socha & Dorigo 2008)
 * algorithm on a flat-genome sphere individual. ACOR is an FP-only archive-based global optimizer that
 * needs no adaption config (it samples new solutions from a ranked archive of elite solutions rather than
 * mutating via adaptors).
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <vector>

#include "geneva/oa/GAntColonyOptimization.hpp"

#include "GSphereTestIndividual.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::bestSphere;
using Gem::Geneva::Tests::GFlatSphereT;

/******************************************************************************/

TEST_CASE("Ant Colony Optimization optimizes a 5-dim flat sphere", "[acor]") {
    // The archive sampling converges: from the f = 5 * 9 = 45 start below 0.01. A red means that
    // the sampling around the ranked archive no longer refines. One run counts: measured over 60
    // runs the largest result was 2.4e-7, so the bar has a margin of more than four orders of
    // magnitude; the run takes about 0.3 s in a Debug build and stays in the per-commit tests.
    auto const pop = std::make_unique<OA::GAntColonyOptimization>();
    pop->settings().archive_size = 50;
    pop->settings().n_ants = 2;
    pop->settings().max_iterations = 2000;
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: run the full budget so the archive fully converges
    pop->settings().report_interval = 100000;
    pop->push_back(GFlatSphereT<5>().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GFlatSphereT<5>>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.e-2);
}

/******************************************************************************/

TEST_CASE("Ant Colony Optimization optimizes a 10-dim flat sphere", "[acor]") {
    // As above in ten dimensions (start f = 90, bar 1): measured over 60 runs the largest result
    // was 1.8e-6; about 0.4 s in a Debug build.
    auto const pop = std::make_unique<OA::GAntColonyOptimization>();
    pop->settings().archive_size = 50;
    pop->settings().n_ants = 2;
    pop->settings().max_iterations = 3000;
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: run the full budget so the archive fully converges
    pop->settings().report_interval = 100000;
    pop->push_back(GFlatSphereT<10>().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GFlatSphereT<10>>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.0);
}

/******************************************************************************/

TEST_CASE("Ant Colony Optimization constructs ten ants per iteration by default", "[acor]") {
    // With the shared stall limit of 20 iterations, ten ants sample 200 points without improvement
    // before a run stops; two ants (40 points) stopped about a third of the runs on a 2-D bowl early,
    // far from its minimum.
    CHECK(OA::GAntColonyOptimizationSettings{}.n_ants == 10);
    CHECK(OA::GAntColonyOptimization().settings().n_ants == 10);
    CHECK(OA::GAntColonyOptimization().settings().max_stall_iterations == 20);
}

/******************************************************************************/

/******************************************************************************/

TEST_CASE("ACO: the best of an iteration is an ant of it", "[oa][aco]") {
    // One ant against an archive of eight: the seeds of the first iteration stay in the population and
    // are mostly better than the ant. Guards against a seed that is reported as the best of a later one.
    for(std::size_t run = 0; run < 20; ++run) {
        Gem::Geneva::OptimizationAlgorithms::GAntColonyOptimization aco;
        aco.settings().archive_size = 8;
        aco.settings().n_ants = 1;
        aco.settings().max_iterations = 3;
        aco.settings().report_interval = 0;
        aco.push_back(std::make_unique<Gem::Geneva::Tests::GFlatSphereT<2>>());
        aco.optimize();
        CHECK(
            aco.getBestIterationIndividual<Gem::Geneva::Tests::GFlatSphereT<2>>()->rawFitness(0) ==
            aco.bestIterationFitness().raw
        );
    }
}
