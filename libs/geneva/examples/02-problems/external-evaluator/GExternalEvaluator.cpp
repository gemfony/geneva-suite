/**
 * @file GExternalEvaluator.cpp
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
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "geneva/GOptimizer.hpp"

// The individual that should be optimized
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"

using namespace Gem::Geneva;

// The long form of a main(), because the program sets something on courtier's launcher before it
// runs: a choice of consumer made in code.
int main(int argc, char **argv) {
    GOptimizationDescription geneva;
    Gem::Courtier::GLauncherT<Genome::GGenome> launcher(argc, argv, GOPTIMIZERCONFIGFILE);

    // Every evaluation starts the external evaluator program as a process of its own: on the local
    // thread pool at most four of them run at once. A choice made here loses against the command
    // line, option by option: --n_worker_threads sets the threads, --consumer another consumer.
    launcher.setConsumer(Gem::Courtier::GStdThreadConsumerConfig{.nThreads = 4});

    auto const produce = [&geneva] {
        GOptimizer go(geneva);

        // Create a factory for GExternalEvaluatorIndividual objects and perform
        // any necessary initial work.
        auto const geei_ptr = std::make_shared<Individuals::GExternalEvaluatorIndividualFactory>(
            Individuals::GEXTERNALEVALUATORINDIVIDUALCONFIGFILE
        );

        // Add a content creator so GOptimizer can generate its own individuals, if necessary. How the
        // adapting algorithms (EA / SA) change the active variables is given with the algorithm,
        // -a "ea(adaption=GExternalEvaluatorIndividual.json)" (the file Geneva ships, placed beside the
        // program); fixed variables stay un-adapted.
        go.registerContentCreator(geei_ptr);

        // Add a default optimization algorithm to the GOptimizer object
        go.registerDefaultAlgorithm("ea");

        // Perform the actual optimization
        auto const p =
            go.optimize().getBestGlobalIndividual<Individuals::GExternalEvaluatorIndividual>();

        // Extract the best individuals found
        auto const best_inds =
            go.getBestGlobalIndividuals<Individuals::GExternalEvaluatorIndividual>();

        // archive() is a static function of GExternalEvaluatorIndividual; it reads the program and
        // the run id from the archived individuals themselves
        Individuals::GExternalEvaluatorIndividual::archive(best_inds);

        // The factory will, upon its deletion at the end of this function, call the external evaluator with
        // the --finalize switch (via GExternalEvaluatorIndividual::finalize, the factory's teardown hook)

        //---------------------------------------------------------------------------
        return 0;
    };
    return launcher.run(geneva, {.produce = produce});
}
