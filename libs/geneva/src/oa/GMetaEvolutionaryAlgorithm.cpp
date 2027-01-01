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
#include <format>
#include <memory>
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
#include "geneva/GenevaHelperFunctions.hpp" // minOnlyTransformedFitness()
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GMetaEvolutionaryAlgorithm) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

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
    round_time_ = {};
    orchestration_pool_.reset();
}

/******************************************************************************/
/**
 * Builds the orchestration pool on first use (transient run state; 0 threads means the hardware
 * threads assigned to the process). It is this meta-EA's OWN pool -- separate from the process-wide
 * work consumer the umbrella-individuals' sub-optimizations submit to --, which is what keeps the two
 * tiers deadlock-free. An umbrella may limit the evaluations at once (GMetaUmbrellaI).
 */
void GMetaEvolutionaryAlgorithm::preparePool_(Genome::GGenome const *sample) {
    if(orchestration_pool_) {
        return;
    }
    unsigned int n_threads = n_orchestration_threads_;
    auto const *umbrella = dynamic_cast<GMetaUmbrellaI const *>(sample);
    if(umbrella != nullptr and umbrella->maxConcurrentEvaluations() > 0) {
        auto const cap = static_cast<unsigned int>(umbrella->maxConcurrentEvaluations());
        n_threads = n_threads == 0 ? cap : std::min(n_threads, cap);
    }
    orchestration_pool_ = std::make_unique<Gem::Common::Concurrency::GThreadPool>(n_threads);
}

/******************************************************************************/
/**
 * Runs a task for each individual on the orchestration pool (see the header).
 */
std::vector<std::string> GMetaEvolutionaryAlgorithm::runOnPool_(
    std::vector<Genome::GGenome *> const &individuals,
    task_type task
) {
    //! [meta.orchestrationpool]
    // The task runs an umbrella-individual's process() (as a consumer does). process() records a
    // failure in the item's status (EXCEPTION_CAUGHT) and throws; the message is kept in a slot of
    // its own, so that the failures are reported once, by the caller.
    std::vector<std::string> failures(individuals.size());
    for(std::size_t k = 0; k < individuals.size(); ++k) {
        orchestration_pool_->post([ind = individuals[k], failure = &failures[k], task] {
            try {
                task(*ind);
            }
            catch(std::exception const &e) {
                *failure = e.what();
            }
        });
    }
    orchestration_pool_->wait();
    //! [meta.orchestrationpool]
    return failures;
}

