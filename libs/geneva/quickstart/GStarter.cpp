/**
 * @file GStarter.cpp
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
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"

// The individual that should be optimized
#include "GStarterIndividual.hpp"

using namespace Gem::Geneva;

// clang-format off
//! [goptimizer-main-quickstart]
int main(int argc, char **argv) {
    // Geneva on courtier's launcher: the lambda runs on the process that submits work
    return runOptimization(argc, argv, {.produce = [](GOptimizer &go, const auto &) {
        // Add a "pluggable optimization monitor" to GOptimizer. This particular monitor records the
        // solutions it sees into its stream, the file records/all_solutions.csv.
        //! [monitors:register-simple]
        auto const all_solution_logger_ptr = std::make_shared<GAllSolutionFileLogger>();
        // Also record the initial population, prior to optimization
        all_solution_logger_ptr->setPrintInitial();

        go.registerMonitor(all_solution_logger_ptr);
        //! [monitors:register-simple]

        // Create a factory for GStarterIndividual objects and perform
        // any necessary initial work.
        auto const gsif_ptr = std::make_shared<GStarterIndividualFactory>(GSTARTERINDIVIDUALCONFIGFILE);

        // Add a content creator so GOptimizer can generate its own individuals if necessary. How
        // the parameters change is the adapting algorithm's: -a "ea(adaption=../GStarterAdaption.json)"
        // gives it the adaption file of this project (README).
        go.registerContentCreator(gsif_ptr);

        // Perform the actual optimization
        //! [results-harvest]
        auto const best_individual_ptr =
            go.optimize().getBestGlobalIndividual<GStarterIndividual>();

        // Do something with the best result. Here we simply print the result to stdout.
        std::cout << best_individual_ptr << '\n';
        //! [results-harvest]
        return 0;
    }});
}
//! [goptimizer-main-quickstart]
// clang-format on
