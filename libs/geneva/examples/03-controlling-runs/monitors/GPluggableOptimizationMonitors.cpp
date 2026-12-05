/**
 * @file GPluggableOptimizationMonitors.cpp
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

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;

/** The program's own options */
struct ProgramOptions {
    bool print_valid = false;                       ///< --valid_only
    bool use_raw_fitness = false;                   ///< --use_raw_fitness
    std::optional<std::string> monitor_spec;        ///< --monitor_spec
    bool best_only = false;                         ///< --best_only
    bool observe_boundaries = false;                ///< --observe_boundaries
    std::optional<std::string> log_all;             ///< --log_all
    std::optional<std::string> monitor_n_adaptions; ///< --monitor_adaptions
    std::optional<std::string> log_sigma;           ///< --log_sigma
    std::optional<std::string> monitor_timings;     ///< --monitor_timings
    bool add_one_only = false;                      ///< --add_one_individual_only
    bool record_initial = false;                    ///< --record_initial

    /** @brief The options, in the launcher's command line and help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "valid_only",
                &ProgramOptions::print_valid,
                "Enforces output of valid solutions only"
            ),
            setting(
                "use_raw_fitness",
                &ProgramOptions::use_raw_fitness,
                "Plot untransformed fitness value, even if a transformation takes place for the "
                "purpose of optimization"
            ),
            setting(
                "monitor_spec",
                &ProgramOptions::monitor_spec,
                "Allows you to specify variables to be monitored like this: \"d(0, -10, 10)\" (a "
                "double, by its index)"
            ),
            setting(
                "best_only",
                &ProgramOptions::best_only,
                "Allows you to specify whether only the best solutions should be monitored. This "
                "option only has an effect when --monitor_spec is set."
            ),
            setting(
                "observe_boundaries",
                &ProgramOptions::observe_boundaries,
                "Only plot inside of specified boundaries (no effect, when --monitor_spec hasn't "
                "been "
                "set)"
            ),
            setting(
                "log_all",
                &ProgramOptions::log_all,
                "Records all solutions into the stream of the name given (a CSV file in the record "
                "directory)"
            )
                .implicitValue("all_solutions"),
            setting(
                "monitor_adaptions",
                &ProgramOptions::monitor_n_adaptions,
                "Records the number of adaptions of all individuals over the course of the "
                "optimization into the stream of the name given (a CSV file and a plot in the "
                "record "
                "directory). Useful for evolutionary algorithms only."
            )
                .implicitValue("n_adaptions"),
            setting(
                "log_sigma",
                &ProgramOptions::log_sigma,
                "Records the value of sigma of all adaptors, if GDoubleGaussAdaptors are being "
                "used, "
                "into the stream of the name given (a CSV file and a plot in the record directory)"
            )
                .implicitValue("adaptor_properties"),
            setting(
                "monitor_timings",
                &ProgramOptions::monitor_timings,
                "Records the times of all processing steps into the stream of this name (files "
                "<name>.csv and <name>.C in the record directory)"
            )
                .implicitValue("processing_times"),
            setting(
                "add_one_individual_only",
                &ProgramOptions::add_one_only,
                "When set, results in a single individual being added to the collection. This may "
                "be "
                "useful for debugging"
            ),
            setting(
                "record_initial",
                &ProgramOptions::record_initial,
                "[with --log_all] When set, the initial population is recorded as well, before the "
                "optimization"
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
// NOLINTNEXTLINE(readability-function-size) -- single example driver: the pluggable monitors the options ask for, and the optimization run
int optimize(GOptimizer &go, const ProgramOptions &options) {
    const auto
        &[print_valid,
          use_raw_fitness,
          monitor_spec,
          best_only,
          observe_boundaries,
          log_all,
          monitor_n_adaptions,
          log_sigma,
          monitor_timings,
          add_one_only,
          record_initial] = options;

    //---------------------------------------------------------------------------
    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>();

    //---------------------------------------------------------------------------
    // Register pluggable optimization monitors, if requested by the user. Each records into a
    // stream of its own, named by its option: a CSV file, and for most a plot, in the record
    // directory (./records, or --record_dir)

    // Register a progress plotter with the global optimization algorithm factory
    //! [monitors:register-plotter]
    if(monitor_spec) {
        auto const progplot_ptr = std::make_shared<GProgressPlotMonitor>();

        progplot_ptr->setProfileSpec(*monitor_spec);
        progplot_ptr->setObserveBoundaries(observe_boundaries);
        progplot_ptr->setMonitorValidOnly(
            print_valid
        ); // Only record valid parameters, when print_valid is set to true
        progplot_ptr->setUseRawEvaluation(
            use_raw_fitness
        ); // Use untransformed evaluation values for logging
        progplot_ptr->setMonitorBestOnly(
            best_only
        ); // Whether only the best solutions should be monitored

        // Request printing of png files (upon processing of the .C file with ROOT)
        progplot_ptr->setAddPrintCommand(true);

        go.registerMonitor(progplot_ptr);
    }
    //! [monitors:register-plotter]

    if(log_all) {
        auto const all_solution_logger_ptr = std::make_shared<GAllSolutionsMonitor>();
        all_solution_logger_ptr->setStreamName(*log_all);
        all_solution_logger_ptr->setUseRawFitness(
            false
        ); // Record the "transformed" fitness, not the raw value
        all_solution_logger_ptr->setShowValidity(
            true
        ); // Indicate, whether this is a valid solution

        if(record_initial) {
            all_solution_logger_ptr->setRecordInitial();
        }

        go.registerMonitor(all_solution_logger_ptr);
    }

    if(monitor_n_adaptions) {
        auto const n_adaptions_logger_ptr = std::make_shared<GNAdaptionsMonitor>();
        n_adaptions_logger_ptr->setStreamName(*monitor_n_adaptions);
        n_adaptions_logger_ptr->setMonitorBestOnly(false); // Output information for all individuals
        n_adaptions_logger_ptr->setAddPrintCommand(
            true
        ); // Create a PNG file if Root-file is executed

        go.registerMonitor(n_adaptions_logger_ptr);
    }

    if(log_sigma) {
        auto const sigma_logger_ptr =
            std::make_shared<GAdaptorPropertyMonitorT<double>>("GDoubleGaussAdaptor", "sigma");
        sigma_logger_ptr->setStreamName(*log_sigma);

        sigma_logger_ptr->setMonitorBestOnly(false); // Output information for all individuals
        sigma_logger_ptr->setAddPrintCommand(true);  // Create a PNG file if Root-file is executed

        go.registerMonitor(sigma_logger_ptr);
    }

    if(monitor_timings) {
        auto const processing_times_logger_ptr = std::make_shared<GProcessingTimesMonitor>(
            100, // nBins in x-direction
            100  // nBins in y-direction
        );
        processing_times_logger_ptr->setStreamName(*monitor_timings);
        go.registerMonitor(processing_times_logger_ptr);
    }

    //---------------------------------------------------------------------------

    // Either add a single individual or take all individuals from the content provider.
    // Adding a single individual is useful for debugging purposes.
    if(add_one_only) {
        go.push_back(gfi_ptr->get());
    }
    else {
        // Add a content creator so GOptimizer can generate its own individuals, if necessary
        go.registerContentCreator(gfi_ptr);
    }

    // How the parameters change is the adapting algorithm's, given with it as its adaption file:
    // -a "ea(adaption=GFunctionIndividual.json)" (the file of Geneva's adaption directory, which the
    // build places beside the program) gives it the numbers tuned for GFunctionIndividual.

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
