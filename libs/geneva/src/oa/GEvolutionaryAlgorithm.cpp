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

#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

#include "GAdaptionConfigInternals.hpp"
//! [weft-register-archivable#1]
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE
//! [weft-register-archivable#1]

#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GParentChildAlgorithm.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"
#include "geneva/oa/GParetoTools.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <future>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

/******************************************************************************/

//! [weft-register-archivable#2]
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GEvolutionaryAlgorithm) // NOLINT
//! [weft-register-archivable#2]

/******************************************************************************/

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

using GType = GEvolutionaryAlgorithm;

/******************************************************************************/
/**
 * @brief Refuses a population that the sorting scheme cannot select from: no parent, or too few
 * children for the parents. check() applies it to the setting, a run to the population it holds.
 *
 * @param s The settings (number of parents, sorting scheme)
 * @param pop_size The size of the population
 */
static void checkPopulationFits(GEvolutionaryAlgorithmSettings const &s, std::size_t pop_size) {
    checkThat(
        s.n_parents > 0,
        "GEvolutionaryAlgorithm: n_parents = 0 (key population.n_parents); the population needs at "
        "least one parent"
    );
    // The comma modes take every parent from the children; METROPOLIS_SINGLE pairs every parent with
    // a child
    const bool comma = s.sorting_mode == SortingMode::MU_COMMA_NU_SINGLE ||
                       s.sorting_mode == SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE ||
                       s.sorting_mode == SortingMode::MU_COMMA_NU_PARETO ||
                       s.sorting_mode == SortingMode::METROPOLIS_SINGLE;
    checkThat(
        not comma or pop_size >= 2 * s.n_parents,
        "GEvolutionaryAlgorithm: the population size ",
        pop_size,
        " (key population.size) is below 2 * n_parents = ",
        2 * s.n_parents,
        " (key population.n_parents), which sorting_mode ",
        Gem::Common::enumName(s.sorting_mode),
        " needs"
    );
    checkThat(
        comma or pop_size > s.n_parents,
        "GEvolutionaryAlgorithm: the population size ",
        pop_size,
        " (key population.size) is not above n_parents = ",
        s.n_parents,
        " (key population.n_parents), which sorting_mode ",
        Gem::Common::enumName(s.sorting_mode),
        " needs"
    );
}

