/**
 * @file GMetaOptimizer.cpp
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
#include <iostream>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GSettings.hpp"
#include "geneva/GOptimizer.hpp"

// The individuals that should be optimized: the umbrellas of the in-process and of the process mode
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
// The single facility for meta-optimization: it runs the umbrella-individuals on its own orchestration
// thread pool, while their sub-optimizations submit to the one process-wide work consumer.
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig()
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaOptimizationMonitor.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

using namespace Gem::Geneva;

/**
 * How the meta-EA changes the knobs of a meta genome (umbrella or program individual): a flip adaptor
 * on the number of parents, an integer Gauss adaptor on every other integer knob, a Gauss adaptor on
 * every real knob. It is the meta-EA's, not the individual's. The numbers are those of the adaption
 * file shipped for GMetaOptimizerProgramIndividual; they are written here rather than read from it
 * because this program runs in working directories of its own (a meta-run, its checkpoint
 * restarts, the runs of the process mode), where no file placed beside the program is found.
 *
 * @param sample A meta genome
 * @return The adaption configuration
 */
OA::GAdaptionConfig metaAdaptionConfig(const Genome::GGenome &sample) {
    auto cfg = OA::makeAdaptionConfig(sample);
    const std::int32_t n_parents = cfg.labelId(OA::ea_tunable::n_parents);
    for(std::size_t i = 0; i < cfg.int32Groups().size(); ++i) {
        if(n_parents >= 0 and cfg.int32Groups()[i].label_id == n_parents) {
            cfg.groupInt32(i).flip({.adaption_probability = 1.});
        }
        else {
            cfg.groupInt32(i).int32Gauss({.sigma_sigma = 0.2, .max_sigma = 0.5});
        }
    }
    for(std::size_t i = 0; i < cfg.doubleGroups().size(); ++i) {
        cfg.groupDouble(i).gauss({.max_sigma = 0.5});
    }
    return cfg;
}

/**
 * The meta level: the meta-EA, with the settings of the configured EA -- the file
 * config/GEvolutionaryAlgorithm.json and the --ea... options --, so that a meta-run is limited and
 * checkpointed like any EA run, and resumed with --checkpoint.
 *
 * @return The meta-EA
 */
std::shared_ptr<OA::GMetaEvolutionaryAlgorithm> configuredMetaEA() {
    std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> ea;
    Gem::Common::checkThat(oaFactoryStore()->get("ea", ea), "No algorithm \"ea\" is registered");
    return std::make_shared<OA::GMetaEvolutionaryAlgorithm>(
        dynamic_cast<OA::GEvolutionaryAlgorithm const &>(*ea->provide())
    );
}

/**
 * The process mode (--tune_program): every sub-optimization is a run of the program that
 * config/GMetaOptimizerTuning.json names, with generated configuration files
 * (GMetaOptimizerProgramIndividual).
 *
 * @param go The GOptimizer of the run
 * @return The exit code
 */
int optimizeProgram(GOptimizer &go) {
    auto const factory = std::make_shared<Individuals::GMetaOptimizerProgramIndividualFactory>(
        "./config/GMetaOptimizerProgramIndividual.json"
    );
    go.registerContentCreator(factory);
    go.registerMonitor(std::make_shared<GMetaOptimizationMonitor>());
    auto const meta_ea = configuredMetaEA();
    meta_ea->setAdaptionConfig(metaAdaptionConfig(*factory->get()));
    go.registerDefaultAlgorithm(meta_ea);

    if(go.optimize().empty()) { // stopped before anything was evaluated: no result
        return 0;
    }
    auto const best = go.getBestGlobalIndividual<Individuals::GMetaOptimizerProgramIndividual>();
    std::cout << "Best result was " << best->rawFitness(0) << ", with" << '\n' << best->print();
    return 0;
}

/**
 * The optimization, on the process that submits the work.
 *
 * @param go The GOptimizer of the run
 * @return The exit code
 */
