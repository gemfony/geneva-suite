/**
 * @file GConsumerOverhead.cpp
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
#include <chrono>
#include <cmath>
#include <iostream>
#include <sstream>

// Boost header files go here

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Common;
using namespace Gem::Courtier;

/************************************************************************************************/

// Default settings
const std::uint16_t DEFAULTNPRODUCERTHREADS = 10;
const std::uint16_t DEFAULTNEVALUATIONTHREADS = 4;
const std::size_t DEFAULTNPARENTS =
    5; // Allow to explore the parameter space from many starting points
const std::uint32_t DEFAULTMAXITERATIONS = 2000;
const long DEFAULTMAXMINUTES = 10;
const std::uint32_t DEFAULTREPORTITERATION = 1;
const duplicationScheme DEFAULTRSCHEME = duplicationScheme::VALUEDUPLICATIONSCHEME;
// The parallelization mode selected on the command line: 0 = serial, 1 = multi-threaded
constexpr std::uint16_t PM_SERIAL = 0;
constexpr std::uint16_t PM_MULTITHREADED = 1;
const std::uint16_t DEFAULTPARALLELIZATIONMODE = PM_MULTITHREADED;
const sortingMode DEFAULTSORTINGSCHEME = sortingMode::MUPLUSNU_SINGLEEVAL;
const std::size_t DEFAULTPARDIM = 100;
const double DEFAULTMINVAR = -10.;
const double DEFAULTMAXVAR = 10.;
const std::uint16_t DEFAULTEVALFUNCTION = 0;
const double DEFAULTGDAADPROB = 1.0;

/************************************************************************************************/
/**
 * A function that parses the command line for all required parameters
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent config-registration block: every benchmark CLI option is registered here in sequence
bool parseCommandLine(
    int argc,
    char **argv,
    std::uint16_t &parallelization_mode,
    std::uint16_t &n_producer_threads,
    std::uint16_t &n_evaluation_threads,
    std::size_t &population_size,
    std::size_t &n_parents,
    std::uint32_t &max_iterations,
    long &max_minutes,
    std::uint32_t &report_iteration,
    duplicationScheme &r_scheme,
    sortingMode &smode,
    double &ad_prob,
    std::uint32_t &adaption_threshold,
    double &sigma,
    Gem::Common::GNumberOrAuto &sigma_sigma,
    double &min_sigma,
    double &max_sigma,
    std::size_t &par_dim,
    double &min_var,
    double &max_var,
    Individuals::solverFunction &df
) {
    std::uint16_t eval_function = 0;

    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<std::uint16_t>(
        "parallelization_mode,p",
        parallelization_mode,
        DEFAULTPARALLELIZATIONMODE,
        "Whether to run this optimization in serial mode (0) or multi-threaded (1)"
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
        "The amount of threads processing individuals simultaneously"
    );

    gpb.registerCLParameter<std::size_t>(
        "population_size",
        population_size,
        DEFAULTPOPULATIONSIZE,
        "The size of the super-population"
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
        "Maximum number of iterations in the population"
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
        "The number of iterations after which information should be emitted in the super-population"
    );

    gpb.registerCLParameter<duplicationScheme>(
        "r_scheme",
        r_scheme,
        DEFAULTRSCHEME,
        "The recombination scheme for the super-population"
    );

    gpb.registerCLParameter<sortingMode>(
        "sorting_scheme,o",
        smode,
        DEFAULTSORTINGSCHEME,
        "The sorting mode of the super-population"
    );

    gpb.registerCLParameter<double>(
        "ad_prob",
        ad_prob,
        DEFAULTGDAADPROB,
        "Specifies the likelihood for adaptions to be actually carried out"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "adaption_threshold",
        adaption_threshold,
        DEFAULTADAPTIONTHRESHOLD,
        "Number of calls to adapt() after which adaption parameters should be modified"
    );

    gpb.registerCLParameter<double>(
        "sigma",
        sigma,
        DEFAULTSIGMA,
        "The width of the gaussian used for the adaption of double values"
    );

    gpb.registerCLParameter<Gem::Common::GNumberOrAuto>(
        "sigma_sigma",
        sigma_sigma,
        Gem::Common::automatic,
        "The adaption rate of sigma: a number, or \"auto\" (chosen by the algorithm)"
    );

    gpb.registerCLParameter<double>(
        "min_sigma",
        min_sigma,
        DEFAULTMINSIGMA,
        "The minimum allowed value for sigma"
    );

    gpb.registerCLParameter<double>(
        "max_sigma",
        max_sigma,
        DEFAULTMAXSIGMA,
        "The maximum allowed value for sigma"
    );

    gpb.registerCLParameter<std::size_t>(
        "par_dim",
        par_dim,
        DEFAULTPARDIM,
        "The amount of variables in the parabola"
    );

    gpb.registerCLParameter<double>(
        "min_var",
        min_var,
        DEFAULTMINVAR,
        "The lower boundary for all variables"
    );

    gpb.registerCLParameter<double>(
        "max_var",
        max_var,
        DEFAULTMAXVAR,
        "The upper boundary for all variables"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "eval_function",
        eval_function,
        DEFAULTEVALFUNCTION,
        "The id of the evaluation function"
    );

    // Parse the command line and leave if the help flag was given. The parser
    // will emit an appropriate help message by itself
    if(Gem::Common::GCL_HELP_REQUESTED == gpb.parseCommandLine(argc, argv, true /*verbose*/)) {
        return false; // Do not continue
    }

    // Check the parsed values
    if(parallelization_mode > PM_MULTITHREADED) {
        std::cout << "Error: Invalid parallelization mode: " << parallelization_mode << '\n';
        return false;
    }

    // Check the number of parents in the super-population
    if(2 * n_parents > population_size) {
        GEM_LOGGER << "Error: Invalid number of parents inpopulation" << '\n'
                   << "nParents       = " << n_parents << '\n'
                   << "populationSize = " << population_size << '\n'
                   << GEM_WARNING;

        return false;
    }

    // Assign the demo function
    if(eval_function > static_cast<std::uint16_t>(Individuals::MAXDEMOFUNCTION)) {
        std::cout << "Error: Invalid evaluation function: " << eval_function << '\n';
        return false;
    }
    df = static_cast<Individuals::solverFunction>(eval_function);

    return true;
}