/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: those of GParentChildAlgorithm, a population size the sorting
 * scheme cannot select from, a constant of the automatic rates or a start temperature of
 * METROPOLIS_SINGLE that is not positive and a cooling factor outside ]0, 1[
 */
void GEvolutionaryAlgorithmSettings::check() const {
    GParentChildSettings::check();
    submission.check();
    checkPopulationFits(*this, population_size);
    checkThat(learning_rate_c > 0., "learning_rate_c is ", learning_rate_c, "; it must be > 0");
    checkThat(
        metropolis_temperature > 0.,
        "metropolis_temperature is ",
        metropolis_temperature,
        "; it must be > 0"
    );
    checkThat(
        metropolis_cooling > 0. && metropolis_cooling < 1.,
        "metropolis_cooling is ",
        metropolis_cooling,
        "; it must lie in ]0, 1["
    );
}

/******************************************************************************/

void GType::extractCurrentParetoIndividuals(
    std::vector<std::unique_ptr<Genome::GGenome>> &pareto_inds
) {
    pareto_inds.clear();
    // An individual is on the (first) Pareto front iff no other individual strictly dominates it. Computed
    // directly here with the shared dominance test, so the best-archive does not depend on any
    // selection-time tagging.
    std::vector<const Genome::GGenome *> members;
    members.reserve(this->size());
    for(const auto &ind : population()) {
        members.push_back(ind.get());
    }
    for(std::size_t const i : Detail::firstParetoFront(members)) {
        pareto_inds.push_back(population().at(i)->clone<Genome::GGenome>());
    }
}

/******************************************************************************/

Gem::Courtier::GBatchOutcome GType::evaluatePopulationRange_(std::size_t start, std::size_t end) {
    if(inline_evaluation_) {
        end = std::min(end, this->size());
        Gem::Courtier::GBatchOutcome outcome = this->localOutcome_(start, end);
        this->countEvaluations_(outcome.count(Gem::Courtier::SlotState::EVALUATED));
        this->evaluateInline_(start, outcome);
        this->settleOutcome_(population(), start, outcome, [&] {
            this->evaluateInline_(start, outcome);
        });
        return outcome;
    }
    return this->workOnPopulation(start, end);
}

/******************************************************************************/

void GType::evaluateInline_(std::size_t start, Gem::Courtier::GBatchOutcome &outcome) {
    for(std::size_t k = 0; k < outcome.slots.size(); ++k) {
        auto &item = population().at(start + k);
        if(not item->is_due_for_processing()) {
            continue; // as a consumer does, only the individuals that are due are evaluated
        }
        auto &slot = outcome.slots[k];
        try {
            item->process();
            slot.state = Gem::Courtier::SlotState::EVALUATED;
        }
        catch(const std::exception &error) {
            if(not this->isRandomStartParent_(start + k)) {
                throw;
            }
            slot.state = Gem::Courtier::SlotState::ERROR_REPORTED;
            slot.attempts.push_back(Gem::Courtier::GAttempt{.message = error.what()});
        }
    }
}

/******************************************************************************/
namespace {
/**
 * @brief Takes a Pareto front into the global archive: who is dominated is decided over archive and
 * front together, then the front joins and, beyond the archive's size, the trim by hypervolume
 * contribution chooses who stays (see GEvolutionaryAlgorithm::updateGlobalBestsPQ_())
 *
 * @param best_individuals The global archive
 * @param pareto_inds The current front (fresh clones, taken over)
 */
void addParetoFront(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals,
    std::vector<std::unique_ptr<Genome::GGenome>> pareto_inds
) {
    constexpr bool DO_NOT_REPLACE = false;

    // Who is dominated is decided over archive and front together, before either changes
    std::vector<Genome::GGenome const *> pool;
    for(auto const &held : best_individuals) {
        pool.push_back(&held);
    }
    for(auto const &ind : pareto_inds) {
        pool.push_back(ind.get());
    }
    std::vector<Genome::GGenome const *> dominated;
    std::ranges::copy_if(pool, std::back_inserter(dominated), [&pool](auto const *candidate) {
        return std::ranges::any_of(pool, [candidate](auto const *other) {
            return paretoDominates(*other, *candidate);
        });
    });
    auto const is_dominated = [&dominated](Genome::GGenome const *ind) {
        return std::ranges::contains(dominated, ind);
    };

    best_individuals.eraseIf([&is_dominated](Genome::GGenome const &held) {
        return is_dominated(&held);
    });
    std::erase_if(pareto_inds, [&is_dominated](auto const &ind) {
        return is_dominated(ind.get());
    });

    std::size_t const max_size = best_individuals.maxSize();
    if(0 == max_size) {
        best_individuals.add(std::move(pareto_inds), DO_NOT_REPLACE);
        return;
    }

    // The front joins without a limit (the queue's same-entry rule still applies), then the trim
    // by hypervolume contribution chooses who stays. The members held before come first, the
    // newcomers after them, so that of equal shares a member held before goes first.
    std::vector<Genome::GGenome const *> members;
    for(auto const &held : best_individuals) {
        members.push_back(&held);
    }
    best_individuals.setMaxSize(0);
    Gem::Common::GScopeExitT const restore_size{[&best_individuals, max_size] {
        best_individuals.setMaxSize(max_size);
    }};
    best_individuals.add(std::move(pareto_inds), DO_NOT_REPLACE);
    for(auto const &held : best_individuals) {
        if(not std::ranges::contains(members, &held)) {
            members.push_back(&held);
        }
    }
    if(members.size() > max_size) {
        std::vector<Genome::GGenome const *> const kept =
            trimByHypervolume(std::move(members), max_size);
        best_individuals.eraseIf([&kept](Genome::GGenome const &held) {
            return not std::ranges::contains(kept, &held);
        });
    }
}
} // namespace

/******************************************************************************/

/**
 * @brief Adds the iteration's bests to the global archive. In the single-criterion modes these are
 * the parents. In the Pareto modes the archive keeps the non-dominated individuals of the whole run:
 * it becomes the non-dominated subset of its own members and the current Pareto front, so a member
 * leaves only when a later individual dominates it, or when the archive is beyond its size and the
 * trim by hypervolume contribution removes it (and forgets it: a later individual it would have
 * dominated may enter). In every mode the archive keeps one entry per set of parameter values; in
 * the single-criterion modes it drops the worst beyond its size.
 *
 * @param best_individuals The global archive
 */
void GType::updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) {
    constexpr bool DO_NOT_REPLACE = false;

    checkThat(not this->empty(), "Tried to retrieve the best individuals of an empty population");

    switch(settings_.sorting_mode) {
    case SortingMode::MU_PLUS_NU_SINGLE:
    case SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE:
    case SortingMode::MU_COMMA_NU_SINGLE:
    case SortingMode::METROPOLIS_SINGLE:
        best_individuals.addClone(
            population().begin(),
            population().begin() + this->nReported_(),
            DO_NOT_REPLACE
        );
        break;

    case SortingMode::MU_PLUS_NU_PARETO:
    case SortingMode::MU_COMMA_NU_PARETO: {
        // extractCurrentParetoIndividuals() already hands out fresh clones, so the archive takes
        // those over rather than cloning them a second time.
        std::vector<std::unique_ptr<Genome::GGenome>> pareto_inds;
        this->extractCurrentParetoIndividuals(pareto_inds);

        addParetoFront(best_individuals, std::move(pareto_inds));
    } break;
    }
}

