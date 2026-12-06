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
    auto const pop = std::make_shared<OA::GAntColonyOptimization>();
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
    CHECK(bestSphere(*best) < 1.e-2); // far below the f = 5 * 9 = 45 start
}

/******************************************************************************/

TEST_CASE("Ant Colony Optimization optimizes a 10-dim flat sphere", "[acor]") {
    auto const pop = std::make_shared<OA::GAntColonyOptimization>();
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
    CHECK(bestSphere(*best) < 1.0); // well below the f = 10 * 9 = 90 start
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

TEST_CASE("Ant Colony Optimization parameter validation", "[acor]") {
    auto acor = std::make_shared<OA::GAntColonyOptimization>();

    acor->settings().archive_size = 25;
    CHECK(acor->settings().archive_size == 25);
    acor->settings().n_ants = 4;
    CHECK(acor->settings().n_ants == 4);
    acor->settings().q = 0.5;
    CHECK(acor->settings().q == 0.5);
    acor->settings().xi = 0.7;
    CHECK(acor->settings().xi == 0.7);

    // setSettings() refuses values that do not fit, and keeps the settings as they were
    const auto refused = [&acor](auto change) {
        auto s = acor->settings();
        change(s);
        CHECK_THROWS(acor->setSettings(s));
        CHECK(acor->settings().archive_size == 25);
    };
    refused([](auto &s) { s.archive_size = 1; }); // need at least 2 archive members
    refused([](auto &s) { s.n_ants = 0; });       // need at least 1 ant
    refused([](auto &s) { s.q = 0.; });           // q must be > 0
    refused([](auto &s) { s.xi = -1.; });         // xi must be > 0
}

/******************************************************************************/
