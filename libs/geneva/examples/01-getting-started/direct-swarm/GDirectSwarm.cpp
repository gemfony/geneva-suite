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
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "courtier/GBaseClientT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GenevaInitializer.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Hap;
using namespace Gem::Common;

/******************************************************************************/

const consumerType DEFAULTCONSUMERTYPE = consumerType::MULTITHREADED;
const unsigned short DEFAULTPORT = 10000;
const std::string DEFAULTIP = "localhost";
const std::uint16_t DEFAULTNPRODUCERTHREADS = 10;
const Gem::Common::serializationMode DEFAULTSERMODE = Gem::Common::serializationMode::GEM_BINARY;
const std::uint16_t DEFAULTNEVALUATIONTHREADS = 4;
const std::uint32_t DEFAULTMAXITERATIONS = 200;
const std::uint32_t DEFAULTREPORTITERATION = 1;
const long DEFAULTMAXMINUTES = 10;
const std::size_t DEFAULTNNEIGHBORHOODSAP = 5;
const std::size_t DEFAULTNNEIGHBORHOODMEMBERSAP = 20;
const double DEFAULTCPERSONALAP = 2.;
const double DEFAULTCNEIGHBORHOODAP = 2.;
const double DEFAULTCGLOBALAP = 1.;
const double DEFAULTCVELOCITYAP = 0.4;
const bool DEFAULTALLRANDOMINIT = true;

