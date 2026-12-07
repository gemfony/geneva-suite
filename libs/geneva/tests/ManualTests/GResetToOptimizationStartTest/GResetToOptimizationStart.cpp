/**
 * @file GResetToOptimizationStart.cpp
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

// Standard header files go here
#include <iostream>

// Boost header files go here

// Geneva header files go here
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GFactoryStore.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;

const std::size_t N_RESETS = 3; // The number of runs of each algorithm, each followed by a reset

/**
 * Checks resetToOptimizationStart() of every algorithm given with -a (by default of every registered
 * algorithm): each algorithm runs N_RESETS times, each time on a new individual, and is reset after
 * each run. After a reset the algorithm must hold no individual and must have forgotten its run --
 * the iteration, the evaluations, the stalls and the best fitness. Ends with 1 if one of them is
 * left, so that the next run would start where the last one ended.
 */
int main(int argc, char **argv) {
    return runOptimization(argc, argv, {.optimize = [&](GOptimizer &go) -> int {
                               auto const gfif_ptr =
                                   std::make_shared<Individuals::GFunctionIndividualFactory>();

                               if(go.nAlgorithms() == 0) {
                                   for(auto const &provider : oaFactoryStore()->values()) {
                                       go.addAlgorithm(provider->mnemonic());
                                   }
                               }

                               int result = 0;
                               for(auto const &alg_ptr : go.getRegisteredAlgorithms()) {
                                   for(std::size_t run = 0; run < N_RESETS; run++) {
                                       auto ind =
                                           gfif_ptr->get_as<Individuals::GFunctionIndividual>();
                                       alg_ptr->push_back(ind->clone());
                                       alg_ptr->optimize();
                                       alg_ptr->resetToOptimizationStart();

                                       auto const left = [&](char const *what) {
                                           std::cout << "FAIL: " << alg_ptr->algorithmName()
                                                     << " kept " << what << " after reset "
                                                     << run + 1 << '\n';
                                           result = 1;
                                       };
                                       if(alg_ptr->size() != 0) {
                                           left("its individuals");
                                       }
                                       if(alg_ptr->iteration() != 0) {
                                           left("its iteration");
                                       }
                                       if(alg_ptr->nEvaluations() != 0) {
                                           left("its evaluations");
                                       }
                                       if(alg_ptr->stallCounter() != 0) {
                                           left("its stalls");
                                       }
                                       if(alg_ptr->bestGlobalFitness() != Fitness{}) {
                                           left("its best fitness");
                                       }
                                   }
                               }

                               if(result == 0) {
                                   std::cout << "OK: every reset forgot the run before it" << '\n';
                               }
                               return result;
                           }});
}
