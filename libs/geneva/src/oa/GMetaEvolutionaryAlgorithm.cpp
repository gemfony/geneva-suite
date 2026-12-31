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
#include <algorithm>
#include <cmath>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GStopRequest.hpp"
#include "common/GStopwatch.hpp"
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
 * @throws GException always
 */
void throwSubRunInterrupted(std::string_view umbrella) {
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << std::string(umbrella)
        << ": a sub-run was interrupted by a stop request, so the candidate has no result" << '\n'
    );
}

/******************************************************************************/
/**
 * The budget of a meta-iteration.
 *
 * @param meta_iteration The meta-iteration g
 * @return min(cap, round(start * factor^g)), at least 1
 */
std::uint32_t GMetaBudget::iterations(std::uint32_t meta_iteration) const {
    double const budget = std::round(start * std::pow(factor, static_cast<double>(meta_iteration)));
    return static_cast<std::uint32_t>(std::clamp(budget, 1., static_cast<double>(cap)));
}

/******************************************************************************/
/** @brief The default constructor: registers the halt criteria of the algorithm */
GMetaEvolutionaryAlgorithm::GMetaEvolutionaryAlgorithm() {
    for(auto const scope : {HaltScope::ALGORITHM, HaltScope::RUN}) {
        this->registerOwnHaltCriterion_(std::make_shared<GDurationLookAhead>(scope));
    }
}

/******************************************************************************/
/**
 * Takes over every setting of a configured evolutionary algorithm -- as the algorithm store produces
 * it from its configuration file and the --ea... options --, so that a meta-run is configured, limited
 * and checkpointed like any run of the EA. The EA's own load_() copies the settings of the EA and of
 * its bases; a base's copy constructor cannot do it, as the language does not inherit it. The adaption
 * configuration, which is not serialized, is taken over beside it.
 *
 * @param settings The configured EA; its population (usually none) is taken over as well
 */
GMetaEvolutionaryAlgorithm::GMetaEvolutionaryAlgorithm(const GEvolutionaryAlgorithm &settings)
  : GMetaEvolutionaryAlgorithm() {
    // NOLINTNEXTLINE(bugprone-parent-virtual-call): only the EA's load_() fits a plain EA
    this->GEvolutionaryAlgorithm::load_(&settings);
    this->takeAdaptionFrom_(settings);
}

/******************************************************************************/
/**
 * Every start of a run, a resumed one included, measures its own time, and builds its pool with the
 * threads the settings ask for now.
 */
void GMetaEvolutionaryAlgorithm::init() {
    GEvolutionaryAlgorithm::init();

    job_time_ = {};
    last_iteration_ = {};
    interval_before_drop_.reset();
    orchestration_pool_.reset();
}

/******************************************************************************/
/**
 * After a dropped first iteration, which writes no checkpoint, the user's setting is put back.
 */
void GMetaEvolutionaryAlgorithm::finalize() {
    if(interval_before_drop_) {
        this->settings().checkpoint_interval = *interval_before_drop_;
    }
    GEvolutionaryAlgorithm::finalize();
}

/******************************************************************************/

Gem::Courtier::GBatchOutcome
GMetaEvolutionaryAlgorithm::evaluatePopulationRange_(std::size_t start, std::size_t end) {
    // Build the orchestration pool on first use (transient run state; 0 threads means the hardware
    // threads assigned to the process). It is this meta-EA's OWN pool -- separate from the process-wide work consumer the
    // umbrella-individuals' sub-optimizations submit to -- which is what keeps the two tiers deadlock-free.
    // An umbrella may limit the evaluations at once (GMetaUmbrellaI).
    if(not orchestration_pool_) {
        unsigned int n_threads = n_orchestration_threads_;
        auto const *umbrella =
            start < end ? dynamic_cast<GMetaUmbrellaI const *>(population().at(start).get())
                        : nullptr;
        if(umbrella != nullptr and umbrella->maxConcurrentEvaluations() > 0) {
            auto const cap = static_cast<unsigned int>(umbrella->maxConcurrentEvaluations());
            n_threads = n_threads == 0 ? cap : std::min(n_threads, cap);
        }
        orchestration_pool_ = std::make_unique<Gem::Common::Concurrency::GThreadPool>(n_threads);
    }

    // A local evaluation never stays outstanding: a slot is not due, evaluated, or (entered below)
    // carries a caught error
    Gem::Courtier::GBatchOutcome outcome = this->localOutcome_(start, end);

    // The umbrella evaluations are counted; a nested run counts its own
    this->countEvaluations_(outcome.count(Gem::Courtier::SlotState::EVALUATED));
    this->evaluateDue_(start, outcome);
    // The slots without a result are settled as every population algorithm's, which says what
    // became of them: filled with copies of an evaluated candidate (an EA's selection decides about
    // them), a start parent filled in at random drawn anew and evaluated here again, or the algorithm
    // ends early (a given parent may not be replaced)
    this->settleOutcome_(population(), start, outcome, [&] { this->evaluateDue_(start, outcome); });
    return outcome;
}

