/**
 * @file GMPIConsumer.cpp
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

/*
 * *****************************************************************************
 * This example demonstrates how to use the MPI consumer with the geneva library
 * to solve an example optimization problem.
 *
 * Every rank runs this same program and first asks the provider of the consumer "mpi" for its
 * role; with MPI the role follows the rank. The submitter (rank 0) builds the GMPIConsumerT,
 * the process consumer the optimization algorithms submit to. A client (ranks 1-n) builds the
 * MPI client (Gem::Courtier::buildConsumerClient()) and runs it, like a client of the socket
 * consumers; it
 * connects to the master on rank 0. A bystander -- a process that takes no part in the
 * consumer's protocol, which this example does not create -- just returns.
 * The master waits for clients to request work items. If a request arrives it hands a new
 * work item to the client. Once the client has processed the work item it sends it back to
 * the master and simultaneously requests a new work item. At this point the master returns
 * the processed work item to the submitter and provides the client with a new raw work item.
 *
 *
 * This example's basic structure is
 * taken from the example `06_DirectEA`. The example `06_DirectEA` concerning
 * consumers only provides the options of local serial execution, local multicore
 * execution and networked execution using the websocket consumer. As the GMPIConsumerT
 * has another dependency (an MPI library), it has an example of its own.
 * 
 * The example is best started with a runner program like `mpirun` like so:
 * `mpirun -np 4 ./GMPIConsumer
 * 
 * *****************************************************************************
 */

// Standard header files go here
#include <chrono>
#include <cmath>
#include <iostream>
#include <sstream>

// Boost header files go here

// Geneva header files go here
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GRecordLogTarget.hpp"
#include "common/GSettings.hpp"
#include "common/record/GTextSink.hpp"
#include "courtier/GBaseClientT.hpp"
#include "courtier/GCourtierEnums.hpp" // ProcessRole
#include "courtier/GLauncherT.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Hap;
using namespace Gem::Common;

/******************************************************************************/
/** The program's own options */
struct ProgramOptions {
    std::uint16_t n_random_number_threads = 10;
    std::size_t population_size = 100;
    std::size_t n_parents = 5; // Allow to explore the parameter space from many starting points
    std::uint32_t max_iterations = 200;
    long max_minutes = 10;
    std::uint32_t report_iteration = 1;
    OA::DuplicationScheme r_scheme = OA::DuplicationScheme::BY_FITNESS;
    OA::SortingMode smode = OA::SortingMode::MU_COMMA_NU_SINGLE;
    bool log_to_file = false;

    /** @brief The options, on the command line and in its help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using S = ProgramOptions;
        return std::make_tuple(
            setting(
                "n_random_number_threads",
                &S::n_random_number_threads,
                "The amount of random number producer threads"
            ),
            setting("population_size", &S::population_size, "The desired size of the population"),
            setting("n_parents", &S::n_parents, "The number of parents in the population"),
            setting(
                "max_iterations",
                &S::max_iterations,
                "Maximum number of iterations in the optimization"
            ),
            setting(
                "max_minutes",
                &S::max_minutes,
                "The maximum number of minutes the optimization of the population should run"
            ),
            setting(
                "report_interval",
                &S::report_iteration,
                "The number of iterations after which information should be emitted in the "
                "population"
            ),
            setting(
                "r_scheme",
                &S::r_scheme,
                "The recombination scheme of the evolutionary algorithm"
            ),
            setting("smode", &S::smode, "The sorting mode of the evolutionary algorithm"),
            setting(
                "log_to_file",
                &S::log_to_file,
                "Whether the submitter writes its log messages to records/GMPIConsumer.log rather "
                "than "
                "print them to the console"
            )
        );
    }
};

/******************************************************************************/
/**
 * Parses the command line
 *
 * @param argc The number of arguments
 * @param argv The arguments
 * @param options Where the values of the options go
 * @return false if the help was requested (do not continue)
 */
bool parseCommandLine(int argc, char **argv, ProgramOptions &options) {
    Gem::Common::GParserBuilder gpb;
    Gem::Common::registerCLSettings(gpb, options);

    // Parse the command line; false (do not continue) if the help flag was given. The parser
    // will emit an appropriate help message by itself
    return Gem::Common::GCL_HELP_REQUESTED != gpb.parseCommandLine(argc, argv, true /*verbose*/);
}

/******************************************************************************/
/**
 * The main function.
 */
// NOLINTNEXTLINE(readability-function-size) -- example mpi-consumer's main(): a single linear setup script (config parsing, role query, client/submitter branch, MPI-consumer setup, population + adaption-config wiring, run); splitting would scatter tightly sequential one-shot setup steps
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    ProgramOptions options;

