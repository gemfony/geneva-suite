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

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;

const std::size_t NRESETS = 3; // The number of resets performed for each algorithm

/**
 * This manual test checks the functionality of the
 * resetToOptimizationStart() function of optimization algorithms.
 * We simply use the GOptimizer class so we may use its command line
 * parsing ability to retrieve algorithms.
 */
int main(int argc, char **argv) {
    return runOptimization(argc, argv, {.optimize = [&](GOptimizer &go) -> int {
                               //---------------------------------------------------------------------------
                               // Create a factory for GFunctionIndividual objects and perform
                               // any necessary initial work.
                               auto const gfif_ptr =
                                   std::make_shared<Individuals::GFunctionIndividualFactory>();

                               // Check that algorithms were indeed registered and fix, if this was not the case.
                               if(go.getNAlgorithms() == 0) {
                                   GEM_LOGGER << "In GResetToOptimizationStart:" << '\n'
                                              << "No algorithms were registered." << '\n'
                                              << "We will add an Evolutionary Algorithm" << '\n'
                                              << GEM_LOGGING;

                                   go.addAlgorithm("ea");
                               }

                               // Retrieve the registered algorithms
                               auto const algorithms_cnt = go.getRegisteredAlgorithms();

                               std::cout << "Got algorithms_cnt of size " << algorithms_cnt.size()
                                         << '\n';

                               for(auto const &alg_ptr : algorithms_cnt) {
                                   for(std::size_t reset_counter = 0; reset_counter < NRESETS;
                                       reset_counter++) {
                                       auto ind =
                                           gfif_ptr->get_as<Individuals::GFunctionIndividual>();
                                       alg_ptr->push_back(ind->clone());
                                       alg_ptr->optimize();

                                       if(reset_counter < NRESETS) {
                                           alg_ptr->resetToOptimizationStart();
                                           std::cout << "Algorithm was reset" << '\n';
                                       }
                                   }
                               }

                               std::cout << "Done ..." << '\n';
                               return 0;
                           }});
}
