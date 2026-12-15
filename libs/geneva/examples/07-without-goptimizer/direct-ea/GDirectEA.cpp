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
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "courtier/GBaseClientT.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Hap;
using namespace Gem::Common;

/******************************************************************************/
// The parallelization mode selected on the command line, a plain code: 0 = serial,
// 1 = multi-threaded, 2 = networked
constexpr std::uint16_t PM_SERIAL = 0;
constexpr std::uint16_t PM_MULTITHREADED = 1;
constexpr std::uint16_t PM_NETWORKED = 2;

/** The program's own options */
struct ProgramOptions {
    std::uint16_t parallelization_mode = PM_MULTITHREADED;
    bool server_mode = false;
    std::string ip = "localhost";
    unsigned short port = 10000;
    Gem::Common::SerializationMode ser_mode = Gem::Common::SerializationMode::BINARY;
    std::uint16_t n_random_number_threads = 10;
    std::uint16_t n_evaluation_threads = 4;
    std::size_t population_size = 100;
    std::size_t n_parents = 5;
    std::uint32_t max_iterations = 200;
    std::uint32_t report_iteration = 1;
    long max_minutes = 10;
    OA::DuplicationScheme r_scheme = OA::DuplicationScheme::BY_FITNESS;
    OA::SortingMode smode = OA::SortingMode::MU_COMMA_NU_SINGLE;

    /** @brief The options, on the command line and in its help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "parallelization_mode",
                &ProgramOptions::parallelization_mode,
                "Whether to run the optimization in serial (0), multi-threaded (1) or networked "
                "(2) mode"
            ),
            setting(
                "server_mode",
                &ProgramOptions::server_mode,
                "Whether to run networked execution in server or client mode. The option only "
                "has an effect if \"--parallelization_mode=2\". You can either say "
                "\"--server_mode=true\" or just \"--server_mode\"."
            ),
            setting("ip", &ProgramOptions::ip, "The ip of the server"),
            setting("port", &ProgramOptions::port, "The port on the server"),
            setting("serialization_mode", &ProgramOptions::ser_mode, "Specifies the serialization"),
            setting(
                "n_random_number_threads",
                &ProgramOptions::n_random_number_threads,
                "The amount of random number producer threads"
            ),
            setting(
                "n_evaluation_threads",
                &ProgramOptions::n_evaluation_threads,
                "The amount of threads processing individuals simultaneously in multi-threaded mode"
            ),
            setting(
                "population_size",
                &ProgramOptions::population_size,
                "The desired size of the population"
            ),
            setting(
                "n_parents",
                &ProgramOptions::n_parents,
                "The number of parents in the population"
            ),
            setting(
                "max_iterations",
                &ProgramOptions::max_iterations,
                "Maximum number of iterations in the optimization"
            ),
            setting(
                "report_interval",
                &ProgramOptions::report_iteration,
                "The number of iterations after which information should be emitted in the "
                "population"
            ),
            setting(
                "max_minutes",
                &ProgramOptions::max_minutes,
                "The maximum number of minutes the optimization of the population should run"
            ),
            setting(
                "r_scheme",
                &ProgramOptions::r_scheme,
                "The recombination scheme of the evolutionary algorithm"
            ),
            setting(
                "smode",
                &ProgramOptions::smode,
                "The sorting mode of the evolutionary algorithm"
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
// NOLINTNEXTLINE(readability-function-size) -- single example main: CLI parsing, GOptimizer setup and the optimization run all belong to one driver
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    ProgramOptions options;

    /****************************************************************************/
    // Initialization of Geneva
    GGenevaInitializer const gi;

    /****************************************************************************/
    // --update_configs: materialize the configuration files this binary owns, then exit. This
    // direct-OA example drives the algorithm programmatically and never reads an OA config; the only
    // config it owns is the GFunctionIndividual factory's, so constructing that factory and drawing
    // one individual (with GParserBuilder in update-in-place mode) creates/rewrites it canonically.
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
    //! [hap-factory-tuning#2]
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNRandomNumberThreads(options.n_random_number_threads);
    //! [hap-factory-tuning#2]

    /****************************************************************************/
    // If this is a client in networked mode, we can just start the listener and
    // return when it has finished
    if(PM_NETWORKED == options.parallelization_mode && !options.server_mode) {
        // Build the networked client through courtier's function, from Geneva's consumer module.
        // The configuration struct names the consumer and drives both this client and the server
        // below.
        auto const client = buildConsumerClient<Genome::GGenome>(
            GWebsocketConsumerConfig{
                .ip = options.ip,
                .port = options.port,
                .serialization_mode = options.ser_mode,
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
    Individuals::GFunctionIndividualFactory gfi;

    // Create the first set of parent individuals. Initialization of parameters is done randomly.
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> parent_individuals;
    parent_individuals.reserve(options.n_parents);
    for(std::size_t p = 0; p < options.n_parents; p++) {
        parent_individuals.push_back(gfi.get_as<Individuals::GFunctionIndividual>());
    }

    /****************************************************************************/

    // clang-format off
    //! [algo-ea:direct-setup]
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
    for(const auto &ind : parent_individuals) {
        pop_ptr->push_back(ind->clone());
    }

    // The genome carries only structure; how the EA changes it is assembled here, in code: a Gauss
    // adaptor per group of double parameters, with the numbers of the adaption file shipped for
    // GFunctionIndividual (the example simple-optimizer names that file on its command line).
    auto adaption_config = OA::makeAdaptionConfig(*parent_individuals.front());
    for(std::size_t g = 0; g < adaption_config.doubleGroups().size(); ++g) {
        adaption_config.groupDouble(g).gauss(
            {.sigma = 0.025,
             .min_sigma = 0.001,
             .max_sigma = 1.,
             .adapt_adaption_probability = 0.1,
             .min_adaption_probability = 0.05}
        );
    }
    pop_ptr->setAdaptionConfig(adaption_config);
    //! [algo-ea:direct-setup]
    // clang-format on

    // Build and register the ONE process-wide consumer, depending on the parallelisation mode.
    // The algorithm submits through it automatically.
    switch(options.parallelization_mode) {
    //----------------------------------------------------------------------------
    case PM_SERIAL: // Serial (single-threaded) execution
        buildConsumer<Genome::GGenome>(GStdThreadConsumerConfig{.n_threads = 1}, consumerModules());
        break;

        //----------------------------------------------------------------------------
    case PM_MULTITHREADED: // Multi-threaded local execution
        buildConsumer<Genome::GGenome>(
            GStdThreadConsumerConfig{
                .n_threads = static_cast<unsigned int>(options.n_evaluation_threads)
            },
            consumerModules()
        );
        break;

        //----------------------------------------------------------------------------
    case PM_NETWORKED: // Networked execution
        // Build a courtier websocket server via the shared factory; the clients started above
        // (built by buildConsumerClient from the same configuration struct) connect to it.
        buildConsumer<Genome::GGenome>(
            GWebsocketConsumerConfig{.port = options.port, .serialization_mode = options.ser_mode},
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