/******************************************************************************/
/**
 * @brief Offers the last population to the global archive: in the Pareto modes its front, as after
 * every iteration, so that nothing dominated enters; in the single-criterion modes the children as
 * well as the parents.
 *
 * @param best_individuals The global archive
 */
void GType::offerLastPopulation_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) {
    if(settings_.sorting_mode == SortingMode::MU_PLUS_NU_PARETO ||
       settings_.sorting_mode == SortingMode::MU_COMMA_NU_PARETO) {
        this->updateGlobalBestsPQ_(best_individuals);
    }
    else {
        GOptimizationAlgorithmBase::updateGlobalBestsPQ_(best_individuals);
    }
}

/******************************************************************************/

void GType::updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) {
    // The archive describes this iteration only: its content is replaced, in every mode
    constexpr bool REPLACE = true;

    checkThat(not this->empty(), "Tried to retrieve the best individuals of an empty population");

    switch(settings_.sorting_mode) {
    case SortingMode::MU_PLUS_NU_SINGLE:
    case SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE:
    case SortingMode::MU_COMMA_NU_SINGLE:
    case SortingMode::METROPOLIS_SINGLE: {
        best_individuals
            .addClone(population().begin(), population().begin() + this->nReported_(), REPLACE);
    } break;

    case SortingMode::MU_PLUS_NU_PARETO:
    case SortingMode::MU_COMMA_NU_PARETO: {
        // See updateGlobalBestsPQ_(): the extracted individuals are already clones.
        std::vector<std::unique_ptr<Genome::GGenome>> pareto_inds;
        this->extractCurrentParetoIndividuals(pareto_inds);
        best_individuals.add(std::move(pareto_inds), REPLACE);
    } break;
    }
}

/******************************************************************************/

/******************************************************************************/

void GType::populationSanityChecks_() const {
    // The population the run holds (check() applied the rule to the setting)
    checkPopulationFits(settings_, this->size());
}

/******************************************************************************/

void GType::evaluatePopulation_() {
    const auto [first, last] = getEvaluationRange_();

    // The population may be larger than its size: late returns join it, and selectBest_() reduces it
    checkThat(
        this->size() >= this->configuredPopulationSize(),
        "population size ",
        this->size(),
        " is smaller than ",
        this->configuredPopulationSize()
    );

    // The slots without a result are repaired during the evaluation (repairSlots_())
    static_cast<void>(this->evaluatePopulationRange_(first, last));

    fixAfterJobSubmission();
}

/******************************************************************************/

void GType::selectBest_() {
    // Measure the offspring success rate (children vs. their OWN parent) NOW, while the population is
    // still laid out as parents [0, np) + children [np, size) -- i.e. before the sort below reorders
    // it. driveGlobalSigmaController() (called at the end, after selection) consumes the stored value.
    this->measureOffspringSuccess_();

    switch(settings_.sorting_mode) {
    case SortingMode::MU_PLUS_NU_SINGLE: {
        this->sortMuPlusNuMode();
    } break;

    case SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE: {
        if(1 == this->runParents_() || this->inFirstIteration()) {
            this->sortMuPlusNuMode();
        }
        else {
            this->sortMuCommaNuKeepBestMode();
        }
    } break;

    case SortingMode::MU_COMMA_NU_SINGLE: {
        if(this->inFirstIteration()) {
            this->sortMuPlusNuMode();
        }
        else {
            this->sortMuCommaNuMode();
        }
    } break;

    case SortingMode::MU_PLUS_NU_PARETO:
        this->sortMuPlusNuParetoMode();
        break;

    case SortingMode::MU_COMMA_NU_PARETO: {
        if(this->inFirstIteration()) {
            this->sortMuPlusNuParetoMode();
        }
        else {
            this->sortMuCommaNuParetoMode();
        }
    } break;

    case SortingMode::METROPOLIS_SINGLE:
        this->sortMetropolisMode();
        break;
    }

    this->markParents();

    // fixAfterJobSubmission() has restored at least the nominal size; the surplus goes
    population().resize(this->nParents() + this->defaultNChildren());

    // Drive the global-sigma controller (a no-op for the self-adaptive modes), now that the new parents
    // have been selected and sit at the front of the population.
    this->driveGlobalSigmaController();
}

/******************************************************************************/

/******************************************************************************/
// Step-control machinery
/******************************************************************************/