/******************************************************************************/
/**
 * Evaluates the due candidates of a range on the orchestration pool (see the header).
 */
void GMetaEvolutionaryAlgorithm::evaluateDue_(
    std::size_t start,
    Gem::Courtier::GBatchOutcome &outcome
) {
    //! [meta.orchestrationpool]
    // Run the process() of each umbrella-individual that is due (as a consumer does) on the
    // orchestration pool. process() records a failure in the item's status (EXCEPTION_CAUGHT) and
    // throws; the task keeps the message in a slot of its own, so that the failures are reported
    // once, below.
    std::vector<std::size_t> evaluated;
    std::vector<std::string> failures(outcome.slots.size());
    for(std::size_t k = 0; k < outcome.slots.size(); ++k) {
        auto *ind = &(*population().at(start + k));
        if(not ind->is_due_for_processing()) {
            continue;
        }
        evaluated.push_back(k);
        auto *failure = &failures[k];
        orchestration_pool_->post([ind, failure] {
            try {
                ind->process();
            }
            catch(std::exception const &e) {
                *failure = e.what();
            }
        });
    }
    orchestration_pool_->wait();
    //! [meta.orchestrationpool]

    std::size_t n_failed = 0;
    for(std::size_t const k : evaluated) {
        Gem::Courtier::GSlotOutcome &slot = outcome.slots[k];
        slot.state = Gem::Courtier::SlotState::EVALUATED;
        if(population().at(start + k)->has_errors()) {
            ++n_failed;
            slot.state = Gem::Courtier::SlotState::ERROR_REPORTED;
            slot.attempts.push_back(Gem::Courtier::GAttempt{.message = failures[k]});
        }
    }

    // After a stop request an umbrella without a result was interrupted: the iteration is dropped,
    // with one message for all of them
    if(n_failed > 0 and Gem::Common::stopRequested()) {
        GEM_LOGGER << "A stop was requested: " << n_failed << " of " << outcome.slots.size()
                   << " candidates of meta-iteration " << this->iteration()
                   << " have no result, so the meta-iteration is dropped" << '\n'
                   << GEM_LOGGING;
        // NOLINTNEXTLINE(bugprone-std-exception-baseclass): a signal no error handler may take
        throw GIterationInterrupted{};
    }
    for(auto const &failure : failures) {
        if(not failure.empty()) {
            GEM_LOGGER << "A candidate of meta-iteration " << this->iteration()
                       << " failed:" << '\n'
                       << failure << GEM_WARNING;
        }
    }
}

/******************************************************************************/
/**
 * One iteration of the EA. The population is kept before it; when the evaluation reports an
 * interruption (evaluatePopulationRange_()), the population returns to the kept state and the
 * iteration reports its best, so that the base loop checkpoints the state before the iteration and
 * ends on the stop request. An interrupted first iteration leaves the unevaluated population of the
 * start: the run records no bests of it, writes no checkpoint (its interval becomes 0) and ends; a
 * new run starts from the beginning. The time of the iteration is kept for the look-ahead
 * (GDurationLookAhead).
 *
 * @return The best fitness of the iteration, of the restored population, or the worst case after
 * a dropped first iteration
 */
