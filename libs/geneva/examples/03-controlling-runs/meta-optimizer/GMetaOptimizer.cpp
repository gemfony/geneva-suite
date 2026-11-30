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
#include "geneva/GOptimizer.hpp"

// The individuals that should be optimized: the umbrellas of the in-process and of the process mode
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
// The single facility for meta-optimization: it runs the umbrella-individuals on its own orchestration
// thread pool, while their sub-optimizations submit to the one process-wide work consumer.
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm_PersonalityTraits.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaOptimizationMonitor.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

using namespace Gem::Geneva;

/**
 * The meta level: the meta-EA, with the settings of the configured EA -- the file
 * config/GEvolutionaryAlgorithm.json and the --ea... options --, so that a meta-run is limited and
 * checkpointed like any EA run, and resumed with --cp_file.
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
 * The process mode (--tuneProgram): every sub-optimization is a run of the program that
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
    go.registerPluggableOM(std::make_shared<GMetaOptimizationMonitor>());
    {
        auto const sample = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
        go.registerAdaptionConfig(factory->getAdaptionConfig(*sample));
    }
    go.registerDefaultAlgorithm(configuredMetaEA());

    if(go.optimize().empty()) { // stopped before anything was evaluated: no result
        return 0;
    }
    auto const best = go.getBestGlobalIndividual<Individuals::GMetaOptimizerProgramIndividual>();
    std::cout << "Best result was " << best->raw_fitness(0) << ", with" << '\n' << best->print();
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
    auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>(
        "./config/GFunctionIndividual.json"
    );

    // Create a factory for GMetaOptimizerIndividual objects and perform
    // any necessary initial work.
    auto const gmoi_ptr = std::make_shared<
        Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual>>(
        "./config/GMetaOptimizerIndividual.json"
    );

    // Record the knobs and the result of the best candidates of every meta-iteration
    go.registerPluggableOM(std::make_shared<GMetaOptimizationMonitor>());

    //! [meta.example-main#1]
    // Register the GFunctionIndividualFactory with the meta-optimizer,
    // so it can be handed to the meta-optimization individuals later
    gmoi_ptr->registerIndividualFactory(gfi_ptr);

    // Add a content creator so GOptimizer can generate its own individuals, if necessary
    go.registerContentCreator(gmoi_ptr);
    //! [meta.example-main#1]

    // --update-configs: the meta-optimizer's sub-problem configs are read only when a sub-optimization
    // actually runs (not during a config refresh), so materialize them directly here -- the sub-problem
    // individual config and the (sub-)evolutionary-algorithm config the umbrella individuals run.
    if(Gem::Common::GParserBuilder::updateInPlace()) {
        gfi_ptr->get();
        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>(
            "./config/GSubEvolutionaryAlgorithm.json"
        )
            .get<OA::GOptimizationAlgorithmBase>();
    }

    // clang-format off
    //! [meta.example-main#2]
    // The meta genome carries only structure; its adaptors (n_parents flip, n_children
    // integer-Gauss, doubles Gauss) live on an OA-owned config the meta individual
    // authors. Register it for the outer algorithm (EA or SA).
    {
        auto sample =
            gmoi_ptr->get_as<Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>>();
        go.registerAdaptionConfig(sample->getAdaptionConfig());
    }
    //! [meta.example-main#2]
    // clang-format on

    // Drive the meta-optimization with the dedicated meta-EA: it evaluates the umbrella-individuals on
    // its own orchestration pool, so each umbrella's sub-EA can submit to the one work consumer without
    // the meta level competing for it (a plain EA here would deadlock once the sub-EA shares that
    // consumer). It is a standard EA otherwise (mnemonic "ea"), so the registered adaption config and
    // the EA-targeted monitor apply unchanged.
    // clang-format off
    //! [meta.example-main#3]
    go.registerDefaultAlgorithm(configuredMetaEA());

    // Perform the actual optimization; a run stopped before anything was evaluated has no result
    if(go.optimize().empty()) {
        return 0;
    }
    auto const bestIndividual_ptr =
        go.getBestGlobalIndividual<
            Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>>();
    //! [meta.example-main#3]
    // clang-format on

    // Do something with the best result. Here we simply print the result to std-out.
    std::cout << "Best Result was:" << '\n' << *bestIndividual_ptr << '\n';

    //---------------------------------------------------------------------------
    return 0;
}

/******************************************************************************/

int main(int argc, char **argv) {
    bool tune_program = false;
    return runOptimization(
        argc,
        argv,
        {.userOptions =
             [&tune_program](Gem::Common::GParserBuilder &gpb) {
                 gpb.registerCLParameter<bool>(
                     "tuneProgram",
                     tune_program,
                     false,
                     "Tune a finished program, which config/GMetaOptimizerTuning.json names, "
                     "instead "
                     "of an EA in this process",
                     Gem::Common::GCL_IMPLICIT_ALLOWED,
                     true
                 );
             },
         .produce =
             [&tune_program](GOptimizer &go, const auto &) {
                 return tune_program ? optimizeProgram(go) : optimize(go);
             }}
    );
}
