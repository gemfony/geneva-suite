/**
 * @file GDirectEA.cpp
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
 * NOTE: This file shows how to access some of the optimization algorithms
 * directly (EA in this case), without going through the GOptimizer class. Usually, GOptimizer
 * is the recommended way and will relieve you from many burdensome tasks you
 * otherwise have to perform. Thus, if you are new to Geneva, we recommend that
 * you start with example simple-optimizer first rather than following what is shown in this file.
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
#include "courtier/GBaseClientT.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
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

using namespace Gem::Common;

/******************************************************************************/
// Default settings
// The parallelization mode selected on the command line, a plain code: 0 = serial,
// 1 = multi-threaded, 2 = networked
constexpr std::uint16_t PM_SERIAL = 0;
constexpr std::uint16_t PM_MULTITHREADED = 1;
constexpr std::uint16_t PM_NETWORKED = 2;
const std::uint16_t DEFAULTPARALLELIZATIONMODEAP = PM_MULTITHREADED;
const unsigned short DEFAULTPORT = 10000;
const std::string DEFAULTIP = "localhost";
const std::uint16_t DEFAULTNPRODUCERTHREADS = 10;
const Gem::Common::serializationMode DEFAULTSERMODE = Gem::Common::serializationMode::GEM_BINARY;
const std::uint16_t DEFAULTNEVALUATIONTHREADS = 4;
const std::size_t DEFAULTPOPULATIONSIZE06 = 100;
const std::size_t DEFAULTNPARENTS =
    5; // Allow to explore the parameter space from many starting points
const std::uint32_t DEFAULTMAXITERATIONS = 200;
const std::uint32_t DEFAULTREPORTITERATION = 1;
const long DEFAULTMAXMINUTES = 10;
const duplicationScheme DEFAULTRSCHEME = duplicationScheme::VALUEDUPLICATIONSCHEME;
const sortingMode DEFAULTEAAPPSORTINGMODE = sortingMode::MUCOMMANU_SINGLEEVAL;

/******************************************************************************/
/**
 * Parses the command line
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent config-registration block: every GDirectEA CLI option is registered here in sequence
bool parseCommandLine(
    int argc,
    char **argv,
    std::uint16_t &parallelization_mode,
    bool &server_mode,
    std::string &ip,
    unsigned short &port,
    Gem::Common::serializationMode &ser_mode,
    std::uint16_t &n_producer_threads,
    std::uint16_t &n_evaluation_threads,
    std::size_t &population_size,
    std::size_t &n_parents,
    std::uint32_t &max_iterations,
    long &max_minutes,
    std::uint32_t &report_iteration,
    duplicationScheme &r_scheme,
    sortingMode &smode
) {
    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<std::uint16_t>(
        "parallelization_mode,p",
        parallelization_mode,
        DEFAULTPARALLELIZATIONMODEAP,
        "Whether to run the optimization in serial (0), multi-threaded (1) or networked (2) mode"
    );

    gpb.registerCLParameter<bool>(
        "server_mode,s",
        server_mode,
        false // Use client mode, if no server option is specified
        ,
        "Whether to run networked execution in server or client mode. The option only has an "
        "effect if \"--parallelization_mode=2\". You can either say \"--server_mode=true\" or just "
        "\"--server_mode\".",
        GCL_IMPLICIT_ALLOWED // Permit implicit values, so that we can say --server_mode instead of --server_mode=true
        ,
        true // Use server mode, of only -s or --server was specified
    );

    gpb.registerCLParameter<std::string>(std::string("ip"), ip, DEFAULTIP, "The ip of the server");

    gpb.registerCLParameter<unsigned short>("port", port, DEFAULTPORT, "The port on the server");

    gpb.registerCLParameter<Gem::Common::serializationMode>(
        "serialization_mode",
        ser_mode,
        DEFAULTSERMODE,
        "Specifies the serialization"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_producer_threads",
        n_producer_threads,
        DEFAULTNPRODUCERTHREADS,
        "The amount of random number producer threads"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_evaluation_threads",
        n_evaluation_threads,
        DEFAULTNEVALUATIONTHREADS,
        "The amount of threads processing individuals simultaneously in multi-threaded mode"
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

    gpb.registerCLParameter<std::uint32_t>(
        "report_interval",
        report_iteration,
        DEFAULTREPORTITERATION,
        "The number of iterations after which information should be emitted in the population"
    );

    gpb.registerCLParameter<long>(
        "max_minutes",
        max_minutes,
        DEFAULTMAXMINUTES,
        "The maximum number of minutes the optimization of the population should run"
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

    // Parse the command line; false (do not continue) if the help flag was given. The parser
    // will emit an appropriate help message by itself
    return Gem::Common::GCL_HELP_REQUESTED != gpb.parseCommandLine(argc, argv, true /*verbose*/);
}