/******************************************************************************/
Gem::Courtier::GBatchOutcome
GMetaEvolutionaryAlgorithm::evaluatePopulationRange_(std::size_t start, std::size_t end) {
    this->preparePool_(start < end ? population().at(start).get() : nullptr);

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
    std::vector<std::size_t> due;
    std::vector<Genome::GGenome *> individuals;
    for(std::size_t k = 0; k < outcome.slots.size(); ++k) {
        auto *ind = population().at(start + k).get();
        if(ind->is_due_for_processing()) {
            due.push_back(k);
            individuals.push_back(ind);
        }
    }
    auto const failures =
        this->runOnPool_(individuals, [](Genome::GGenome &ind) { ind.process(); });

    std::size_t n_failed = 0;
    for(std::size_t i = 0; i < due.size(); ++i) {
        Gem::Courtier::GSlotOutcome &slot = outcome.slots[due[i]];
        slot.state = Gem::Courtier::SlotState::EVALUATED;
        if(individuals[i]->has_errors()) {
            ++n_failed;
            slot.state = Gem::Courtier::SlotState::ERROR_REPORTED;
            slot.attempts.push_back(Gem::Courtier::GAttempt{.message = failures[i]});
        }
    }

    // After a stop request an umbrella without a result was interrupted: the iteration is dropped,
    // with one message for all of them
    if(n_failed > 0 and Gem::Common::stopRequested()) {
        GEM_LOGGER << "A stop was requested: " << n_failed << " of " << outcome.slots.size()
                   << " candidates of meta-iteration " << this->iteration()
                   << " have no result, so the meta-iteration is dropped" << '\n'
                   << GEM_LOGGING;
        this->dropIteration_(outcome);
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
 * One iteration of the EA. Its time is kept for the look-ahead (GDurationLookAhead), divided by the
 * rounds in which the pool evaluated its candidates.
 *
 * @return The best fitness of the iteration
 */
Fitness GMetaEvolutionaryAlgorithm::cycleLogic_() {
    Gem::Common::GStopwatch const stopwatch;
    std::uint64_t const evaluations_before = this->nEvaluations();
    Fitness const best = GEvolutionaryAlgorithm::cycleLogic_();
    std::chrono::duration<double> const elapsed = stopwatch.elapsed();
    job_time_ += elapsed;
    round_time_ = elapsed / std::max(poolRounds_(this->nEvaluations() - evaluations_before), 1.);
    return best;
}

/******************************************************************************/
/** @brief The rounds in which the orchestration pool evaluates so many candidates (see the header) */
double GMetaEvolutionaryAlgorithm::poolRounds_(std::uint64_t n_candidates) const {
    return std::ceil(
        static_cast<double>(n_candidates) / static_cast<double>(orchestration_pool_->nThreads())
    );
}

/******************************************************************************/
/**
 * Offers the last population to the archive, as the EA does, and rates the archive anew: in this
 * order, as an old rating offered afterwards would displace the new ones.
 *
 * @param best_individuals The global archive
 */
void GMetaEvolutionaryAlgorithm::offerLastPopulation_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    GEvolutionaryAlgorithm::offerLastPopulation_(best_individuals);
    this->rateAnew_(best_individuals);
}

/******************************************************************************/
/**
 * The final rating (see the class). It works on copies, and the archive takes them only when every
 * setting has its rating and the best one its second, so that one cut short leaves the archive as it
 * was.
 *
 * @param best_individuals The global archive
 */
void GMetaEvolutionaryAlgorithm::rateAnew_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    auto const *umbrella = dynamic_cast<GMetaUmbrellaI const *>(&best_individuals.best());
    std::size_t const factor = umbrella != nullptr ? umbrella->finalRatingFactor() : 0;
    if(factor == 0) {
        return;
    }

    // Each setting once: the archive holds one that was found again with every rating it got
    std::vector<std::unique_ptr<Genome::GGenome>> settings;
    std::vector<Genome::GGenome *> to_rate;
    for(Genome::GGenome const &ind : best_individuals) {
        if(std::ranges::none_of(settings, [&ind](auto const &other) {
               return Genome::GGenomeFixedSizePriorityQueue::samePoint(*other, ind);
           })) {
            settings.push_back(ind.clone<Genome::GGenome>());
            to_rate.push_back(settings.back().get());
        }
    }

    if(std::string const reason = this->whyNotRated_(settings.size(), factor); not reason.empty()) {
        GEM_LOGGER << "The best settings of the meta-optimization are not rated again: " << reason
                   << ". Their values are those of the search, the best of many and so too good"
                   << '\n'
                   << GEM_LOGGING;
        return;
    }
    if(not this->rate_(to_rate)) {
        return;
    }
    auto const winner = std::ranges::min_element(settings, {}, [](auto const &ind) {
        return minOnlyTransformedFitness(*ind);
    });
    auto const once_more = (*winner)->clone<Genome::GGenome>();
    if(not this->rate_({once_more.get()})) {
        return;
    }

    GEM_LOGGER << "The " << settings.size() << " best settings of the meta-optimization were rated "
               << "again, with " << factor << " times the sub-runs. The best one has the value "
               << once_more->rawFitness(0) << " in an independent rating ("
               << (*winner)->rawFitness(0)
               << " in the one it was chosen by; the best of the search had "
               << best_individuals.best().rawFitness(0) << ")" << '\n'
               << GEM_LOGGING;
    constexpr bool REPLACE = true;
    best_individuals.add(std::move(settings), REPLACE);
    this->setBestGlobalFitness_(once_more->fitness());
}

/******************************************************************************/
/**
 * Rates individuals anew on the orchestration pool, with the budget of the last meta-iteration, and
 * says so if one has no rating.
 *
 * @param individuals The individuals @return Whether each of them has a rating
 */