    /****************************************************************************/
    // Initialization of Geneva
    GGenevaInitializer const gi;

    /****************************************************************************/
    // --update_configs: materialize the one config this example owns (the GFunctionIndividual factory's)
    // from code defaults, then exit. This runs BEFORE the MPI consumer is built, so no MPI environment
    // (mpirun) is required to refresh the configuration.
    if(Gem::Common::configEmissionRequested(argc, argv)) {
        Gem::Common::beginConfigEmission();
        (void)Individuals::GFunctionIndividualFactory().get();
        Gem::Common::finishConfigEmission();
        return 0;
    }

    /****************************************************************************/
    // Retrieve all necessary configuration data from the command line

    if(!parseCommandLine(argc, argv, options)) {
        return 1;
    }

    /****************************************************************************/
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNRandomNumberThreads(options.n_random_number_threads);

    // Ask for the role of this process: the provider of the consumer comes from Geneva's module
    // "mpi". A client serves work items until the master tells it to stop, then exits; a
    // bystander takes no part. The submitter builds the MPI consumer through courtier's
    // function: the process consumer to submit through.
    const Gem::Courtier::ConsumerSpec spec{.mnemonic = "mpi"};
    switch(Gem::Courtier::consumerProvider<Genome::GGenome>("mpi", consumerModules())
               ->role(spec, false)) {
    case Gem::Courtier::ProcessRole::SUBMITTER:
        break;
    case Gem::Courtier::ProcessRole::CLIENT:
        Gem::Courtier::buildConsumerClient<Genome::GGenome>(spec, consumerModules())->run();
        return 0;
    case Gem::Courtier::ProcessRole::BYSTANDER:
        return 0;
    }
    auto const mpi_consumer =
        Gem::Courtier::buildConsumer<Genome::GGenome>(spec, consumerModules());

    if(options.log_to_file) {
        // The submitter's log messages go to records/GMPIConsumer.log, plain text, rather than to
        // the console. Only the submitter: every process has a recorder of its own, and processes
        // sharing a working directory would back up each other's file.
        //! [arch-common:record-log-target]
        GEM_LOGGER.addLogTarget(
            std::make_shared<GRecordLogTarget>(
                "GMPIConsumer",
                std::vector<std::shared_ptr<Gem::Common::Record::GSink>>{
                    std::make_shared<Gem::Common::Record::GTextSink>()
                }
            )
        );
        //! [arch-common:record-log-target]
    }

    /****************************************************************************/
    // We can now start creating populations. We refer to them through the base class

    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    Individuals::GFunctionIndividualFactory gfi;

    // Create the first set of parent individuals. Initialization of parameters is done randomly.
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> parent_individuals;
    parent_individuals.reserve(options.n_parents);
    for(std::size_t p = 0; p < options.n_parents; p++) {
        parent_individuals.push_back(gfi.get_as<Individuals::GFunctionIndividual>());
    }

    /****************************************************************************/

    // Create an empty population
    auto const pop_ptr = std::make_shared<OA::GEvolutionaryAlgorithm>();

    // General settings
    pop_ptr->settings().population_size = options.population_size;
    pop_ptr->settings().n_parents = options.n_parents;
    pop_ptr->settings().max_iterations = options.max_iterations;
    pop_ptr->settings().max_duration =
        Gem::Common::GHmsDuration{std::chrono::minutes(options.max_minutes)};
    pop_ptr->settings().report_interval = options.report_iteration;
    pop_ptr->settings().recombination_method = options.r_scheme;
    pop_ptr->settings().sorting_mode = options.smode;

    // Add individuals to the population.
    for(const auto &i : parent_individuals) {
        pop_ptr->push_back(i->clone());
    }

    // The genome carries only structure; how the EA changes it is the adaption file shipped for
    // GFunctionIndividual, which the build places beside the program.
    pop_ptr->setAdaptionRules(
        std::make_shared<const OA::GAdaptionRules>("GFunctionIndividual.json")
    );

    // Gem::Courtier::buildConsumer() already registered the MPI master consumer as the process consumer; the
    // algorithm submits through it automatically.

    /****************************************************************************/
    // Perform the actual optimization
    pop_ptr->optimize();

    // Retrieve the best individual found
    auto const p = pop_ptr->getBestGlobalIndividual<Individuals::GFunctionIndividual>();

    // Here you can do something with the best individual ("p") found.
    // We simply print its content here, by means of an operator<< implemented
    // in the GFunctionIndividual code.
    std::cout << "Best result found:" << '\n' << p << '\n';

    return 0;
}
