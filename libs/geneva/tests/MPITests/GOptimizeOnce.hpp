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
 * @file GOptimizeOnce.hpp
 *
 * @brief The run of the submitter in the MPI tests, which are about the processes, not the search.
 */

#pragma once

#include <memory>

#include "geneva/GOptimizer.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

namespace Gem::Tests {

/**
 * @brief The submitter's part: one iteration of a small population.
 * @param go The GOptimizer of the run
 */
inline void optimizeOnce(Gem::Geneva::GOptimizer &go) {
    const auto factory = std::make_shared<Gem::Geneva::Individuals::GFunctionIndividualFactory>();
    go.registerContentCreator(factory);

    const auto ea = std::make_shared<Gem::Geneva::OptimizationAlgorithms::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 1;
    go.addAlgorithm(ea);
    (void)go.optimize();
}

} // namespace Gem::Tests