bool GMetaEvolutionaryAlgorithm::rate_(std::vector<Genome::GGenome *> const &individuals) {
    this->preparePool_(individuals.front());
    for(auto *ind : individuals) {
        ind->setAssignedIteration(std::max(this->iteration(), 1U) - 1U);
        ind->mark_as_due_for_processing();
    }
    this->countEvaluations_(individuals.size());
    auto const failures = this->runOnPool_(individuals, [](Genome::GGenome &ind) {
        ind.process([](Genome::GGenome const &umbrella) {
            return dynamic_cast<GMetaUmbrellaI const &>(umbrella).finalRating();
        });
    });
    auto const failed = std::ranges::find_if(individuals, &Genome::GGenome::has_errors);
    if(failed == individuals.end()) {
        return true;
    }
    GEM_LOGGER << "The final rating of the best settings was cut short, so their values are those "
               << "of the search:" << '\n'
               << failures[static_cast<std::size_t>(failed - individuals.begin())]
               << (Gem::Common::stopRequested() ? GEM_LOGGING : GEM_WARNING);
    return false;
}

/******************************************************************************/
/**
 * Why the final rating is left out (see the class). Its time is estimated as that of a meta-iteration
 * is (GDurationLookAhead): the rounds of the pool for the settings and one for the best of them, each
 * with factor times the sub-runs of the last meta-iteration.
 *
 * @param n_settings The settings to be rated @param factor The factor of their sub-runs
 * @return The reason; empty: it is not
 */
std::string
GMetaEvolutionaryAlgorithm::whyNotRated_(std::size_t n_settings, std::size_t factor) const {
    if(this->usesEveryCriterion_()) {
        return "a PARETO sorting mode has no single best";
    }
    if(Gem::Common::stopRequested() or
       this->lastHalt().value_or(Halt{}).kind == HaltKind::STOPPED) {
        return "the run was stopped";
    }
    if(this->endedEarly()) {
        return "the run ended early";
    }
    if(this->spareEvaluations_(0) < n_settings + 1) {
        return "the limit on evaluations leaves no room for it";
    }
    for(auto const scope : {HaltScope::ALGORITHM, HaltScope::RUN}) {
        auto const left = this->timeLeft_(scope);
        if(not left) {
            continue;
        }
        if(round_time_.count() <= 0.) {
            return "a time limit is set, and no meta-iteration of this job says how long it takes";
        }
        std::chrono::duration<double> const estimate =
            round_time_ * (this->poolRounds_(n_settings) + 1.) * static_cast<double>(factor);
        if(estimate > *left) {
            return std::format(
                "it would take about {:g} s, and {:g} s are left {}",
                estimate.count(),
                (std::max)(left->count(), 0.),
                scope == HaltScope::RUN ? "for the whole run" : "of the maximum duration"
            );
        }
    }
    return {};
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
 * beyond it. The estimate is the time a round of the pool took in the last one, times the rounds the
 * next one needs (the first of a run evaluates the parents too, the later ones only the children) and
 * the growth of the umbrellas' cost (GMetaUmbrellaI::iterationCost()). The base class ends the run once
 * the time has passed, as for every algorithm.
 *
 * @param meta The algorithm @param now The state of the run @return The halt; not set if the next meta-iteration fits
 */
std::optional<Halt> GMetaEvolutionaryAlgorithm::GDurationLookAhead::checkAlgorithm_(
    GMetaEvolutionaryAlgorithm const &meta,
    HaltContext const &now
) {
    auto const left = meta.timeLeft_(scope_);
    std::uint32_t const next = meta.iteration();
    if(not left or meta.round_time_.count() <= 0. or next == 0 or meta.empty()) {
        return std::nullopt;
    }
    double growth = 1.;
    if(auto const *umbrella = dynamic_cast<GMetaUmbrellaI const *>(meta.population().at(0).get())) {
        growth = umbrella->iterationCost(next) / umbrella->iterationCost(next - 1);
    }
    std::chrono::duration<double> const estimate =
        meta.round_time_ * meta.poolRounds_(now.next_evaluations.value()) * growth;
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
