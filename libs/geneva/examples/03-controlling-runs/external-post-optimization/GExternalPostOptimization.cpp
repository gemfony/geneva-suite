/**
 * @file GExternalPostOptimization.cpp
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
#include <cstdlib>
#include <iostream>
#include <memory>
#include <tuple>

// Geneva header files go here
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GExternalPostOptimizer.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;

/** The post-optimizer's settings: --update_configs writes them, --external_post_optimization reads them */
constexpr char POST_OPTIMIZER_CONFIG_FILE[] = "./config/GExternalPostOptimizer.json";

/** The program's own options */
struct ProgramOptions {
    bool external_post_optimization = false; ///< --external_post_optimization

    /** @brief The options, in the launcher's command line and help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(setting(
            "external_post_optimization",
            &ProgramOptions::external_post_optimization,
            "Whether every evaluated individual is improved by a run of an external Geneva "
            "program (this one, by default), as config/GExternalPostOptimizer.json says"
        ));
    }
};

/**
 * The settings of the post-optimizer in this example: the external program is this program,
 * started in the working directory of the process that evaluates (on a client: the client's), on
 * threads, in a run directory into which the entries of ./post-optimization are linked -- its
 * config/ holds a short evolutionary algorithm.
 *
 * @return The settings a missing configuration file is written with
 */
GExternalPostOptimizerSettings exampleDefaults() {
    GExternalPostOptimizerSettings settings;
    settings.program = "./GExternalPostOptimization";
    settings.options = "--consumer threads";
    settings.template_directory = "./post-optimization";
    return settings;
}

/**
 * Evaluates the best individuals of the run once more, here, and compares their fitness with the
 * one they came back with: an individual a client changed must come back with its new parameters,
 * not only with the fitness of the new parameters.
 *
 * @param go The GOptimizer after the run
 * @return Whether every one of them has the fitness it came back with
 */
bool fitnessBelongsToParameters(const GOptimizer &go) {
    bool all_equal = true;
    for(const auto &best : go.getBestGlobalIndividuals<Individuals::GFunctionIndividual>()) {
        auto const again = best->clone<Individuals::GFunctionIndividual>();
        again->clearPostProcessor();
        again->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        again->process();
        if(again->rawFitness(0) != best->rawFitness(0)) {
            std::cerr << "An individual came back with the fitness " << best->rawFitness(0)
                      << ", but its parameters have the fitness " << again->rawFitness(0) << '\n';
            all_equal = false;
        }
    }
    return all_equal;
}

/**
 * The optimization, on the process that submits the work.
 *
 * @param go The GOptimizer of the run
 * @param options The program's own options
 * @return The exit code
 */
int optimize(GOptimizer &go, const ProgramOptions &options) {
    auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>();

    //---------------------------------------------------------------------------
    // The post-optimizer's configuration is no part of GOptimizer's configuration: --update_configs
    // writes it here, GOptimizer the rest
    // clang-format off
    //! [external-post-optimizer]
    if(options.external_post_optimization or Gem::Common::GParserBuilder::updateInPlace()) {
        GExternalPostOptimizer post_optimizer(
            Gem::Common::readSettings(POST_OPTIMIZER_CONFIG_FILE, exampleDefaults())
        );

        // Only the evolutionary algorithm takes changed individuals
        post_optimizer.allowPostProcessingFor("ea");

        // The factory clones it into each individual, with which it travels to a client
        if(options.external_post_optimization) {
            gfi_ptr->registerPostProcessor(post_optimizer);
        }
    }
    //! [external-post-optimizer]
    // clang-format on

    go.registerContentCreator(gfi_ptr);
    go.registerDefaultAlgorithm("ea");

    // The optimization. Started as the external program, the run starts from the individual of
    // --start_individual and writes its best to --best_individual: GOptimizer reads both options.
    auto const p = go.optimize().getBestGlobalIndividual<Individuals::GFunctionIndividual>();
    std::cout << "Best result found:" << '\n' << p << '\n';

    if(not fitnessBelongsToParameters(go)) {
        return EXIT_FAILURE;
    }
    std::cout << "Evaluated again here, the best individuals have the fitness they came back with"
              << '\n';
    return EXIT_SUCCESS;
}

/******************************************************************************/
/**
 * The main function
 */
int main(int argc, char **argv) {
    ProgramOptions options;
    auto const user_options = [&](Gem::Common::GParserBuilder &gpb) {
        Gem::Common::registerCLSettings(gpb, options);
    };

    return runOptimization(
        argc,
        argv,
        {.user_options = user_options,
         .optimize = [&](GOptimizer &go) { return optimize(go, options); }}
    );
}