/** @brief Whether a Pareto mode is chosen @return It */
bool GType::usesEveryCriterion_() const {
    return settings_.sorting_mode == SortingMode::MU_PLUS_NU_PARETO ||
           settings_.sorting_mode == SortingMode::MU_COMMA_NU_PARETO;
}

/******************************************************************************/
/**
 * The best parent stands first after every selection, is not evaluated again and is what the iteration
 * reports. A resumed run may have been written under another sorting mode: only if its first parent is
 * the best so far does it start with it.
 *
 * @return Whether an iteration can be worse than the best so far
 */
bool GType::iterationCanBeWorse_() const {
    bool const keeps_best = settings_.sorting_mode == SortingMode::MU_PLUS_NU_SINGLE ||
                            settings_.sorting_mode == SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE;
    if(not keeps_best || this->inFirstIteration()) {
        return not keeps_best;
    }
    Genome::GGenome const &first = *population().front();
    return not first.is_processed() ||
           first.fitness().transformed != this->bestGlobalFitness().transformed;
}

/******************************************************************************/

void GType::init() {
    GParentChildAlgorithm::init();

    // The warnings speak of the settings: once in a run
    if(not this->isRestart_() and this->usesEveryCriterion_() and
       not population().at(0)->hasMultipleFitnessCriteria()) {
        GEM_LOGGER
            << "A PARETO sorting mode was selected, but the individuals expose only a single"
            << '\n'
            << "fitness criterion. Pareto selection therefore degenerates to single-objective"
            << '\n'
            << (settings_.sorting_mode == SortingMode::MU_PLUS_NU_PARETO ? "MUPLUSNU" : "MUCOMMANU")
            << " selection." << '\n'
            << GEM_WARNING;
    }

    if(not this->isRestart_() and this->globalStepWidth_() and
       settings_.stall_counter_threshold != 0) {
        GEM_LOGGER
            << "stall_counter_threshold is " << settings_.stall_counter_threshold
            << ", but it has no effect on the common step width of step_control "
            << Gem::Common::enumName(settings_.step_control)
            << ", which reacts to a stall itself. The stall action resets the adaption state "
               "of the int32 and bool groups only."
            << '\n'
            << GEM_WARNING;
    }

    // Mirror the chosen knobs onto the OA-owned config so the kernels read them.
    installStepController();
}

/******************************************************************************/
/** @brief Whether one global step width steers all floating-point groups @return It */
bool GType::globalStepWidth_() const {
    return settings_.step_control == StepControl::ONE_FIFTH or
           settings_.step_control == StepControl::CSA;
}

/******************************************************************************/
/**
 * @brief The stall action. Under ONE_FIFTH and CSA the floating-point groups keep the one step width all
 * individuals share: the controller is the reaction to a stall. The int32 and bool groups adapt
 * themselves under every step control and are reset as under the others.
 */