int optimize(GOptimizer &go) {
    //---------------------------------------------------------------------------
    // Create a factory for GFunctionIndividual objects and perform
    // any necessary initial work.
    auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>();

    // Create a factory for GMetaOptimizerIndividual objects and perform
    // any necessary initial work.
    auto const gmoi_ptr = std::make_shared<
        Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual>>(
        Individuals::GMETAOPTIMIZERINDIVIDUAL_CONFIG_FILE
    );

    // Record the knobs and the result of the best candidates of every meta-iteration
    go.registerMonitor(std::make_shared<GMetaOptimizationMonitor>());

    //! [meta.example-main#1]
    // Register the GFunctionIndividualFactory with the meta-optimizer,
    // so it can be handed to the meta-optimization individuals later
    gmoi_ptr->registerIndividualFactory(gfi_ptr);

    // Add a content creator so GOptimizer can generate its own individuals, if necessary
    go.registerContentCreator(gmoi_ptr);
    //! [meta.example-main#1]

    // --update_configs: the meta-optimizer's sub-problem configs are read only when a sub-optimization
    // actually runs (not during a config refresh), so materialize them directly here -- the sub-problem
    // individual config and the (sub-)evolutionary-algorithm config the umbrella individuals run.
    if(Gem::Common::GParserBuilder::updateInPlace()) {
        (void)gfi_ptr->get();
        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>(
            Individuals::GMETAOPT_DEFAULT_SUB_EA_CONFIG
        )
            .get<OA::GOptimizationAlgorithmBase>();
    }

    // clang-format off
    //! [meta.example-main#2]
    // The meta genome carries only structure; its adaptors (n_parents flip, n_children
    // integer-Gauss, doubles Gauss) are the meta-EA's (metaAdaptionConfig()).
    auto const meta_ea = configuredMetaEA();
    meta_ea->setAdaptionConfig(metaAdaptionConfig(*gmoi_ptr->get()));
    //! [meta.example-main#2]
    // clang-format on

    // Drive the meta-optimization with the dedicated meta-EA: it evaluates the umbrella-individuals on
    // its own orchestration pool, so each umbrella's sub-EA can submit to the one work consumer without
    // the meta level competing for it (a plain EA here would deadlock once the sub-EA shares that
    // consumer). It is a standard EA otherwise (mnemonic "ea"), so the EA-targeted monitor applies
    // unchanged.
    // clang-format off
    //! [meta.example-main#3]
    go.registerDefaultAlgorithm(meta_ea);

    // Perform the actual optimization; a run stopped before anything was evaluated has no result
    if(go.optimize().empty()) {
        return 0;
    }
    auto const best_individual_ptr =
        go.getBestGlobalIndividual<
            Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>>();
    //! [meta.example-main#3]
    // clang-format on

    // Do something with the best result. Here we simply print the result to std-out.
    std::cout << "Best Result was:" << '\n' << *best_individual_ptr << '\n';

    //---------------------------------------------------------------------------
    return 0;
}

/******************************************************************************/

/** The program's own options, in the launcher's command line and help text */
struct ProgramOptions {
    bool tune_program = false; ///< --tune_program

    /** @brief The options @return The description */
    static auto keys() {
        return std::make_tuple(
            Gem::Common::setting(
                "tune_program",
                &ProgramOptions::tune_program,
                "Tune a finished program, which config/GMetaOptimizerTuning.json names, "
                "instead of an EA in this process"
            )
        );
    }
};

int main(int argc, char **argv) {
    ProgramOptions options;
    return runOptimization(
        argc,
        argv,
        {.user_options = [&options](
                             Gem::Common::GParserBuilder &gpb
                         ) { Gem::Common::registerCLSettings(gpb, options); },
         .optimize = [&options](
                         GOptimizer &go
                     ) { return options.tune_program ? optimizeProgram(go) : optimize(go); }}
    );
}
