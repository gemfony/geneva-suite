/**
 * @file GDirectSwarm.cpp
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
 * directly (Swarm in this case), without going through the GOptimizer class. Usually, GOptimizer
 * is the recommended way and will relieve you from many burdensome tasks you
 * otherwise have to perform. Thus, if you are new to Geneva, we recommend that
 * you start with example simple-optimizer first rather than following what is shown in this file.
 * *****************************************************************************
 */

// Standard header files go here
#include <cmath>

#include <chrono>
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
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Hap;
using namespace Gem::Common;

/******************************************************************************/
/** The program's own options */
struct ProgramOptions {
    ConsumerType c_type = ConsumerType::MULTITHREADED;
    bool client_mode = false;
    std::string ip = "localhost";
    unsigned short port = 10000;
    Gem::Common::SerializationMode ser_mode = Gem::Common::SerializationMode::BINARY;
    std::size_t n_neighborhoods = 5;
    std::size_t n_neighborhood_members = 20;
    double c_personal = 2.;
    double c_neighborhood = 2.;
    double c_global = 1.;
    double c_velocity = 0.4;
    OA::UpdateRule ur = DEFAULT_UPDATE_RULE;
    bool all_random_init = true;
    std::uint16_t n_random_number_threads = 10;
    std::uint16_t n_evaluation_threads = 4;
    std::uint32_t max_iterations = 200;
    std::uint32_t report_iteration = 1;
    long max_minutes = 10;

    /** @brief The options, on the command line and in its help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting("consumer_type", &ProgramOptions::c_type, "The type of consumer to use"),
            setting(
                "client",
                &ProgramOptions::client_mode,
                "Whether to run networked execution in server or client mode."
            ),
            setting("ip", &ProgramOptions::ip, "The ip of the server"),
            setting("port", &ProgramOptions::port, "The port on the server"),
            setting("serialization_mode", &ProgramOptions::ser_mode, "Specifies the serialization"),
            setting(
                "n_neighborhoods",
                &ProgramOptions::n_neighborhoods,
                "The number of neighborhoods in the population"
            ),
            setting(
                "n_neighborhood_members",
                &ProgramOptions::n_neighborhood_members,
                "The default number of members in each neighborhood"
            ),
            setting(
                "c_personal",
                &ProgramOptions::c_personal,
                "A constant to be multiplied with the personal direction vector"
            ),
            setting(
                "c_neighborhood",
                &ProgramOptions::c_neighborhood,
                "A constant to be multiplied with the neighborhood direction vector"
            ),
            setting(
                "c_global",
                &ProgramOptions::c_global,
                "A constant to be multiplied with the global direction vector"
            ),
            setting(
                "c_velocity",
                &ProgramOptions::c_velocity,
                "A constant to be multiplied with the old velocity vector"
            ),
            setting("update_rule", &ProgramOptions::ur, "The update rule of the swarm"),
            setting(
                "all_random_init",
                &ProgramOptions::all_random_init,
                "If set, all individuals will be initialized randomly. If 0, all individuals "
                "in one neighborhood will have the same start value"
            ),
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
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNRandomNumberThreads(options.n_random_number_threads);

    /****************************************************************************/
    // If this is a client in networked mode, we can just start the listener and
    // return when it has finished
    if(options.client_mode && options.c_type == ConsumerType::NETWORKED) {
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

    //! [swarm-direct-setup#1]
    // This smart pointer will hold the different population types
    auto const pop_ptr = std::make_shared<OA::GSwarmAlgorithm>();
    pop_ptr->settings().n_neighborhoods = options.n_neighborhoods;
    pop_ptr->settings().n_neighborhood_members = options.n_neighborhood_members;
    //! [swarm-direct-setup#1]

    // Build and register the ONE process-wide consumer, depending on the requested consumer type.
    // The algorithm submits through it automatically.
    switch(options.c_type) {
    //---------------------------------------------------------------------------
    case ConsumerType::SERIAL: // Serial (single-threaded) execution
        buildConsumer<Genome::GGenome>(GStdThreadConsumerConfig{.n_threads = 1}, consumerModules());
        break;

        //---------------------------------------------------------------------------
    case ConsumerType::MULTITHREADED: // Multi-threaded local execution
        buildConsumer<Genome::GGenome>(
            GStdThreadConsumerConfig{
                .n_threads = static_cast<unsigned int>(options.n_evaluation_threads)
            },
            consumerModules()
        );
        break;

        //---------------------------------------------------------------------------
    case ConsumerType::NETWORKED: // Networked execution (server-side)
        // Build a courtier websocket server via the shared factory; the clients started above
        // connect.
        buildConsumer<Genome::GGenome>(
            GWebsocketConsumerConfig{.port = options.port, .serialization_mode = options.ser_mode},
            consumerModules()
        );
        break;

        //----------------------------------------------------------------------------
    }

    /****************************************************************************/
    // Create a factory for GFunctionIndividual objects. It performs
    // all necessary initial work related to the individual (i.e. the optimization problem)
    Individuals::GFunctionIndividualFactory gfi;

    // Create the first set of parent individuals
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> parent_individuals;

    // Create initial individuals for the population
    if(options.all_random_init) { // Random initialization of all individuals in the population
        for(std::size_t p = 0; p < pop_ptr->configuredPopulationSize(); p++) {
            parent_individuals.push_back(gfi.get_as<Individuals::GFunctionIndividual>());
        }
    }
    else { // Individuals of the same neighborhood start from the same location
        for(std::size_t n = 0; n < options.n_neighborhoods; n++) {
            // Initialize the first individual of the neighborhood
            std::shared_ptr<Individuals::GFunctionIndividual> const function_individual_ptr =
                gfi.get_as<Individuals::GFunctionIndividual>();

            // Now add the required number of clones to the neighborhood
            for(std::size_t p = 1; p < options.n_neighborhood_members; p++) {
                parent_individuals.push_back(
                    function_individual_ptr->clone<Individuals::GFunctionIndividual>()
                );
            }
            parent_individuals.push_back(function_individual_ptr);
        }
    }

    /****************************************************************************/
    // Now we have suitable populations and can fill them with data

    // Add individuals to the population. Many Geneva classes, such as
    // the optimization classes, feature an interface very similar to std::vector.
    for(const auto &parent_individual : parent_individuals) {
        pop_ptr->push_back(parent_individual->clone());
    }

    //! [swarm-direct-setup#2]
    // Specify some general population settings
    pop_ptr->settings().max_iterations = options.max_iterations;
    pop_ptr->settings().max_duration =
        Gem::Common::GHmsDuration{std::chrono::minutes(options.max_minutes)};
    pop_ptr->settings().report_interval = options.report_iteration;
    pop_ptr->settings().c_personal = options.c_personal;
    pop_ptr->settings().c_global = options.c_global;
    pop_ptr->settings().c_neighborhood = options.c_neighborhood;
    pop_ptr->settings().c_velocity = options.c_velocity;
    pop_ptr->settings().update_rule = options.ur;
    //! [swarm-direct-setup#2]

    //! [swarm-direct-setup#3]
    // Do the actual optimization
    pop_ptr->optimize();
    //! [swarm-direct-setup#3]

    /****************************************************************************/
    // Do something with the best individual found
    auto const p = pop_ptr->getBestGlobalIndividual<Individuals::GFunctionIndividual>();

    // Here you can do something with the best individual ("p") found.
    // We simply print its content here, by means of an operator<< implemented
    // in the GFunctionIndividual code.
    std::cout << "Best result found:" << '\n' << p << '\n';

    /****************************************************************************/
    // Terminate
    return 0;
}
