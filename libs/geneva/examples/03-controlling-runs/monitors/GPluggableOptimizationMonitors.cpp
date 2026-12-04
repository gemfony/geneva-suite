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
#include "common/GCommandLineParser.hpp" // the options without a default
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;

/** The program's own options */
struct ProgramOptions {
    bool printValid = false;                      ///< --valid_only
    bool useRawFitness = false;                   ///< --use_raw_fitness
    std::optional<std::string> monitorSpec;       ///< --monitor_spec
    bool bestOnly = false;                        ///< --best_only
    bool observeBoundaries = false;               ///< --observe_boundaries
    std::optional<std::string> logAll;            ///< --log_all
    std::optional<std::string> monitorNAdaptions; ///< --monitor_adaptions
    std::optional<std::string> logSigma;          ///< --log_sigma
    std::optional<std::string> monitorTimings;    ///< --monitor_timings
    bool addOneOnly = false;                      ///< --add_one_individual_only
    bool printInitial = false;                    ///< --print_initial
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
        &[printValid,
          useRawFitness,
          monitorSpec,
          bestOnly,
          observeBoundaries,
          logAll,
          monitorNAdaptions,
          logSigma,
          monitorTimings,
          addOneOnly,
          printInitial] = options;

    //---------------------------------------------------------------------------
    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>(
        Individuals::GFUNCTIONINDIVIDUALCONFIGFILE
    );

    //---------------------------------------------------------------------------
    // Register pluggable optimization monitors, if requested by the user. Each records into a
    // stream of its own, named by its option: a CSV file, and for most a plot, in the record
    // directory (./records, or --record_dir)

    // Register a progress plotter with the global optimization algorithm factory
    //! [monitors:register-plotter]
    if(monitorSpec) {
        auto const progplot_ptr = std::make_shared<GProgressPlotter>();

        progplot_ptr->setProfileSpec(*monitorSpec);
        progplot_ptr->setObserveBoundaries(observeBoundaries);
        progplot_ptr->setMonitorValidOnly(
            printValid
        ); // Only record valid parameters, when printValid is set to true
        progplot_ptr->setUseRawEvaluation(
            useRawFitness
        ); // Use untransformed evaluation values for logging
        progplot_ptr->setMonitorBestOnly(
            bestOnly
        ); // Whether only the best solutions should be monitored

        // Request printing of png files (upon processing of the .C file with ROOT)
        progplot_ptr->setAddPrintCommand(true);

        go.registerMonitor(progplot_ptr);
    }
    //! [monitors:register-plotter]

    if(logAll) {
        auto const allSolutionLogger_ptr = std::make_shared<GAllSolutionFileLogger>();
        allSolutionLogger_ptr->setStreamName(*logAll);
        allSolutionLogger_ptr->setUseTrueFitness(
            false
        ); // Record the "transformed" fitness, not the "true" value
        allSolutionLogger_ptr->setShowValidity(true); // Indicate, whether this is a valid solution

        if(printInitial) {
            allSolutionLogger_ptr->setPrintInitial();
        }

        go.registerMonitor(allSolutionLogger_ptr);
    }

    if(monitorNAdaptions) {
        auto const nAdaptionsLogger_ptr = std::make_shared<GNAdpationsLogger>();
        nAdaptionsLogger_ptr->setStreamName(*monitorNAdaptions);
        nAdaptionsLogger_ptr->setMonitorBestOnly(false); // Output information for all individuals
        nAdaptionsLogger_ptr->setAddPrintCommand(
            true
        ); // Create a PNG file if Root-file is executed

        go.registerMonitor(nAdaptionsLogger_ptr);
    }

    if(logSigma) {
        auto const sigmaLogger_ptr =
            std::make_shared<GAdaptorPropertyLogger<double>>("GDoubleGaussAdaptor", "sigma");
        sigmaLogger_ptr->setStreamName(*logSigma);

        sigmaLogger_ptr->setMonitorBestOnly(false); // Output information for all individuals
        sigmaLogger_ptr->setAddPrintCommand(true);  // Create a PNG file if Root-file is executed

        go.registerMonitor(sigmaLogger_ptr);
    }

