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
#include <math.h>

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
    consumerType &cType,
    bool &clientMode,
    std::string &ip,
    unsigned short &port,
    Gem::Common::serializationMode &serMode,
    std::size_t &nNeighborhoods,
    std::size_t &nNeighborhoodMembers,
    double &cPersonal,
    double &cNeighborhood,
    double &cGlobal,
    double &cVelocity,
    updateRule &ur,
    bool &allRandomInit,
    std::uint16_t &nProducerThreads,
    std::uint16_t &nEvaluationThreads,
    std::uint32_t &maxIterations,
    long &maxMinutes,
    std::uint32_t &reportIteration
) {
    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<consumerType>(
        "consumer_type",
        cType,
        DEFAULTCONSUMERTYPE,
        "The type of consumer to use"
    );

    gpb.registerCLParameter<bool>(
        "client,c",
        clientMode,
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
        serMode,
        DEFAULTSERMODE,
        "Specifies the serialization"
    );

    gpb.registerCLParameter<std::size_t>(
        "n_neighborhoods",
        nNeighborhoods,
        DEFAULTNNEIGHBORHOODSAP,
        "The number of neighborhoods in the population"
    );

    gpb.registerCLParameter<std::size_t>(
        "n_neighborhood_members",
        nNeighborhoodMembers,
        DEFAULTNNEIGHBORHOODMEMBERSAP,
        "The default number of members in each neighborhood"
    );

    gpb.registerCLParameter<double>(
        "c_personal",
        cPersonal,
        DEFAULTCPERSONALAP,
        "A constant to be multiplied with the personal direction vector"
    );

    gpb.registerCLParameter<double>(
        "c_neighborhood",
        cNeighborhood,
        DEFAULTCNEIGHBORHOODAP,
        "A constant to be multiplied with the neighborhood direction vector"
    );

    gpb.registerCLParameter<double>(
        "c_global",
        cGlobal,
        DEFAULTCGLOBALAP,
        "A constant to be multiplied with the global direction vector"
    );

    gpb.registerCLParameter<double>(
        "c_velocity",
        cVelocity,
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
        allRandomInit,
        DEFAULTALLRANDOMINIT,
        "If set, all individuals will be initialized randomly. If 0, all individuals in one "
        "neighborhood will have the same start value",
        GCL_IMPLICIT_ALLOWED // Permit implicit values, so that we can say --server instead of --server=true
        ,
        true // Always randomly initialize if set
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_producer_threads",
        nProducerThreads,
        DEFAULTNPRODUCERTHREADS,
        "The amount of random number producer threads"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_evaluation_threads",
        nEvaluationThreads,
        DEFAULTNEVALUATIONTHREADS,
        "The amount of threads processing individuals simultaneously in multi-threaded mode"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "max_iterations",
        maxIterations,
        DEFAULTMAXITERATIONS,
        "Maximum number of iterations in the optimization"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "report_interval",
        reportIteration,
        DEFAULTREPORTITERATION,
        "The number of iterations after which information should be emitted in the population"
    );

    gpb.registerCLParameter<long>(
        "max_minutes",
        maxMinutes,
        DEFAULTMAXMINUTES,
        "The maximum number of minutes the optimization of the population should run"
    );

    // Parse the command line and leave if the help flag was given. The parser
    // will emit an appropriate help message by itself
    if(Gem::Common::GCL_HELP_REQUESTED == gpb.parseCommandLine(argc, argv, true /*verbose*/)) {
        return false; // Do not continue
    }

    return true;
}

/******************************************************************************/
/**
 * The main function.
 */
