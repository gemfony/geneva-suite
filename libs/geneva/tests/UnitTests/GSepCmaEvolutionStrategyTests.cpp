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
 * Tests of the separable CMA evolution strategy through its public interface: how its settings lambda
 * and mu shape the population of a run. The refusal of an invalid initial sigma is checked with its
 * message in GAlgorithmSettingsTests.cpp; the convergence cases are in GOptimizationAlgorithmsTests.cpp.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>

#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

#include "GSphereTestIndividual.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::GFlatSphereT;

namespace {
/// The iterations of a run of evaluationsOfFourIterations()
constexpr std::uint32_t ITERATIONS = 4;

/**
 * @brief The evaluations of a run of four iterations on a 5-dimensional sphere
 * @param lambda The setting lambda @param mu The setting mu @return The number of evaluations
 */
std::uint64_t evaluationsOfFourIterations(std::size_t lambda, std::size_t mu) {
    auto const cma = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    cma->settings().lambda = lambda;
    cma->settings().mu = mu;
    cma->settings().max_iterations = ITERATIONS;
    cma->settings().max_stall_iterations = 0;
    cma->settings().report_interval = 0;
    cma->push_back(GFlatSphereT<5>().clone());
    cma->optimize();
    REQUIRE(cma->iteration() == ITERATIONS);
    return cma->nEvaluations();
}
} // namespace

/******************************************************************************/

TEST_CASE(
    "GSepCmaEvolutionStrategy: lambda sets the offspring of an iteration and is derived when 0",
    "[geneva][sepcma]"
) {
    // Every iteration samples lambda offspring anew. lambda 0 derives the textbook default
    // 4 + floor(3 ln n), 8 for n = 5; a lambda below 4 is raised to 4. mu 0 takes lambda / 2, and a
    // mu above lambda is lowered to lambda -- a run with either must work. A red means that the
    // population size of a run is not the one the settings describe.
    CHECK(evaluationsOfFourIterations(6, 3) == std::uint64_t{ITERATIONS} * 6);
    CHECK(evaluationsOfFourIterations(0, 0) == std::uint64_t{ITERATIONS} * 8);
    CHECK(evaluationsOfFourIterations(2, 1) == std::uint64_t{ITERATIONS} * 4);
    CHECK(evaluationsOfFourIterations(10, 30) == std::uint64_t{ITERATIONS} * 10);
}

/******************************************************************************/