    if(monitorTimings) {
        auto const processingTimesLogger_ptr = std::make_shared<GProcessingTimesLogger>(
            100, // nBins in x-direction
            100  // nBins in y-direction
        );
        processingTimesLogger_ptr->setStreamName(*monitorTimings);
        go.registerMonitor(processingTimesLogger_ptr);
    }

    //---------------------------------------------------------------------------

    // Either add a single individual or take all individuals from the content provider.
    // Adding a single individual is useful for debugging purposes.
    if(addOneOnly) {
        go.push_back(gfi_ptr->get());
    }
    else {
        // Add a content creator so GOptimizer can generate its own individuals, if necessary
        go.registerContentCreator(gfi_ptr);
    }

    // The genome carries only structure; the configured adaptor lives on an OA-owned config the factory
    // authors. Register it for the adapting algorithms (EA / SA): with a single individual there is no
    // content creator they could take it from.
    {
        auto const sample = gfi_ptr->get_as<Individuals::GFunctionIndividual>();
        go.registerAdaptionConfig(gfi_ptr->getAdaptionConfig(*sample));
    }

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
    auto user_options = [&](Gem::Common::GParserBuilder &gpb) {
        gpb.registerCLParameter<bool>(
            "valid_only",
            options.printValid,
            false,
            "Enforces output of valid solutions only",
            Gem::Common::GCL_IMPLICIT_ALLOWED,
            true
        );
        gpb.registerCLParameter<bool>(
            "use_raw_fitness",
            options.useRawFitness,
            false,
            "Plot untransformed fitness value, even if a transformation takes place for the "
            "purpose of optimization",
            Gem::Common::GCL_IMPLICIT_ALLOWED,
            true
        );
        gpb.registerCLParameter(
            "monitor_spec",
            options.monitorSpec,
            "Allows you to specify variables to be monitored like this: \"d(0, -10, 10)\" (a "
            "double, by its index)"
        );
        gpb.registerCLParameter<bool>(
            "best_only",
            options.bestOnly,
            false,
            "Allows you to specify whether only the best solutions should be monitored. This "
            "option only has an effect when --monitor_spec is set.",
            Gem::Common::GCL_IMPLICIT_ALLOWED,
            true
        );
        gpb.registerCLParameter<bool>(
            "observe_boundaries",
            options.observeBoundaries,
            false,
            "Only plot inside of specified boundaries (no effect, when --monitor_spec hasn't been "
            "set)",
            Gem::Common::GCL_IMPLICIT_ALLOWED,
            true
        );
        gpb.registerCLParameter(
            "log_all",
            options.logAll,
            "Records all solutions into the stream of the name given (a CSV file in the record "
            "directory)",
            std::string("all_solutions")
        );
        gpb.registerCLParameter(
            "monitor_adaptions",
            options.monitorNAdaptions,
            "Records the number of adaptions of all individuals over the course of the "
            "optimization into the stream of the name given (a CSV file and a plot in the record "
            "directory). Useful for evolutionary algorithms only.",
            std::string("n_adaptions")
        );
        gpb.registerCLParameter(
            "log_sigma",
            options.logSigma,
            "Records the value of sigma of all adaptors, if GDoubleGaussAdaptors are being used, "
            "into the stream of the name given (a CSV file and a plot in the record directory)",
            std::string("adaptor_properties")
        );
        gpb.registerCLParameter(
            "monitor_timings",
            options.monitorTimings,
            "Records the times of all processing steps into the stream of this name (files "
            "<name>.csv and <name>.C in the record directory)",
            std::string("processing_times")
        );
        gpb.registerCLParameter<bool>(
            "add_one_individual_only",
            options.addOneOnly,
            false,
            "When set, results in a single individual being added to the collection. This may be "
            "useful for debugging",
            Gem::Common::GCL_IMPLICIT_ALLOWED,
            true
        );
        gpb.registerCLParameter<bool>(
            "print_initial",
            options.printInitial,
            false,
            "[with --log_all] When set, forces the printout of the initial population prior to the "
            "optimization",
            Gem::Common::GCL_IMPLICIT_ALLOWED,
            true
        );
    };

    return runOptimization(
        argc,
        argv,
        {.userOptions = user_options,
         .produce = [&](GOptimizer &go, const auto &) { return optimize(go, options); }}
    );
}
