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

#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

// Standard headers
#include <string>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GStopRequest.hpp"
#include "geneva/genome/GGenome.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GMetaEvolutionaryAlgorithm) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {
/** @brief Thrown by evaluatePopulationRange_() and caught by cycleLogic_(): the iteration is dropped */
struct GIterationInterrupted {};
} // namespace

/******************************************************************************/
/**
 * Ends the evaluation of an umbrella-individual whose sub-run a stop request cut short.
 *
 * @param umbrella The class of the umbrella-individual, for the message
 * @throws gem_exception always
 */
void throwSubRunInterrupted(std::string_view umbrella) {
    throw Gem::Common::gem_exception(
        Gem::Common::g_error_streamer()
        << std::string(umbrella)
        << ": a sub-run was interrupted by a stop request, so the candidate has no result" << '\n'
    );
}

/******************************************************************************/
/**
 * Takes over every setting of a configured evolutionary algorithm -- as the algorithm store produces
 * it from its configuration file and the --ea... options --, so that a meta-run is configured, limited
 * and checkpointed like any run of the EA. The EA's own load_() copies the settings of the EA and of
 * its bases; a base's copy constructor cannot do it, as the language does not inherit it.
 *
 * @param settings The configured EA; its population (usually none) is taken over as well
 */
GMetaEvolutionaryAlgorithm::GMetaEvolutionaryAlgorithm(const GEvolutionaryAlgorithm &settings) {
    this->GEvolutionaryAlgorithm::load_(&settings);
}

/******************************************************************************/

Gem::Courtier::submission_status_t
GMetaEvolutionaryAlgorithm::evaluatePopulationRange_(std::size_t start, std::size_t end) {
    // Build the orchestration pool on first use (transient run state; 0 threads means the hardware
    // threads assigned to the process). It is this meta-EA's OWN pool -- separate from the process-wide work consumer the
    // umbrella-individuals' sub-optimizations submit to -- which is what keeps the two tiers deadlock-free.
    if(not orchestration_pool_) {
        orchestration_pool_ = std::make_unique<Gem::Common::Concurrency::GThreadPool>(
            "meta:orchestration",
            n_orchestration_threads_,
            Gem::Common::Concurrency::ThreadElasticity::Elastic
        );
    }

    //! [meta.orchestrationpool]
    // Run each umbrella-individual's process() on the orchestration pool. process()
    // funnels any thrown exception into the item's status (EXCEPTION_CAUGHT) rather
    // than letting it escape the worker.
    if(start < end) {
        this->countEvaluations_(
            end - start
        ); // the umbrella evaluations; a nested run counts its own
    }
    for(std::size_t i = start; i < end; ++i) {
        auto *ind = &(*this->at(i));
        orchestration_pool_->post([ind] { ind->process(); });
    }
    orchestration_pool_->wait();
    //! [meta.orchestrationpool]

    // A local evaluation never goes MISSING: every slot is PROCESSED or carries a caught error. Report
    // "complete", flagging errors so the base evaluatePopulation_ removes any failed umbrella-individual.
    bool has_errors = false;
    for(std::size_t i = start; i < end; ++i) {
        if(this->at(i)->has_errors()) {
            has_errors = true;
            break;
        }
    }

    // After a stop request an umbrella without a result was interrupted: the iteration is dropped
    if(has_errors and Gem::Common::stopRequested()) {
        throw GIterationInterrupted{};
    }
    return Gem::Courtier::submission_status_t{.is_complete = true, .has_errors = has_errors};
}

/******************************************************************************/
/**
 * One iteration of the EA. The population is kept before it; when the evaluation reports an
 * interruption (evaluatePopulationRange_()), the population returns to the kept state and the
 * iteration reports its best, so that the base loop checkpoints the state before the iteration and
 * ends on the stop request.
 *
 * @return The best fitness of the iteration, or of the restored population
 * @throws gem_exception if the first iteration of a run was interrupted
 */
std::tuple<double, double> GMetaEvolutionaryAlgorithm::cycleLogic_() {
    std::vector<std::unique_ptr<Genome::GGenome>> before;
    before.reserve(this->size());
    for(auto const &ind : *this) {
        before.push_back(ind->clone());
    }

    try {
        return GEvolutionaryAlgorithm::cycleLogic_();
    }
    catch(GIterationInterrupted const &) {
        Gem::Common::checkThat(
            this->afterFirstIteration(),
            "GMetaEvolutionaryAlgorithm: the first meta-iteration was interrupted by a stop ",
            "request; there is no complete iteration to keep"
        );
        this->clear();
        for(auto &ind : before) {
            this->push_back(std::move(ind));
        }
        return this->at(0)->getFitnessTuple();
    }
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