/******************************************************************************/
/**
 * Parses the command line
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent config-registration block: every GDirectSwarm CLI option is registered here in sequence
bool parseCommandLine(
    int argc,
    char **argv,
    consumerType &c_type,
    bool &client_mode,
    std::string &ip,
    unsigned short &port,
    Gem::Common::serializationMode &ser_mode,
    std::size_t &n_neighborhoods,
    std::size_t &n_neighborhood_members,
    double &c_personal,
    double &c_neighborhood,
    double &c_global,
    double &c_velocity,
    updateRule &ur,
    bool &all_random_init,
    std::uint16_t &n_producer_threads,
    std::uint16_t &n_evaluation_threads,
    std::uint32_t &max_iterations,
    long &max_minutes,
    std::uint32_t &report_iteration
) {
    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<consumerType>(
        "consumer_type",
        c_type,
        DEFAULTCONSUMERTYPE,
        "The type of consumer to use"
    );

    gpb.registerCLParameter<bool>(
        "client,c",
        client_mode,
        false // Use server mode, if no client option is specified
        ,
        "Whether to run networked execution in server or client mode.",
        GCL_IMPLICIT_ALLOWED // Permit implicit values, so that we can say --server instead of --server=true
        ,
        true // Use client mode, of only -c or --client was specified
    );

    gpb.registerCLParameter<std::string>(std::string("ip"), ip, DEFAULTIP, "The ip of the server");

    gpb.registerCLParameter<unsigned short>("port", port, DEFAULTPORT, "The port on the server");

    gpb.registerCLParameter<Gem::Common::serializationMode>(
        "serialization_mode",
        ser_mode,
        DEFAULTSERMODE,
        "Specifies the serialization"
    );

    gpb.registerCLParameter<std::size_t>(
        "n_neighborhoods",
        n_neighborhoods,
        DEFAULTNNEIGHBORHOODSAP,
        "The number of neighborhoods in the population"
    );

    gpb.registerCLParameter<std::size_t>(
        "n_neighborhood_members",
        n_neighborhood_members,
        DEFAULTNNEIGHBORHOODMEMBERSAP,
        "The default number of members in each neighborhood"
    );

    gpb.registerCLParameter<double>(
        "c_personal",
        c_personal,
        DEFAULTCPERSONALAP,
        "A constant to be multiplied with the personal direction vector"
    );

    gpb.registerCLParameter<double>(
        "c_neighborhood",
        c_neighborhood,
        DEFAULTCNEIGHBORHOODAP,
        "A constant to be multiplied with the neighborhood direction vector"
    );

    gpb.registerCLParameter<double>(
        "c_global",
        c_global,
        DEFAULTCGLOBALAP,
        "A constant to be multiplied with the global direction vector"
    );

    gpb.registerCLParameter<double>(
        "c_velocity",
        c_velocity,
        DEFAULTCVELOCITYAP,
        "A constant to be multiplied with the old velocity vector"
    );

    gpb.registerCLParameter<updateRule>(
        "update_rule",
        ur,
        DEFAULTUPDATERULE,
        "The update rule of the swarm"
    );

    gpb.registerCLParameter<bool>(
        "all_random_init",
        all_random_init,
        DEFAULTALLRANDOMINIT,
        "If set, all individuals will be initialized randomly. If 0, all individuals in one "
        "neighborhood will have the same start value",
        GCL_IMPLICIT_ALLOWED // Permit implicit values, so that we can say --server instead of --server=true
        ,
        true // Always randomly initialize if set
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
    consumerType c_type = DEFAULTCONSUMERTYPE;
    bool client_mode = false;
    std::string ip;
    unsigned short port = 0;
    std::uint16_t n_producer_threads = 0;
    std::uint16_t n_evaluation_threads = 0;
    std::uint32_t max_iterations = 0;
    long max_minutes = 0;
    std::uint32_t report_iteration = 0;
    Gem::Common::serializationMode ser_mode = DEFAULTSERMODE;
    std::size_t n_neighborhoods = 0;
    std::size_t n_neighborhood_members = 0;
    double c_personal = NAN;
    double c_neighborhood = NAN;
    double c_global = NAN;
    double c_velocity = NAN;
    updateRule ur = DEFAULTUPDATERULE;
    bool all_random_init = false;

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
           c_type,
           client_mode,
           ip,
           port,
           ser_mode,
           n_neighborhoods,
           n_neighborhood_members,
           c_personal,
           c_neighborhood,
           c_global,
           c_velocity,
           ur,
           all_random_init,
           n_producer_threads,
           n_evaluation_threads,
           max_iterations,
           max_minutes,
           report_iteration
       )) {
        return 1;
    }

    /****************************************************************************/
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNProducerThreads(n_producer_threads);

    /****************************************************************************/
    // If this is a client in networked mode, we can just start the listener and
    // return when it has finished
    if(client_mode && c_type == consumerType::NETWORKED) {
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

    //! [swarm-direct-setup#1]
    // This smart pointer will hold the different population types
    auto const pop_ptr = std::make_shared<OA::GSwarmAlgorithm>();
    pop_ptr->settings().n_neighborhoods = n_neighborhoods;
    pop_ptr->settings().n_neighborhood_members = n_neighborhood_members;
    //! [swarm-direct-setup#1]

    // Build and register the ONE process-wide consumer, depending on the requested consumer type.
    // The algorithm submits through it automatically.
    switch(c_type) {
    //---------------------------------------------------------------------------
    case consumerType::SERIAL: // Serial (single-threaded) execution
        buildConsumer<Genome::GGenome>(GStdThreadConsumerConfig{.nThreads = 1}, consumerModules());
        break;

        //---------------------------------------------------------------------------
    case consumerType::MULTITHREADED: // Multi-threaded local execution
        buildConsumer<Genome::GGenome>(
            GStdThreadConsumerConfig{.nThreads = static_cast<unsigned int>(n_evaluation_threads)},
            consumerModules()
        );
        break;

        //---------------------------------------------------------------------------
    case consumerType::NETWORKED: // Networked execution (server-side)
        // Build a courtier websocket server via the shared factory; the clients started above
        // connect.
        buildConsumer<Genome::GGenome>(
            GWebsocketConsumerConfig{.port = port, .serializationMode = ser_mode},
            consumerModules()
        );
        break;

        //----------------------------------------------------------------------------
    }

    /****************************************************************************/
    // Create a factory for GFunctionIndividual objects. It performs
    // all necessary initial work related to the individual (i.e. the optimization problem)
    Individuals::GFunctionIndividualFactory gfi(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE);

    // Create the first set of parent individuals
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> parent_individuals;

    // Create initial individuals for the population
    if(all_random_init) { // Random initialization of all individuals in the population
        for(std::size_t p = 0; p < pop_ptr->configuredPopulationSize(); p++) {
            parent_individuals.push_back(gfi.get_as<Individuals::GFunctionIndividual>());
        }
    }
    else { // Individuals of the same neighborhood start from the same location
        for(std::size_t n = 0; n < n_neighborhoods; n++) {
            // Initialize the first individual of the neighborhood
            std::shared_ptr<Individuals::GFunctionIndividual> const function_individual_ptr =
                gfi.get_as<Individuals::GFunctionIndividual>();

            // Now add the required number of clones to the neighborhood
            for(std::size_t p = 1; p < n_neighborhood_members; p++) {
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
    pop_ptr->settings().max_iterations = max_iterations;
    pop_ptr->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::minutes(max_minutes)};
    pop_ptr->settings().report_interval = report_iteration;
    pop_ptr->settings().c_personal = c_personal;
    pop_ptr->settings().c_global = c_global;
    pop_ptr->settings().c_neighborhood = c_neighborhood;
    pop_ptr->settings().c_velocity = c_velocity;
    pop_ptr->settings().update_rule = ur;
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