/************************************************************************************************/
/**
 * The main function.
 */
// NOLINTNEXTLINE(readability-function-size) -- single benchmark main: config setup, consumer registration, workload construction and measurement all belong to one run
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    // --update_configs: materialize the one config this benchmark owns (the GFunctionIndividual
    // factory's) from code defaults, then exit without running the benchmark.
    if(Gem::Common::configEmissionRequested(argc, argv)) {
        Gem::Common::beginConfigEmission();
        Individuals::GFunctionIndividualFactory(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE).get();
        Gem::Common::finishConfigEmission();
        return 0;
    }

    std::uint16_t parallelization_mode{};
    std::uint16_t n_producer_threads = 0;
    std::uint16_t n_evaluation_threads = 0;
    std::size_t population_size = 0;
    std::size_t n_parents = 0;
    std::uint32_t max_iterations = 0;
    long max_minutes = 0;
    std::uint32_t report_iteration = 0;
    duplicationScheme r_scheme = DEFAULTRSCHEME;
    std::size_t par_dim = 0;
    double min_var = NAN;
    double max_var = NAN;
    sortingMode smode = DEFAULTSORTINGSCHEME;
    Individuals::solverFunction df = Individuals::solverFunction::PARABOLA;
    std::uint32_t adaption_threshold = 0;
    double sigma = NAN;
    Gem::Common::GNumberOrAuto sigma_sigma;
    double min_sigma = NAN;
    double max_sigma = NAN;
    double ad_prob = NAN;

    // Parse the command line
    if(!parseCommandLine(
           argc,
           argv,
           parallelization_mode,
           n_producer_threads,
           n_evaluation_threads,
           population_size,
           n_parents,
           max_iterations,
           max_minutes,
           report_iteration,
           r_scheme,
           smode,
           ad_prob,
           adaption_threshold,
           sigma,
           sigma_sigma,
           min_sigma,
           max_sigma,
           par_dim,
           min_var,
           max_var,
           df
       )) {
        return 0;
    }

    // Random numbers are our most valuable good. Set the number of threads
    Gem::Hap::randomFactory()->setNProducerThreads(n_producer_threads);

    //***************************************************************************
    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    Individuals::GFunctionIndividualFactory gfi(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE);

    // Create the first set of parent individuals. Initialization of parameters is done randomly.
    std::vector<std::shared_ptr<Genome::GGenome>> parent_individuals;
    for(std::size_t p = 0; p < n_parents; p++) {
        std::shared_ptr<Genome::GGenome> const function_individual_ptr = gfi.get();

        // Give the individual a genome of `parDim` unbounded doubles in [minVar, maxVar[, sharing one
        // Gauss adaptor. This replaces the factory-produced genome with the benchmark's
        // command-line geometry.
        Genome::GGenomeBuilder b;
        b.addDoubles(
            par_dim,
            Genome::Unbounded{.init_range = {min_var, max_var}}
        ); // structure only; the adaptor lives on the OA config
        dynamic_cast<Genome::GGenome &>(*function_individual_ptr).setGenome(b.build());

        parent_individuals.push_back(function_individual_ptr);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // We can now start creating populations. Executors are registered for different execution modes

    auto const pop_ptr = std::make_shared<OA::GEvolutionaryAlgorithm>();

    // Both modes are local: build and register the ONE process-wide consumer, stc with one thread
    // (serial) or with nEvaluationThreads (multi-threaded).
    {
        GStdThreadConsumerConfig config;
        switch(parallelization_mode) {
        case PM_SERIAL: // Serial (single-threaded) execution
            std::cout << "Using serial execution." << '\n';
            config.nThreads = 1;
            break;

        case PM_MULTITHREADED: // Multi-threaded local execution
            std::cout << "Using plain multi-threaded execution." << '\n';
            config.nThreads = static_cast<unsigned int>(n_evaluation_threads);
            break;

        default: // parseCommandLine() accepts no other mode
            std::cout << "Error: Invalid parallelization mode: " << parallelization_mode << '\n';
            return 1;
        }
        Gem::Courtier::buildConsumer<Genome::GGenome>(config, Gem::Geneva::consumerModules());
    }

    // Add individuals to the population
    for(std::size_t p = 0; p < n_parents; p++) {
        pop_ptr->push_back(parent_individuals[p]->clone());
    }

    // The EA's Gauss adaptor is part of the algorithm's adaption config (authored here from the
    // shared genome geometry), not of the genome layout. Hand it to the population.
    {
        const auto &flat0 = dynamic_cast<const Genome::GGenome &>(*parent_individuals[0]);
        auto const cfg = OA::makeAdaptionConfig(flat0);
        cfg->groupDouble(0).gauss(
            {.sigma = sigma,
             .sigma_sigma = sigma_sigma,
             .min_sigma = min_sigma,
             .max_sigma = max_sigma,
             .adaption_probability = ad_prob,
             .adapt_adaption_probability = 0.,
             .adaption_threshold = adaption_threshold}
        );
        pop_ptr->setAdaptionConfig(cfg);
    }

    // Specify some general population settings
    pop_ptr->settings().population_size = population_size;
    pop_ptr->settings().n_parents = n_parents;
    pop_ptr->settings().max_iterations = max_iterations;
    pop_ptr->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::minutes(max_minutes)};
    pop_ptr->settings().report_interval = report_iteration;
    pop_ptr->settings().recombination_method = r_scheme;
    pop_ptr->settings().sorting_mode = smode;

    // Do the actual optimization
    pop_ptr->optimize();

    // Terminate
    return 0;
}
