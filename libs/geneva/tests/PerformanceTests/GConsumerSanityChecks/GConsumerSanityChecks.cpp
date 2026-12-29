/**
 * @file GConsumerSanityChecks.cpp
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
#include <cmath>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>

// Boost header files go here

// Geneva header files go here
#include <geneva/GOptimizer.hpp>

// The individual that should be optimized
#include "common/GCommandLineParser.hpp" // the options without a default
#include "geneva/individuals/GDelayIndividual.hpp"

using namespace Gem::Geneva;

/******************************************************************************/
/**
 * Runs a short evolutionary algorithm over GDelayIndividual, whose evaluations sleep for a configured
 * time, on the consumer the command line or the configuration selects -- the program of the timing
 * measurements of measureIterationTime.sh. As a registered test it fails when the run ends without a
 * processed best individual.
 */
int main(int argc, char **argv) {
    //---------------------------------------------------------------------------
    // We want to add additional command line options

    std::optional<std::string> monitor_timings;

    // The program's own options, in the launcher's command line and help text
    auto const user_options = [&](Gem::Common::GParserBuilder &gpb) {
        gpb.registerCLParameter(
            "monitor_timings",
            monitor_timings,
            "Records the times of all processing steps into the stream of this name (files "
            "<name>.csv and <name>.C in the record directory)",
            std::string("processing_times")
        );
    };

    return runOptimization(
        argc,
        argv,
        {.user_options = user_options, .optimize = [&](GOptimizer &go) -> int {
             //---------------------------------------------------------------------------
             // Read the delay-individual configuration (the individual owns its own config
             // parsing and construction).
             auto const delay_config =
                 Gem::Common::readSettings<Individuals::GDelayIndividual::Config>(
                     Individuals::GDELAYINDIVIDUAL_CONFIG_FILE
                 );
             auto sleep_times = Individuals::GDelayIndividual::parseSleepTimes(delay_config);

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

             // Add a content creator so GOptimizer can generate its own individuals, if necessary
             auto first_ind = Individuals::GDelayIndividual::create(
                 delay_config,
                 Individuals::GDelayIndividual::tupleToTime(sleep_times.at(0))
             );
             go.push_back(std::move(first_ind));

             // GDelay's genome is transport ballast (its VALUES are irrelevant to the timing benchmark), but the EA
             // still mutates + re-evaluates it every generation -- that mutate/evaluate cycle IS the workload being
             // measured; the EA derives a Gauss adaptor with the library defaults from the genome.

             // Add a default optimization algorithm to the GOptimizer object. This is optional.
             // Indeed "ea" is the default setting anyway. However, if you do not like it, you
             // can register another default algorithm here, which will then be used, unless
             // you specify other algorithms on the command line. You can also add a smart
             // pointer to an optimization algorithm here instead of its mnemonic.
             go.registerDefaultAlgorithm("ea");

             // Perform the actual optimization. A run that lost its items, or evaluated none, has
             // no processed best individual
             auto const p = go.optimize().getBestGlobalIndividual<Individuals::GDelayIndividual>();
             if(not p || not p->is_processed()) {
                 std::cout << "FAIL: the run ended without a processed best individual" << '\n';
                 return 1;
             }
             return 0;
         }}
    );
}
