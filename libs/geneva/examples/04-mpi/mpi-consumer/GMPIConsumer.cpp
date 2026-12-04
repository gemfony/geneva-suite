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
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GRecordLogTarget.hpp"
#include "common/record/GTextSink.hpp"
#include "courtier/GBaseClientT.hpp"
#include "courtier/GCourtierEnums.hpp" // processRole
#include "courtier/GLauncherT.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GenevaInitializer.hpp"
#include "geneva/oa/GAdaption.hpp" // defaultAdaptionConfig()
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Hap;
using namespace Gem::Common;

/******************************************************************************/
// Default settings
const std::uint16_t DEFAULTNPRODUCERTHREADS = 10;
const std::size_t DEFAULTPOPULATIONSIZE06 = 100;
const std::size_t DEFAULTNPARENTS =
    5; // Allow to explore the parameter space from many starting points
const std::uint32_t DEFAULTMAXITERATIONS = 200;
const long DEFAULTMAXMINUTES = 10;
const std::uint32_t DEFAULTREPORTITERATION = 1;
const duplicationScheme DEFAULTRSCHEME = duplicationScheme::VALUEDUPLICATIONSCHEME;
const sortingMode DEFAULTEAAPPSORTINGMODE = sortingMode::MUCOMMANU_SINGLEEVAL;
const bool DEFAULTLOGTOFILE = false;

/******************************************************************************/
/**
 * Parses the command line
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent CLI-option registration sweep for example mpi-consumer; splitting would scatter the option list
bool parseCommandLine(
    int argc,
    char **argv,
    std::uint16_t &n_producer_threads,
    std::size_t &population_size,
    std::size_t &n_parents,
    std::uint32_t &max_iterations,
    long &max_minutes,
    std::uint32_t &report_iteration,
    duplicationScheme &r_scheme,
    sortingMode &smode,
    bool &log_to_file
) {
    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<std::uint16_t>(
        "n_producer_threads",
        n_producer_threads,
        DEFAULTNPRODUCERTHREADS,
        "The amount of random number producer threads"
    );

    gpb.registerCLParameter<std::size_t>(
        "population_size",
        population_size,
        DEFAULTPOPULATIONSIZE06,
        "The desired size of the population"
    );

    gpb.registerCLParameter<std::size_t>(
        "n_parents",
        n_parents,
        DEFAULTNPARENTS,
        "The number of parents in the population"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "max_iterations",
        max_iterations,
        DEFAULTMAXITERATIONS,
        "Maximum number of iterations in the optimization"
    );

    gpb.registerCLParameter<long>(
        "max_minutes",
        max_minutes,
        DEFAULTMAXMINUTES,
        "The maximum number of minutes the optimization of the population should run"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "report_interval",
        report_iteration,
        DEFAULTREPORTITERATION,
        "The number of iterations after which information should be emitted in the population"
    );

    gpb.registerCLParameter<duplicationScheme>(
        "r_scheme",
        r_scheme,
        DEFAULTRSCHEME,
        "The recombination scheme of the evolutionary algorithm"
    );

    gpb.registerCLParameter<sortingMode>(
        "smode",
        smode,
        DEFAULTEAAPPSORTINGMODE,
        "The sorting mode of the evolutionary algorithm"
    );

    gpb.registerCLParameter<bool>(
        "log_to_file",
        log_to_file,
        DEFAULTLOGTOFILE,
        "Whether the submitter writes its log messages to records/GMPIConsumer.log rather than "
        "print them to the console"
    );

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
    std::uint16_t n_producer_threads = 0;
    std::size_t population_size = 0;
    std::size_t n_parents = 0;
    std::uint32_t max_iterations = 0;
    long max_minutes = 0;
    std::uint32_t report_iteration = 0;
    duplicationScheme r_scheme = DEFAULTRSCHEME;
    sortingMode smode = DEFAULTEAAPPSORTINGMODE;
    bool log_to_file = false;

    /****************************************************************************/
    // Initialization of Geneva
    GenevaInitializer const gi;

    /****************************************************************************/
    // --update_configs: materialize the one config this example owns (the GFunctionIndividual factory's)
    // from code defaults, then exit. This runs BEFORE the MPI consumer is built, so no MPI environment
    // (mpirun) is required to refresh the configuration.
    if(Gem::Common::configEmissionRequested(argc, argv)) {
        Gem::Common::beginConfigEmission();
        Individuals::GFunctionIndividualFactory(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE).get();
        Gem::Common::finishConfigEmission();
        return 0;
    }

    /****************************************************************************/
    // Retrieve all necessary configuration data from the command line

    if(!parseCommandLine(
           argc,
           argv,
           n_producer_threads,
           population_size,
           n_parents,
           max_iterations,
           max_minutes,
           report_iteration,
           r_scheme,
           smode,
           log_to_file
       )) {
        return 1;
    }

    /****************************************************************************/
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNProducerThreads(n_producer_threads);

    // Ask for the role of this process: the provider of the consumer comes from Geneva's module
    // "mpi". A client serves work items until the master tells it to stop, then exits; a
    // bystander takes no part. The submitter builds the MPI consumer through courtier's
    // function: the process consumer to submit through.
    const Gem::Courtier::ConsumerSpec spec{.mnemonic = "mpi"};
    switch(Gem::Courtier::consumerProvider<Genome::GGenome>("mpi", consumerModules())
               ->role(spec, false)) {
    case Gem::Courtier::processRole::SUBMITTER:
        break;
    case Gem::Courtier::processRole::CLIENT:
        Gem::Courtier::buildConsumerClient<Genome::GGenome>(spec, consumerModules())->run();
        return 0;
    case Gem::Courtier::processRole::BYSTANDER:
        return 0;
    }
    auto const mpi_consumer =
        Gem::Courtier::buildConsumer<Genome::GGenome>(spec, consumerModules());

    if(log_to_file) {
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
    Individuals::GFunctionIndividualFactory gfi(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE);

    // Create the first set of parent individuals. Initialization of parameters is done randomly.
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> parent_individuals;
    parent_individuals.reserve(n_parents);
    for(std::size_t p = 0; p < n_parents; p++) {
        parent_individuals.push_back(gfi.get_as<Individuals::GFunctionIndividual>());
    }

    /****************************************************************************/

    // Create an empty population
    auto const pop_ptr = std::make_shared<OA::GEvolutionaryAlgorithm>();

    // General settings
    pop_ptr->settings().population_size = population_size;
    pop_ptr->settings().n_parents = n_parents;
    pop_ptr->settings().max_iterations = max_iterations;
    pop_ptr->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::minutes(max_minutes)};
    pop_ptr->settings().report_interval = report_iteration;
    pop_ptr->settings().recombination_method = r_scheme;
    pop_ptr->settings().sorting_mode = smode;

    // Add individuals to the population.
    for(const auto &i : parent_individuals) {
        pop_ptr->push_back(i->clone());
    }

    // The genome carries only structure; how the EA changes it is a configuration of its own: a
    // Gauss adaptor on every group, with the numbers tuned for GFunctionIndividual (the library
    // defaults, a self-adapting adaption probability of at least 0.05).
    pop_ptr->setAdaptionConfig(
        OA::defaultAdaptionConfig(
            *parent_individuals[0],
            {.adapt_adaption_probability = 0.1, .min_adaption_probability = 0.05}
        )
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