void GType::actOnStalls_() {
    if(not this->globalStepWidth_()) {
        GParentChildAlgorithm::actOnStalls_();
        return;
    }
    for(auto const &parent :
        population() | std::views::take(this->nParents()) | std::views::drop(1)) {
        seedDiscreteAdaptionState(parent->scratch(), this->adaption_config_.value());
    }
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: the slots' adaption state (GParentChildAlgorithm) and, for the global
 * step-size controllers ONE_FIFTH / CSA, the global sigma -- seeded from a representative sigma in the
 * slots' scratch, the config's seed sigma -- and an empty evolution path.
 */
void GType::initRunState_() {
    GParentChildAlgorithm::initRunState_();
    metropolis_t_ = settings_.metropolis_temperature;

    if(this->globalStepWidth_()) {
        p_sigma_ = 0.;
        global_sigma_ = readRepresentativeSigma(
            population().at(0)->scratch(),
            this->adaption_config_.value(),
            1.
        );
        this->clampGlobalSigma_();
    }
}

/******************************************************************************/
/**
 * @brief Writes the numbers of the automatic self-adaption rates into the run's configuration: under
 * SELF_ADAPT_SCALED the dimension-scaled rate with learning_rate_c, under SELF_ADAPT the unscaled one
 * (GParentChildAlgorithm); a given rate is used as written. Under ONE_FIFTH and CSA the global step width replaces
 * the rates of the floating-point groups: the log counts the given ones it does not use, and a bi-Gauss
 * group, which the global step width does not reach, is refused.
 *
 * @param cfg The configuration of the run
 */
void GType::adoptAdaptionRates_(GAdaptionConfig &cfg) const {
    const StepControl sc = settings_.step_control;
    if(this->globalStepWidth_()) {
        // One global step width replaces the per-group self-adaption of the floating-point groups
        lowerAutomaticMinSigma(cfg);
        const AdaptionRateCounts counts = resolveAutomaticRates(cfg);
        const std::string mode = Gem::Common::enumName(sc);
        checkThat(
            counts.bigauss == 0,
            "Algorithm \"",
            algorithmMnemonic(),
            "\": step_control ",
            mode,
            " steers one global step width of the Gauss groups, but the adaption configuration "
            "has ",
            counts.bigauss,
            " bi-Gauss group(s), which would neither self-adapt nor follow it. Choose step_control "
            "SELF_ADAPT or SELF_ADAPT_SCALED, or give these groups a Gauss adaptor."
        );
        if(counts.given_fp > 0) {
            GEM_LOGGER
                << "Algorithm \"" << algorithmMnemonic() << "\": step_control " << mode
                << " steers one global step width, so the sigma_sigma given on " << counts.given_fp
                << " floating-point group(s) is not used. Leave it automatic (OA::AUTOMATIC, "
                   "\"auto\" in a file), or choose step_control SELF_ADAPT or "
                   "SELF_ADAPT_SCALED to use it."
                << '\n'
                << GEM_LOGGING;
        }
        AdaptionRateCounts stated = counts; // the global step width replaces these rates
        stated.automatic_single = stated.automatic_shared = 0;
        logAutomaticRates_(stated, cfg, std::nullopt, "");
        return;
    }
    if(sc == StepControl::SELF_ADAPT) {
        GParentChildAlgorithm::adoptAdaptionRates_(cfg);
        return;
    }
    const double c = settings_.learning_rate_c;
    logAutomaticRates_(
        resolveAutomaticRates(cfg, c),
        cfg,
        c,
        std::format(
            " (step_control SELF_ADAPT_SCALED: learning_rate_c {} over {} adapted values)",
            c,
            adaptedDimension(cfg)
        )
    );
}

/******************************************************************************/
/**
 * @brief Installs the chosen step controller onto the OA-owned adaption config (which adjustPopulation_()
 * adopted). The self-adaptive modes use the per-group rates adoptAdaptionRates_() resolved; for ONE_FIFTH / CSA the per-group log-normal self-adaption is suppressed (the global controller
 * owns sigma) and the global sigma -- seeded by initRunState_() or held by the checkpoint of a resumed
 * run -- is pushed into every slot.
 */
void GType::installStepController() {
    auto &cfg = this->adaption_config_.value(); // changed below: this run's own copy
    controller_dim_ = adaptedDimension(cfg);

    switch(settings_.step_control) {
    case StepControl::SELF_ADAPT:
    case StepControl::SELF_ADAPT_SCALED:
        // Per-group self-adaption with the rates adoptAdaptionRates_() resolved
        break;

    case StepControl::ONE_FIFTH:
    case StepControl::CSA: {
        // The global controller owns sigma: stop the per-group log-normal self-adaption.
        suppressPerGroupSigmaSelfAdaption(cfg);
        last_p_success_.reset();
        // Push the global sigma into every slot so the first adaption uses it uniformly.
        for(auto const &slot : population()) {
            writeGlobalSigma(slot->scratch(), cfg, global_sigma_);
        }
    } break;
    }
}

/******************************************************************************/
/**
 * @brief Drives the single-global-sigma controllers (ONE_FIFTH / CSA) once per generation, after the new
 * parents have been selected. A no-op for the self-adaptive modes (their sigma lives in the per-group
 * state and is recombined / log-normally self-adapted by the kernels).
 *
 * - ONE_FIFTH: estimate the success rate as the fraction of children at least as good as their own parent
 *   and apply the 1/5 success rule (sigma *= exp((p_success - 1/5) / (1 + d)) with a damping
 *   d = 0.2). Since the number of trials per generation is large, this is a stable, well-behaved
 *   global step controller.
 * - CSA: a scalar evolution-path proxy accumulates the normalized deviation of the success rate
 *   from 1/5, (p_success - 1/5) / (1 - 1/5); sigma is then driven up when the path is consistently
 *   positive and down otherwise (sigma *= exp(0.3 * p_sigma)). This is the O(1) scalar analogue of
 *   the vector CSA evolution path, sufficient for an isotropic global sigma.
 *
 * An iteration without a child to measure (all made by cross-over, failed or late) says nothing about the
 * step width: sigma and the path stay as they are.
 *
 * The updated global sigma is clamped to a sane range and pushed into every slot's scratch so the next
 * generation's adaption (and the children cloned from these parents) uses it.
 */
void GType::measureOffspringSuccess_() {
    if(not this->globalStepWidth_()) {
        return;
    }
    last_p_success_.reset();
    // The first generation has no meaningful parent-child lineage yet (comma mode even sorts as plus in
    // iteration 0); skip -- driveGlobalSigmaController() will hold sigma until we have a real measurement.
    if(this->inFirstIteration() || this->empty()) {
        return;
    }

    // At this point selection has NOT yet run: the parents that produced this generation's children sit
    // at [0, n_parents) and the children at [n_parents, size()). The success signal is the fraction of
    // children AT LEAST AS GOOD AS THEIR OWN PARENT -- measured per offspring, pre-selection. A child equal
    // to its parent counts as a success (the (1+1)-ES rule f(child) <= f(parent), Kern et al. 2004), so
    // sigma grows on a plateau instead of shrinking to its lower clamp.
    // Each child records the population position of the parent it descended from (set during
    // recombination), so we compare the child's fitness against exactly that parent's fitness. This is a
    // monotone, well-posed signal in every sorting mode (unlike "survivors vs. last generation's best",
    // whose reference degrades when sigma overshoots under comma selection and drives sigma to run away).
    const std::size_t np = this->nParents();
    std::size_t n_children = 0;
    std::size_t n_success = 0;
    for(std::size_t ci = np; ci < this->size(); ++ci) {
        const auto &traits =
            population().at(ci)->template personalityTraits<GParentChildPersonalityTraits>();
        if(not traits.parentIdSet()) {
            // No parent of its own: a cross-over child, a copy in the slot of a failed evaluation
            // (repairSlots_()), a late return -- leave it out of the estimate
            continue;
        }
        const std::size_t parent_id = traits.parentId();
        if(parent_id >= np) {
            continue; // defensive: a stale/out-of-range id cannot be scored against a current parent
        }
        ++n_children;
        if(isBetterOrEqual(*population().at(ci), *population().at(parent_id))) {
            ++n_success;
        }
    }
    if(n_children > 0) {
        last_p_success_ = static_cast<double>(n_success) / static_cast<double>(n_children);
    }
}

/******************************************************************************/
/**
 * @brief Clamps the global sigma to the authored per-group sigma band, so that the controller can never
 * explode or collapse. In the normalized coordinate model sigma is a fraction of the parameter range, so
 * the max_sigma of the configuration is the meaningful ceiling; the floor is globalMinSigma().
 */
void GType::clampGlobalSigma_() {
    const double upper = readRepresentativeMaxSigma(this->adaption_config_.value(), 0.5);
    const double lower = std::min(globalMinSigma(this->adaption_config_.value()), upper);
    global_sigma_ = std::clamp(global_sigma_, lower, upper);
}

/******************************************************************************/

void GType::driveGlobalSigmaController() {
    if(not this->globalStepWidth_()) {
        return;
    }
    const auto &cfg = this->adaption_config_.value();

    // The success rate was measured before selection reordered the population (measureOffspringSuccess_):
    // the fraction of children at least as good as their own parent -- the Rechenberg signal. There is
    // none without a child to measure, and in the first generation of a run (warm-up); a run resumed from
    // a checkpoint has a parent-child lineage in its first generation and measures it.
    if(last_p_success_) {
        const double p_success = *last_p_success_;
        if(settings_.step_control == StepControl::ONE_FIFTH) {
            // Rechenberg 1/5 success rule: grow sigma while more than 1/5 of the offspring are at least
            // as good as their parent, shrink it otherwise. A responsive damping lets sigma track the success rate.
            constexpr double TARGET = 1. / 5.;
            constexpr double DAMPING = 0.2;
            global_sigma_ *= std::exp((p_success - TARGET) / (1. + DAMPING));
        }
        else { // CSA (scalar success-rate path)
            // A scalar evolution path that accumulates the success-rate deviation from the 1/5 target.
            // This is the O(1) analogue of the CSA evolution path: a persistently > 1/5 success rate
            // pushes the path positive (grow sigma); a persistently < 1/5 rate pushes it negative
            // (shrink). The cumulation constant gives it memory; the damping keeps each step mild.
            const double n = std::max<double>(1., static_cast<double>(controller_dim_));
            const double c_sigma =
                1. / (1. + std::sqrt(n) / 4.); // O(1/sqrt(n)) time constant, floored
            constexpr double TARGET = 1. / 5.;
            const double signal = (p_success - TARGET) / (1. - TARGET); // in [-0.25, +1]
            p_sigma_ = ((1. - c_sigma) * p_sigma_) + (std::sqrt(c_sigma * (2. - c_sigma)) * signal);
            global_sigma_ *= std::exp(0.3 * p_sigma_);
        }
    }

    this->clampGlobalSigma_();

    // Push the new global sigma into every slot (parents now at the front; children get it on the next
    // recombine via the whole-slot copy, but writing all slots keeps the state coherent for telemetry).
    for(auto const &slot : population()) {
        writeGlobalSigma(slot->scratch(), cfg, global_sigma_);
    }
}

/******************************************************************************/
/**
 * @brief Recombination, then (optionally) intermediate recombination of the per-individual sigma.
 *
 * The base recombine() copies the chosen parent's whole slot (sigma scratch included) into each child,
 * so each child inherits exactly ONE parent's sigma. For the per-individual-sigma modes (SELF_ADAPT /
 * SELF_ADAPT_SCALED) we additionally average the surviving parents' sigma into every child, group
 * by group: the child's sigma in Gauss group i becomes the mean of the parents' sigmas in group i,
 * clamped to group i's [min_sigma, max_sigma] (recombineSigmaPerGroup()). This is the "intermediate
 * recombination of sigma" the classic GParentChildAlgorithm lacks, which reduces sigma's variance and markedly
 * improves fine convergence. A no-op for the global-sigma modes (every slot already shares one
 * sigma), with a single parent, and when sigma-recombination is disabled.
 */
void GType::recombine() {
    GParentChildAlgorithm::recombine();

    if(not settings_.recombine_sigma) {
        return;
    }
    if(this->globalStepWidth_()) {
        return; // all individuals share one sigma already
    }
    const auto &cfg = this->adaption_config_.value();

    const std::size_t np = this->nParents();
    if(np < 2) {
        return; // nothing to average with a single parent
    }

    // Children are at [np, size()).
    std::span<const std::unique_ptr<Genome::GGenome>> const population(this->population());
    recombineSigmaPerGroup(population.first(np), population.subspan(np), cfg);
}

/******************************************************************************/
// Selection helpers (verbatim from GEvolutionaryAlgorithm).
/******************************************************************************/

void GType::sortMuPlusNuMode() {
    // Best first over parents and children; of a tied parent and child the child wins, because the
    // children are moved in front of the parents before the stable sort
    auto &population = this->population();
    std::ranges::rotate(population, population.begin() + this->runParents_());
    std::ranges::stable_sort(population, GBestFirst{});
}

/******************************************************************************/

void GType::sortMuCommaNuMode() {
    //! [algo-ea:comma-selection]
    // The children best first; tied children keep their order
    std::ranges::stable_sort(
        population().begin() + this->runParents_(),
        population().end(),
        GBestFirst{}
    );

    std::swap_ranges(
        population().begin(),
        population().begin() + this->runParents_(),
        population().begin() + this->runParents_()
    );
    //! [algo-ea:comma-selection]
}

/******************************************************************************/

void GType::sortMuCommaNuKeepBestMode() {
    // The children best first; tied children keep their order
    std::ranges::stable_sort(
        population().begin() + this->runParents_(),
        population().end(),
        GBestFirst{}
    );

    // The best child replaces the best parent also when the two are equal
    if(isBetterOrEqual(*population().at(this->runParents_()), *population().front())) {
        std::swap_ranges(
            population().begin(),
            population().begin() + this->runParents_(),
            population().begin() + this->runParents_()
        );
    }
    else {
        std::swap_ranges(
            population().begin() + 1,
            population().begin() + this->runParents_(),
            population().begin() + this->runParents_()
        );
    }
}

/******************************************************************************/

void GType::selectParetoParents(bool include_parents) {
    const std::size_t sz = this->size();
    const std::size_t start = include_parents ? static_cast<std::size_t>(0) : this->runParents_();

    // Rank the eligible individuals (the whole population for mu+nu, only the children for mu,nu) by the
    // shared NSGA-II order: non-dominated front first, ties within a front broken by DECREASING crowding
    // distance. The leading n_parents become the survivors. Crowding makes an over-full front keep a
    // well-SPREAD subset, which keeps the coverage of the trade-off surface.
    std::vector<const Genome::GGenome *> eligible;
    eligible.reserve(sz - start);
    for(std::size_t i = start; i < sz; ++i) {
        eligible.push_back(&(*population().at(i)));
    }
    const std::vector<std::size_t> order =
        nonDominatedRank(eligible); // best-first, local to [start, sz)

    // Rebuild the population: eligible individuals in NSGA-II order (so [0, n_parents) are the survivors),
    // then -- for mu,nu -- the discarded old parents at the tail (overwritten by the next recombination).
    std::vector<std::unique_ptr<Genome::GGenome>> reordered;
    reordered.reserve(sz);
    for(std::size_t const local : order) {
        reordered.push_back(std::move(population()[start + local]));
    }
    if(not include_parents) {
        std::ranges::move(
            population() | std::views::take(this->runParents_()),
            std::back_inserter(reordered)
        );
    }
    population() = std::move(reordered);

    // Order the surviving parent block by the min-only scalar fitness -- the EA convention (parent[0] is
    // the single-objective best for reporting, and the rank drives the recombination weighting). The
    // NSGA-II step already decided WHICH mu survive; this only orders that block.
    std::ranges::stable_sort(
        population().begin(),
        population().begin() + this->runParents_(),
        GBestFirst{}
    );
}

/******************************************************************************/

void GType::sortMuPlusNuParetoMode() {
    // init() has warned that a single criterion makes the Pareto selection a plain one
    if(not(*population().begin())->hasMultipleFitnessCriteria()) {
        this->sortMuPlusNuMode();
        return;
    }
    // mu+nu: parents AND children compete for the mu survivor slots.
    this->selectParetoParents(/* include_parents = */ true);
}

/******************************************************************************/

void GType::sortMuCommaNuParetoMode() {
    // init() has warned that a single criterion makes the Pareto selection a plain one
    if(not(*population().begin())->hasMultipleFitnessCriteria()) {
        this->sortMuCommaNuMode();
        return;
    }
    // mu,nu: only the children compete; the old parents are discarded.
    this->selectParetoParents(/* include_parents = */ false);
}

/******************************************************************************/
/**
 * One iteration, and the best fitness it evaluated or kept: that of the individuals the archives take.
 *
 * @return The best fitness of the iteration
 */
Fitness GType::cycleLogic_() {
    Fitness const best_parent = GParentChildAlgorithm::cycleLogic_();
    return this->nReported_() > this->nParents() ? bestFitness(population()) : best_parent;
}

/******************************************************************************/
/**
 * How many individuals, from the first on, stand for an iteration: the best fitness it reports is theirs.
 * In the Pareto modes it is the whole population, whose front the archives take; the best by the first
 * criterion is on that front. With a single criterion the best that an iteration evaluated or kept is
 * always a parent after the selection, with one exception: the first iteration of a run evaluates the start
 * parents too, and under METROPOLIS_SINGLE a worse child may replace them. In a later iteration a replaced
 * parent is neither evaluated nor kept, and it is in the global archive already.
 *
 * @return The number of parents, or the size of the population
 */
std::size_t GType::nReported_() const {
    bool const whole =
        this->usesEveryCriterion_() ||
        (settings_.sorting_mode == SortingMode::METROPOLIS_SINGLE && this->inFirstIteration());
    return whole ? this->size() : this->nParents();
}

/******************************************************************************/
/**
 * The Metropolis replacement: the i-th best child replaces the i-th parent if it is at least as good,
 * otherwise with the probability exp(-(f_child - f_parent) / T) on the min-only fitness; the new
 * parents are sorted best first and the temperature falls by metropolis_cooling, floored at the
 * smallest normalized double so that it stays positive.
 */
void GType::sortMetropolisMode() {
    //! [algo-ea:metropolis-selection]
    // The children best first, so that the n_parents best stand right behind the parents; tied
    // children keep their order
    std::ranges::stable_sort(
        population().begin() + this->runParents_(),
        population().end(),
        GBestFirst{}
    );

    for(std::size_t i = 0; i < this->runParents_(); ++i) {
        double const f_parent = minOnlyTransformedFitness(*population().at(i));
        double const f_child = minOnlyTransformedFitness(*population().at(this->runParents_() + i));
        // A child at least as good is tested before the difference is formed, which for two equal
        // infinities would be NaN
        if(f_child <= f_parent or this->uniform_real_distribution_(this->gr_) <
                                      std::exp(-(f_child - f_parent) / metropolis_t_)) {
            // They change places: a replaced start parent still has to reach the archive
            std::swap(population().at(i), population().at(this->runParents_() + i));
        }
    }

    // A worse child may have replaced a parent
    std::ranges::stable_sort(
        population().begin(),
        population().begin() + this->runParents_(),
        GBestFirst{}
    );

    metropolis_t_ =
        std::max(metropolis_t_ * settings_.metropolis_cooling, std::numeric_limits<double>::min());
    //! [algo-ea:metropolis-selection]
}

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change and its sorting scheme.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GType::modifyForTest() {
    GOptimizationAlgorithmBase::modifyForTest();
    if(SortingMode::MU_PLUS_NU_SINGLE == this->settings().sorting_mode) {
        this->settings().sorting_mode = SortingMode::MU_COMMA_NU_SINGLE;
    }
    else {
        this->settings().sorting_mode = SortingMode::MU_PLUS_NU_SINGLE;
    }
    return true;
}

/******************************************************************************/

std::ostream &operator<<(std::ostream &os, const GEvolutionaryAlgorithm &pop) {
    os << '\n' << '\n';
    for(auto it = pop.begin(); it != pop.begin() + pop.nParents(); ++it) {
        os << (*it)->rawFitness() << " " << (*it)->transformedFitness() << '\n';
    }
    os << "***************************************" << '\n';

    return os;
}

/******************************************************************************/

} // namespace Gem::Geneva::OptimizationAlgorithms