/******************************************************************************/
/**
 * The main function.
 */
// NOLINTNEXTLINE(readability-function-size) -- single example main: CLI parsing, GOptimizer setup and the optimization run all belong to one driver
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::uint16_t parallelization_mode{};
    bool server_mode = false;
    std::string ip;
    unsigned short port = 0;
    std::uint16_t n_producer_threads = 0;
    std::uint16_t n_evaluation_threads = 0;
    std::size_t population_size = 0;
    std::size_t n_parents = 0;
    std::uint32_t max_iterations = 0;
    long max_minutes = 0;
    std::uint32_t report_iteration = 0;
    duplicationScheme r_scheme = DEFAULTRSCHEME;
    sortingMode smode = DEFAULTEAAPPSORTINGMODE;
    Gem::Common::serializationMode ser_mode = DEFAULTSERMODE;

    /****************************************************************************/
    // Initialization of Geneva
    GenevaInitializer const gi;

    /****************************************************************************/
    // --update_configs: materialize the configuration files this binary owns, then exit. This
    // direct-OA example drives the algorithm programmatically and never reads an OA config; the only
    // config it owns is the GFunctionIndividual factory's, so constructing that factory and drawing
    // one individual (with GParserBuilder in update-in-place mode) creates/rewrites it canonically.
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
           parallelization_mode,
           server_mode,
           ip,
           port,
           ser_mode,
           n_producer_threads,
           n_evaluation_threads,
           population_size,
           n_parents,
           max_iterations,
           max_minutes,
           report_iteration,
           r_scheme,
           smode
       )) {
        return 1;
    }

    /****************************************************************************/
    //! [hap-factory-tuning#2]
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNProducerThreads(n_producer_threads);
    //! [hap-factory-tuning#2]

    /****************************************************************************/
    // If this is a client in networked mode, we can just start the listener and
    // return when it has finished
    if(PM_NETWORKED == parallelization_mode && !server_mode) {
        // Build the networked client through courtier's function, from Geneva's consumer module.
        // The configuration struct names the consumer and drives both this client and the server
        // below.
        auto const client = buildConsumerClient<Genome::GGenome>(
            GWebsocketConsumerConfig{
                .ip = ip,
                .port = port,
                .serializationMode = ser_mode,
            },
            consumerModules()
        );

        // Start the actual processing loop
        client->run();

        return 0;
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

    // clang-format off
    //! [algo-ea:direct-setup]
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
    for(const auto &ind : parent_individuals) {
        pop_ptr->push_back(ind->clone());
    }

    // The genome carries only structure; how the EA changes it is a configuration
    // of its own: a Gauss adaptor on every group, with the numbers tuned for GFunctionIndividual
    // (the library defaults, a self-adapting adaption probability of at least 0.05).
    pop_ptr->setAdaptionConfig(OA::defaultAdaptionConfig(
        *parent_individuals[0],
        {.adapt_adaption_probability = 0.1, .min_adaption_probability = 0.05}
    ));
    //! [algo-ea:direct-setup]
    // clang-format on

    // Build and register the ONE process-wide consumer, depending on the parallelisation mode.
    // The algorithm submits through it automatically.
    switch(parallelization_mode) {
    //----------------------------------------------------------------------------
    case PM_SERIAL: // Serial (single-threaded) execution
        buildConsumer<Genome::GGenome>(GStdThreadConsumerConfig{.nThreads = 1}, consumerModules());
        break;

        //----------------------------------------------------------------------------
    case PM_MULTITHREADED: // Multi-threaded local execution
        buildConsumer<Genome::GGenome>(
            GStdThreadConsumerConfig{.nThreads = static_cast<unsigned int>(n_evaluation_threads)},
            consumerModules()
        );
        break;

        //----------------------------------------------------------------------------
    case PM_NETWORKED: // Networked execution
        // Build a courtier websocket server via the shared factory; the clients started above
        // (built by buildConsumerClient from the same configuration struct) connect to it.
        buildConsumer<Genome::GGenome>(
            GWebsocketConsumerConfig{.port = port, .serializationMode = ser_mode},
            consumerModules()
        );
        break;

        //----------------------------------------------------------------------------
    default: // no consumer here: the algorithm falls back to the process default
        break;

        //----------------------------------------------------------------------------
    }

    /****************************************************************************/
    // Perform the actual optimization
    pop_ptr->optimize();

    // Retrieve the best individual found
    auto const p = pop_ptr->getBestGlobalIndividual<Individuals::GFunctionIndividual>();

    // Here you can do something with the best individual ("p") found.
    // We simply print its content here, by means of an operator<< implemented
    // in the GFunctionIndividual code.
    std::cout << "Best result found:" << '\n' << p << '\n';

    /****************************************************************************/
    // Terminate
    return 0;
}
