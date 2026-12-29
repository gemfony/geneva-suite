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
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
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
const std::uint16_t DEFAULT_N_PRODUCER_THREADS = 10;
const OA::ParentChoice DEFAULT_PARENT_CHOICE = OA::ParentChoice::BY_RANK;
// The parallelization mode selected on the command line: 0 = serial, 1 = multi-threaded
constexpr std::uint16_t PM_SERIAL = 0;
constexpr std::uint16_t PM_MULTITHREADED = 1;
const OA::SortingMode DEFAULT_SORTING_SCHEME = OA::SortingMode::MU_PLUS_NU_SINGLE;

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
    OA::ParentChoice &parent_choice,
    OA::SortingMode &smode,
    double &ad_prob,
    std::uint32_t &sigma_adaption_interval,
    double &sigma,
    Gem::Common::GNumberOrAuto &sigma_sigma,
    double &min_sigma,
    double &max_sigma,
    std::size_t &par_dim,
    double &min_var,
    double &max_var,
    Individuals::SolverFunction &df
) {
    std::uint16_t eval_function = 0;

    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<std::uint16_t>(
        "parallelization_mode,p",
        parallelization_mode,
        PM_MULTITHREADED,
        "Whether to run this optimization in serial mode (0) or multi-threaded (1)"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_random_number_threads",
        n_producer_threads,
        DEFAULT_N_PRODUCER_THREADS,
        "The amount of random number producer threads"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_evaluation_threads",
        n_evaluation_threads,
        4,
        "The amount of threads processing individuals simultaneously"
    );

    gpb.registerCLParameter<std::size_t>(
        "population_size",
        population_size,
        100,
        "The size of the super-population"
    );

    gpb.registerCLParameter<std::size_t>(
        "n_parents",
        n_parents,
        5,
        "The number of parents in the population"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "max_iterations",
        max_iterations,
        2000,
        "Maximum number of iterations in the population"
    );

    gpb.registerCLParameter<long>(
        "max_minutes",
        max_minutes,
        10,
        "The maximum number of minutes the optimization of the population should run"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "report_interval",
        report_iteration,
        1,
        "The number of iterations after which information should be emitted in the super-population"
    );

    gpb.registerCLParameter<OA::ParentChoice>(
        "parent_choice",
        parent_choice,
        DEFAULT_PARENT_CHOICE,
        "How the parent of a copied child is chosen (RANDOM or BY_RANK)"
    );

    gpb.registerCLParameter<OA::SortingMode>(
        "sorting_scheme,o",
        smode,
        DEFAULT_SORTING_SCHEME,
        "The sorting mode of the super-population"
    );

    gpb.registerCLParameter<double>(
        "adaption_probability",
        ad_prob,
        1.0,
        "Specifies the likelihood for adaptions to be actually carried out"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "sigma_adaption_interval",
        sigma_adaption_interval,
        DEFAULT_SIGMA_ADAPTION_INTERVAL,
        "Sigma adapts itself at every that many changed values"
    );

    gpb.registerCLParameter<double>(
        "sigma",
        sigma,
        OA::GaussSettings{}.sigma,
        "The width of the gaussian used for the adaption of double values"
    );

    gpb.registerCLParameter<Gem::Common::GNumberOrAuto>(
        "sigma_sigma",
        sigma_sigma,
        Gem::Common::AUTOMATIC,
        "The adaption rate of sigma: a number, or \"auto\" (chosen by the algorithm)"
    );

    gpb.registerCLParameter<double>(
        "min_sigma",
        min_sigma,
        0.001,
        "The minimum allowed value for sigma"
    );

    gpb.registerCLParameter<double>(
        "max_sigma",
        max_sigma,
        1,
        "The maximum allowed value for sigma"
    );

    gpb.registerCLParameter<std::size_t>(
        "par_dim",
        par_dim,
        100,
        "The amount of variables in the parabola"
    );

    gpb.registerCLParameter<double>(
        "min_var",
        min_var,
        -10.,
        "The lower boundary for all variables"
    );

    gpb.registerCLParameter<double>(
        "max_var",
        max_var,
        10.,
        "The upper boundary for all variables"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "eval_function",
        eval_function,
        0,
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
    if(eval_function > static_cast<std::uint16_t>(Individuals::SolverFunction::ZAKHAROV)) {
        std::cout << "Error: Invalid evaluation function: " << eval_function << '\n';
        return false;
    }
    df = static_cast<Individuals::SolverFunction>(eval_function);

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
        (void)Individuals::GFunctionIndividualFactory().get();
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
    OA::ParentChoice parent_choice = DEFAULT_PARENT_CHOICE;
    std::size_t par_dim = 0;
    double min_var = NAN;
    double max_var = NAN;
    OA::SortingMode smode = DEFAULT_SORTING_SCHEME;
    Individuals::SolverFunction df = Individuals::SolverFunction::PARABOLA;
    std::uint32_t sigma_adaption_interval = 0;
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
           parent_choice,
           smode,
           ad_prob,
           sigma_adaption_interval,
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
    Gem::Hap::randomFactory()->setNRandomNumberThreads(n_producer_threads);

    //***************************************************************************
    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    Individuals::GFunctionIndividualFactory gfi;

    // Create the first set of parent individuals, each at random values of [minVar, maxVar[. The
    // best fitness among them is the start the run must improve on.
    std::vector<std::shared_ptr<Genome::GGenome>> parent_individuals;
    double start_best = std::numeric_limits<double>::infinity();
    for(std::size_t p = 0; p < n_parents; p++) {
        std::shared_ptr<Genome::GGenome> const function_individual_ptr = gfi.get();

        // Give the individual a genome of `parDim` unbounded doubles in [minVar, maxVar[, sharing one
        // Gauss adaptor. This replaces the factory-produced genome with the benchmark's
        // command-line geometry. A genome so built starts in the middle of its range, at the
        // optimum of a parabola, hence the random start.
        Genome::GGenomeBuilder b;
        b.add<double>(
            par_dim,
            Genome::Unbounded{.init_range = {min_var, max_var}}
        ); // structure only; the adaptor lives on the OA config
        function_individual_ptr->setGenome(b.build());
        function_individual_ptr->randomInit(ActivityMode::ALL);

        auto const evaluated = function_individual_ptr->clone();
        evaluated->process();
        start_best = std::min(start_best, evaluated->rawFitness(0));

        parent_individuals.push_back(function_individual_ptr);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // We can now start creating populations. Executors are registered for different execution modes

    auto const pop_ptr = std::make_unique<OA::GEvolutionaryAlgorithm>();

    // Both modes are local: build and register the ONE process-wide consumer, threads with one thread
    // (serial) or with nEvaluationThreads (multi-threaded).
    {
        GStdThreadConsumerConfig config;
        switch(parallelization_mode) {
        case PM_SERIAL: // Serial (single-threaded) execution
            std::cout << "Using serial execution." << '\n';
            config.n_threads = 1;
            break;

        case PM_MULTITHREADED: // Multi-threaded local execution
            std::cout << "Using plain multi-threaded execution." << '\n';
            config.n_threads = static_cast<unsigned int>(n_evaluation_threads);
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
        auto cfg = OA::makeAdaptionConfig(flat0);
        cfg.groupDouble(0).gauss(
            {.sigma = sigma,
             .sigma_sigma = sigma_sigma,
             .min_sigma = min_sigma,
             .max_sigma = max_sigma,
             .adaption_probability = ad_prob,
             .adaption_probability_rate = 0.,
             .sigma_adaption_interval = sigma_adaption_interval}
        );
        pop_ptr->setAdaptionConfig(cfg);
    }

    // Specify some general population settings
    pop_ptr->settings().population_size = population_size;
    pop_ptr->settings().n_parents = n_parents;
    pop_ptr->settings().max_iterations = max_iterations;
    pop_ptr->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::minutes(max_minutes)};
    pop_ptr->settings().report_interval = report_iteration;
    pop_ptr->settings().parent_choice = parent_choice;
    pop_ptr->settings().sorting_mode = smode;

    // Do the actual optimization
    pop_ptr->optimize();

    // A run whose items were not evaluated, or whose adaption did not move them, measures nothing:
    // the overhead is only meaningful for a run that searched. The best result must lie below the
    // best of the random start.
    double const best = pop_ptr->bestGlobalFitness().raw;
    std::cout << "The best result " << best << " (the best start: " << start_best << ")" << '\n';
    if(not(best < start_best)) {
        std::cout << "Error: the run did not improve on its start" << '\n';
        return 1;
    }
    return 0;
}