// NOLINTNEXTLINE(readability-function-size) -- single example main: CLI parsing, GOptimizer setup and the optimization run all belong to one driver
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    consumerType cType;
    bool clientMode = false;
    std::string ip;
    unsigned short port = 0;
    std::uint16_t nProducerThreads = 0;
    std::uint16_t nEvaluationThreads = 0;
    std::uint32_t maxIterations = 0;
    long maxMinutes = 0;
    std::uint32_t reportIteration = 0;
    Gem::Common::serializationMode serMode;
    std::size_t nNeighborhoods = 0;
    std::size_t nNeighborhoodMembers = 0;
    double cPersonal = NAN;
    double cNeighborhood = NAN;
    double cGlobal = NAN;
    double cVelocity = NAN;
    updateRule ur;
    bool allRandomInit = false;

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
           cType,
           clientMode,
           ip,
           port,
           serMode,
           nNeighborhoods,
           nNeighborhoodMembers,
           cPersonal,
           cNeighborhood,
           cGlobal,
           cVelocity,
           ur,
           allRandomInit,
           nProducerThreads,
           nEvaluationThreads,
           maxIterations,
           maxMinutes,
           reportIteration
       )) {
        exit(1);
    }

    /****************************************************************************/
    // Random numbers are our most valuable good. Set the number of threads
    randomFactory()->setNProducerThreads(nProducerThreads);

    /****************************************************************************/
    // If this is a client in networked mode, we can just start the listener and
    // return when it has finished
    if(clientMode && cType == consumerType::NETWORKED) {
        // Build the networked client through courtier's function, from Geneva's consumer module.
        // The configuration struct names the consumer and drives both this client and the server
        // below.
        auto client = buildConsumerClient<Genome::GGenome>(
            GWebsocketConsumerConfig{
                .ip = ip,
                .port = port,
                .serializationMode = serMode,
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
    pop_ptr->settings().n_neighborhoods = nNeighborhoods;
    pop_ptr->settings().n_neighborhood_members = nNeighborhoodMembers;
    //! [swarm-direct-setup#1]

    // Build and register the ONE process-wide consumer, depending on the requested consumer type.
    // The algorithm submits through it automatically.
    switch(cType) {
    //---------------------------------------------------------------------------
    case consumerType::SERIAL: // Serial (single-threaded) execution
        buildConsumer<Genome::GGenome>(GStdThreadConsumerConfig{.nThreads = 1}, consumerModules());
        break;

        //---------------------------------------------------------------------------
    case consumerType::MULTITHREADED: // Multi-threaded local execution
        buildConsumer<Genome::GGenome>(
            GStdThreadConsumerConfig{.nThreads = static_cast<unsigned int>(nEvaluationThreads)},
            consumerModules()
        );
        break;

        //---------------------------------------------------------------------------
    case consumerType::NETWORKED: // Networked execution (server-side)
        // Build a courtier websocket server via the shared factory; the clients started above
        // connect.
        buildConsumer<Genome::GGenome>(
            GWebsocketConsumerConfig{.port = port, .serializationMode = serMode},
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
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> parentIndividuals;

    // Create initial individuals for the population
    if(allRandomInit) { // Random initialization of all individuals in the population
        for(std::size_t p = 0; p < pop_ptr->getDefaultPopulationSize(); p++) {
            parentIndividuals.push_back(gfi.get_as<Individuals::GFunctionIndividual>());
        }
    }
    else { // Individuals of the same neighborhood start from the same location
        for(std::size_t n = 0; n < nNeighborhoods; n++) {
            // Initialize the first individual of the neighborhood
            std::shared_ptr<Individuals::GFunctionIndividual> const functionIndividual_ptr =
                gfi.get_as<Individuals::GFunctionIndividual>();

            // Now add the required number of clones to the neighborhood
            for(std::size_t p = 1; p < nNeighborhoodMembers; p++) {
                parentIndividuals.push_back(
                    functionIndividual_ptr->clone<Individuals::GFunctionIndividual>()
                );
            }
            parentIndividuals.push_back(functionIndividual_ptr);
        }
    }

    /****************************************************************************/
    // Now we have suitable populations and can fill them with data

    // Add individuals to the population. Many Geneva classes, such as
    // the optimization classes, feature an interface very similar to std::vector.
    for(const auto &parentIndividual : parentIndividuals) {
        pop_ptr->push_back(parentIndividual->clone());
    }

    //! [swarm-direct-setup#2]
    // Specify some general population settings
    pop_ptr->settings().max_iterations = maxIterations;
    pop_ptr->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::minutes(maxMinutes)};
    pop_ptr->settings().report_interval = reportIteration;
    pop_ptr->settings().c_personal = cPersonal;
    pop_ptr->settings().c_global = cGlobal;
    pop_ptr->settings().c_neighborhood = cNeighborhood;
    pop_ptr->settings().c_velocity = cVelocity;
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
