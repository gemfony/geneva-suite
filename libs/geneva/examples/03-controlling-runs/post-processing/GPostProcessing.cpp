/**
 * @file GPostProcessing.cpp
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
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GSettings.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "geneva/oa/GPostProcessorT.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

using namespace Gem::Geneva;

/** The post-optimizer's configuration: --update_configs writes it, the post-optimizer reads it */
constexpr char POST_OPTIMIZER_CONFIG_FILE[] = "./config/GPostEvolutionaryAlgorithm.json";

/** The program's own options */
struct ProgramOptions {
    std::optional<std::string> monitor_timings; ///< --monitor_timings
    bool use_post_processor = false;            ///< --use_post_processor

    /** @brief The options, in the launcher's command line and help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "monitor_timings",
                &ProgramOptions::monitor_timings,
                "Records the times of all processing steps into the stream of this name (files "
                "<name>.csv and <name>.C in the record directory)"
            )
                .implicitValue("processing_times"),
            setting(
                "use_post_processor",
                &ProgramOptions::use_post_processor,
                "Whether or not to post-process individuals (using evolutionary algorithms in this "
                "example)"
            )
        );
    }
};

/**
 * The optimization, on the process that submits the work.
 *
 * @param go The GOptimizer of the run
 * @param options The program's own options
 * @return The exit code
 */
int optimize(GOptimizer &go, const ProgramOptions &options) {
    const auto &[monitor_timings, use_post_processor] = options;

    //---------------------------------------------------------------------------
    // --update_configs: the post-optimizer's configuration (GPostEvolutionaryAlgorithm.json) is a standard
    // evolutionary-algorithm config read by GEvolutionaryAlgorithmPostOptimizer. It is not part of
    // GOptimizer's owned config set and is built only when --use_post_processor is given, so a config
    // refresh would miss it. Materialize it here from its factory defaults; GOptimizer refreshes
    // the rest and exits when optimize() runs below.
    if(Gem::Common::GParserBuilder::updateInPlace()) {
        OptimizationAlgorithms::GOptimizationAlgorithmFactoryT<
            OptimizationAlgorithms::GEvolutionaryAlgorithm>(POST_OPTIMIZER_CONFIG_FILE)
            .get<OptimizationAlgorithms::GOptimizationAlgorithmBase>();
    }

    //---------------------------------------------------------------------------
    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>();

    //---------------------------------------------------------------------------
    // Register a post-processor, if this was requested by the user
    // clang-format off
    //! [results-postprocessor]
    if(use_post_processor) {
        GEvolutionaryAlgorithmPostOptimizer ea_post_optimizer(POST_OPTIMIZER_CONFIG_FILE);

        // Make sure only evolutionary algorithms may perform postprocessing
        ea_post_optimizer.allowPostProcessingFor("ea");

        // Make the post-processor known to the factory (it clones it into each individual)
        gfi_ptr->registerPostProcessor(ea_post_optimizer);
    }
    //! [results-postprocessor]
    // clang-format on

    //---------------------------------------------------------------------------
    // Register pluggable optimization monitors, if requested by the user
    // See example monitors for more monitors

    if(monitor_timings) {
        // The times go into the stream named by the option (a CSV file and a plot in the record
        // directory, --record_dir)
        auto const processing_times_logger_ptr = std::make_shared<GProcessingTimesMonitor>(
            100, // nBins in x-direction
            100  // nBins in y-direction
        );
        processing_times_logger_ptr->setStreamName(*monitor_timings);
        go.registerMonitor(processing_times_logger_ptr);
    }

    //---------------------------------------------------------------------------

    // Add a content creator so GOptimizer can generate its own individuals, if necessary. How the
    // adapting algorithms (EA / SA) change them is given with the algorithm as its adaption file,
    // e.g. -a "ea(adaption=GFunctionIndividual.json)" (the file Geneva ships, placed beside the program)
    go.registerContentCreator(gfi_ptr);

    // Add a default optimization algorithm to the GOptimizer object. This is optional.
    // Indeed "ea" is the default setting anyway. However, if you do not like it, you
    // can register another default algorithm here, which will then be used, unless
    // you specify other algorithms on the command line. You can also add a smart
    // pointer to an optimization algorithm here instead of its mnemonic.
    go.registerDefaultAlgorithm("ea");

    // Perform the actual optimization
    auto const p = go.optimize().getBestGlobalIndividual<Individuals::GFunctionIndividual>();

    // Here you can do something with the best individual ("p") found.
    // We simply print its content here, by means of an operator<< implemented
    // in the GFunctionIndividual code.
    std::cout << "Best result found:" << '\n' << p << '\n';
    return 0;
}

/******************************************************************************/

/******************************************************************************/
/**
 * The main function
 */
int main(int argc, char **argv) {
    //---------------------------------------------------------------------------
    // The program's own options, in the launcher's command line and help text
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