Fitness GMetaEvolutionaryAlgorithm::cycleLogic_() {
    Gem::Common::GStopwatch const stopwatch;
    std::vector<std::unique_ptr<Genome::GGenome>> before;
    before.reserve(this->size());
    for(auto const &ind : population()) {
        before.push_back(ind->clone());
    }

    Fitness best;
    try {
        best = GEvolutionaryAlgorithm::cycleLogic_();
    }
    catch(GIterationInterrupted const &) {
        this->clear();
        for(auto &ind : before) {
            this->push_back(std::move(ind));
        }
        if(this->afterFirstIteration()) {
            best = population().at(0)->fitness();
        }
        else {
            // Nothing is evaluated: no bests to record (updateGlobalBestsPQ_()), no checkpoint
            GEM_LOGGER << "The first meta-iteration was interrupted by a stop request; nothing was "
                       << "saved, and a new run starts from the beginning" << '\n'
                       << GEM_LOGGING;
            interval_before_drop_ = std::exchange(this->settings().checkpoint_interval, 0);
            double const worst = population().at(0)->worstCase();
            best = Fitness{.raw = worst, .transformed = worst};
        }
    }
    last_iteration_ = stopwatch.elapsed();
    job_time_ += last_iteration_;
    return best;
}

/******************************************************************************/
/**
 * The EA's update of the global bests; a dropped first iteration has none.
 *
 * @param best_individuals The global bests
 */
void GMetaEvolutionaryAlgorithm::updateGlobalBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    if(not interval_before_drop_) {
        GEvolutionaryAlgorithm::updateGlobalBestsPQ_(best_individuals);
    }
}

/******************************************************************************/
/**
 * The EA's update of the iteration's bests; a dropped first iteration has none.
 *
 * @param best_individuals The iteration's bests
 */
void GMetaEvolutionaryAlgorithm::updateIterationBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    if(not interval_before_drop_) {
        GEvolutionaryAlgorithm::updateIterationBestsPQ_(best_individuals);
    }
}

/******************************************************************************/
/** @brief The time a limit leaves for further meta-iterations (see the header) */
std::optional<std::chrono::duration<double>>
GMetaEvolutionaryAlgorithm::timeLeft_(HaltScope scope) const {
    if(scope == HaltScope::RUN) {
        return this->runTimeLeft_();
    }
    std::chrono::duration<double> const max_duration = this->settings().max_duration.value;
    return max_duration.count() > 0. ? std::optional(max_duration - job_time_) : std::nullopt;
}

/******************************************************************************/
/**
 * @brief Without the limit there is nothing to look at
 * @param algorithm The meta-EA
 * @return Whether that is so
 */
bool GMetaEvolutionaryAlgorithm::GDurationLookAhead::isOff_(
    GOptimizationAlgorithmBase const &algorithm
) const {
    return not dynamic_cast<GMetaEvolutionaryAlgorithm const &>(algorithm).timeLeft_(scope_);
}

/******************************************************************************/
/**
 * The look-ahead of a time limit: the run ends before a meta-iteration whose estimated end lies
 * beyond it. The estimate is the time of the last one, scaled
 * by the growth of the umbrellas' cost (GMetaUmbrellaI::iterationCost()). The base class ends the
 * run once the time has passed, as for every algorithm.
 *
 * @param meta The algorithm @return The halt; not set if the next meta-iteration fits
 */
std::optional<Halt> GMetaEvolutionaryAlgorithm::GDurationLookAhead::checkAlgorithm_(
    GMetaEvolutionaryAlgorithm const &meta,
    HaltContext const & /*now*/
) {
    auto const left = meta.timeLeft_(scope_);
    std::uint32_t const next = meta.iteration();
    if(not left or meta.last_iteration_.count() <= 0. or next == 0 or meta.empty()) {
        return std::nullopt;
    }
    double growth = 1.;
    if(auto const *umbrella = dynamic_cast<GMetaUmbrellaI const *>(meta.population().at(0).get())) {
        growth = umbrella->iterationCost(next) / umbrella->iterationCost(next - 1);
    }
    std::chrono::duration<double> const estimate = meta.last_iteration_ * growth;
    if(estimate <= *left) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format(
            "the meta-iteration {} would take about {:g} s, and {:g} s are left {}",
            next,
            estimate.count(),
            (std::max)(left->count(), 0.),
            scope_ == HaltScope::RUN ? "for the whole run" : "of the maximum duration"
        )
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
