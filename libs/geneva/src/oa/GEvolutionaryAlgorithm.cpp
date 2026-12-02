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
#include "common/GScopeExit.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm_PersonalityTraits.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GParChild.hpp"
#include "geneva/oa/GParetoTools.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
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
    const bool comma = s.sorting_mode == sortingMode::MUCOMMANU_SINGLEEVAL ||
                       s.sorting_mode == sortingMode::MUNU1PRETAIN_SINGLEEVAL ||
                       s.sorting_mode == sortingMode::MUCOMMANU_PARETO;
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
 * @brief Refuses settings that do not fit: those of GParChild, and a population size the sorting
 * scheme cannot select from
 */
void GEvolutionaryAlgorithmSettings::check() const {
    GParChildSettings::check();
    checkPopulationFits(*this, population_size);
}

/******************************************************************************/

void GType::resetToOptimizationStart_() {
    GParChild::resetToOptimizationStart_();
}

/******************************************************************************/

/******************************************************************************/

void GType::extractCurrentParetoIndividuals(
    std::vector<std::unique_ptr<Genome::GGenome>> &pareto_inds
) {
    pareto_inds.clear();
    // An individual is on the (first) Pareto front iff no other individual strictly dominates it. Computed
    // directly here via the shared paretoDominates(), so the best-archive does not depend on any
    // selection-time tagging.
    const std::size_t sz = this->size();
    for(std::size_t i = 0; i < sz; ++i) {
        bool dominated = false;
        for(std::size_t j = 0; j < sz; ++j) {
            if(i != j && paretoDominates((*this->at(j)), (*this->at(i)))) {
                dominated = true;
                break;
            }
        }
        if(not dominated) {
            pareto_inds.push_back(this->at(i)->clone<Genome::GGenome>());
        }
    }
}

/******************************************************************************/

Gem::Courtier::submission_status_t
GType::evaluatePopulationRange_(std::size_t start, std::size_t end) {
    if(inline_evaluation_) {
        // process() throws when an evaluation fails, so every item it returns from is evaluated
        end = std::min(end, this->size());
        if(start < end) {
            this->countEvaluations_(end - start);
        }
        for(std::size_t i = start; i < end; ++i) {
            this->at(i)->process();
        }
        return Gem::Courtier::submission_status_t{.is_complete = true, .has_errors = false};
    }
    return this->workOnPopulation(start, end);
}

/******************************************************************************/

std::vector<TunableParam> GType::tunableManifest() {
    namespace Knob = ea_tunable;
    // The keys of amalgamation and of the two start positions predate the knobs' names
    return {
        // The upper bound of the parents does not exceed the lower bound of the children, so that
        // every point of the search space fits a comma selection (2 * n_parents <= population)
        {.name = Knob::n_parents,
         .is_integer = true,
         .init = 1.,
         .lower = 1.,
         .upper = 5.,
         .description = "number of parents",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::n_children,
         .is_integer = true,
         .init = 100.,
         .lower = 5.,
         .upper = 250.,
         .description = "number of children",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::amalgamation,
         .is_integer = false,
         .init = 0.,
         .lower = 0.,
         .upper = 1.,
         .description = "likelihood that a child is created by cross-over",
         .config_key = "amalgamation_lklh",
         .fixed_range = false},
        {.name = Knob::min_ad_prob,
         .is_integer = false,
         .init = 0.,
         .lower = 0.,
         .upper = 0.1,
         .description = "lower bound of the adaption probability",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::ad_prob_range,
         .is_integer = false,
         .init = 0.9,
         .lower = 0.1,
         .upper = 0.9,
         .description = "range of the adaption probability above its lower bound",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::ad_prob_start_pct,
         .is_integer = false,
         .init = 1.,
         .lower = 0.,
         .upper = 1.,
         .description = "start of the adaption probability within its range",
         .config_key = "ad_prob_start_percentage",
         .fixed_range = true},
        {.name = Knob::adapt_ad_prob,
         .is_integer = false,
         .init = 0.1,
         .lower = 0.,
         .upper = 1.,
         .description = "strength of the adaption probability's self-adaption",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::min_sigma,
         .is_integer = false,
         .init = 0.001,
         .lower = 0.001,
         .upper = 0.09999,
         .description = "lower bound of sigma",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::sigma_range,
         .is_integer = false,
         .init = 0.2,
         .lower = 0.1,
         .upper = 0.9,
         .description = "range of sigma above its lower bound",
         .config_key = "",
         .fixed_range = false},
        {.name = Knob::sigma_range_pct,
         .is_integer = false,
         .init = 1.,
         .lower = 0.,
         .upper = 1.,
         .description = "start of sigma within its range",
         .config_key = "sigma_range_percentage",
         .fixed_range = true},
        {.name = Knob::sigma_sigma,
         .is_integer = false,
         .init = 0.1,
         .lower = 0.,
         .upper = 1.,
         .description = "strength of sigma's self-adaption",
         .config_key = "",
         .fixed_range = false}
    };
}

/******************************************************************************/

/**
 * @brief Adds the iteration's bests to the global archive. In the single-criterion modes these are
 * the parents. In the Pareto modes the archive keeps the non-dominated individuals of the whole run:
 * it becomes the non-dominated subset of its own members and the current Pareto front, so a member
 * leaves only when a later individual dominates it. The archive's own rules then apply as in every
 * mode: one entry per set of parameter values, and beyond its size the worst by the primary
 * criterion are dropped (and forgotten: a later individual they would have dominated may enter).
 *
 * @param best_individuals The global archive
 */
void GType::updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) {
    constexpr bool DO_NOT_REPLACE = false;

    checkThat(not this->empty(), "Tried to retrieve the best individuals of an empty population");

    switch(settings_.sorting_mode) {
    case sortingMode::MUPLUSNU_SINGLEEVAL:
    case sortingMode::MUNU1PRETAIN_SINGLEEVAL:
    case sortingMode::MUCOMMANU_SINGLEEVAL:
        best_individuals.addClone(
            this->data_cnt_.begin(),
            this->data_cnt_.begin() + this->getNParents(),
            DO_NOT_REPLACE
        );
        break;

    case sortingMode::MUPLUSNU_PARETO:
    case sortingMode::MUCOMMANU_PARETO: {
        // extractCurrentParetoIndividuals() already hands out fresh clones, so the archive takes
        // those over rather than cloning them a second time.
        std::vector<std::unique_ptr<Genome::GGenome>> pareto_inds;
        this->extractCurrentParetoIndividuals(pareto_inds);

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

        std::size_t const max_size = best_individuals.getMaxSize();
        if(paretoArchiveTrim::PRIMARY == settings_.pareto_archive_trim || 0 == max_size) {
            best_individuals.add(std::move(pareto_inds), DO_NOT_REPLACE); // the queue trims
            break;
        }

        // The other trims: the front joins without a limit (the queue's same-entry rule still
        // applies), then the trim chooses who stays. The members held before come first, the
        // newcomers after them.
        std::vector<Genome::GGenome const *> members;
        for(auto const &held : best_individuals) {
            members.push_back(&held);
        }
        best_individuals.setMaxSize(0);
        Gem::Common::GScopeExit const restore_size{[&best_individuals, max_size] {
            best_individuals.setMaxSize(max_size);
        }};
        best_individuals.add(std::move(pareto_inds), DO_NOT_REPLACE);
        for(auto const &held : best_individuals) {
            if(not std::ranges::contains(members, &held)) {
                members.push_back(&held);
            }
        }
        if(members.size() > max_size) {
            std::vector<Genome::GGenome const *> kept;
            switch(settings_.pareto_archive_trim) {
            case paretoArchiveTrim::PRIMARY: // not reached: the queue trims above
                kept = std::move(members);
                break;
            case paretoArchiveTrim::CROWDING:
                kept = trimByCrowding(std::move(members), max_size);
                break;
            case paretoArchiveTrim::HYPERVOLUME:
                kept = trimByHypervolume(std::move(members), max_size);
                break;
            case paretoArchiveTrim::EPSILON:
                kept = trimByEpsilonBoxes(std::move(members), max_size);
                break;
            }
            best_individuals.eraseIf([&kept](Genome::GGenome const &held) {
                return not std::ranges::contains(kept, &held);
            });
        }
    } break;
    }
}

/******************************************************************************/

void GType::updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) {
    // The archive describes this iteration only: its content is replaced, in every mode
    constexpr bool REPLACE = true;

    checkThat(not this->empty(), "Tried to retrieve the best individuals of an empty population");

    switch(settings_.sorting_mode) {
    case sortingMode::MUPLUSNU_SINGLEEVAL:
    case sortingMode::MUNU1PRETAIN_SINGLEEVAL:
    case sortingMode::MUCOMMANU_SINGLEEVAL: {
        best_individuals.addClone(
            this->data_cnt_.begin(),
            this->data_cnt_.begin() + this->getNParents(),
            REPLACE
        );
    } break;

    case sortingMode::MUPLUSNU_PARETO:
    case sortingMode::MUCOMMANU_PARETO: {
        // See updateGlobalBestsPQ_(): the extracted individuals are already clones.
        std::vector<std::unique_ptr<Genome::GGenome>> pareto_inds;
        this->extractCurrentParetoIndividuals(pareto_inds);
        best_individuals.add(std::move(pareto_inds), REPLACE);
    } break;
    }
}

/******************************************************************************/

void GType::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    GParChild::addConfigurationOptions_(gpb);
    Gem::Common::registerFileSettings(gpb, settings_);
}

/******************************************************************************/

void GType::populationSanityChecks_() const {
    // The population the run holds (check() applied the rule to the setting)
    checkPopulationFits(settings_, this->getPopulationSize());
}

/******************************************************************************/

void GType::evaluatePopulation_() {
    const std::tuple<std::size_t, std::size_t> range = getEvaluationRange_();

    GEM_DEBUG_CHECK(
        std::ranges::all_of(
            *this | std::views::drop(this->getNParents()),
            [](auto const &ind_ptr) { return ind_ptr->is_due_for_processing(); }
        ),
        "a child in range ",
        std::get<0>(range),
        " - ",
        std::get<1>(range),
        " is not due for processing"
    );

    // The population may be larger than its size: the first iteration of a later algorithm of a
    // GOptimizer chain holds every individual the one before handed over, and selectBest_() reduces
    // it.
    checkThat(
        this->size() >= this->getDefaultPopulationSize(),
        "population size ",
        this->size(),
        " is smaller than ",
        this->getDefaultPopulationSize()
    );

    // The parents (evaluated in the first iteration only) may not be replaced by a substitute when
    // their evaluation fails: a failed parent is evaluated again within the policy's budgets, or the
    // run ends. A child may be.
    for(std::size_t i = std::get<0>(range); i < std::get<1>(range); ++i) {
        this->at(i)->setSubstitutable(i >= this->getNParents());
    }

    const auto status = this->evaluatePopulationRange_(std::get<0>(range), std::get<1>(range));

    // Only an evaluation outside courtier (the meta-EA's) can leave unusable individuals behind
    this->discardUnusableItems_(status);

    fixAfterJobSubmission();
}

/******************************************************************************/

void GType::selectBest_() {
    checkThat(
        this->size() - settings_.n_parents >= this->getDefaultNChildren(),
        "Too few children: ",
        this->size() - this->getNParents(),
        " < ",
        this->getDefaultNChildren()
    );

    // Measure the offspring success rate (children vs. their OWN parent) NOW, while the population is
    // still laid out as parents [0, np) + children [np, size) -- i.e. before the sort below reorders
    // it. driveGlobalSigmaController() (called at the end, after selection) consumes the stored value.
    this->measureOffspringSuccess_();

    switch(settings_.sorting_mode) {
    case sortingMode::MUPLUSNU_SINGLEEVAL: {
        this->sortMuPlusNuMode();
    } break;

    case sortingMode::MUNU1PRETAIN_SINGLEEVAL: {
        if(1 == settings_.n_parents || this->inFirstIteration()) {
            this->sortMuPlusNuMode();
        }
        else {
            this->sortMunu1pretainMode();
        }
    } break;

    case sortingMode::MUCOMMANU_SINGLEEVAL: {
        if(this->inFirstIteration()) {
            this->sortMuPlusNuMode();
        }
        else {
            this->sortMuCommaNuMode();
        }
    } break;

    case sortingMode::MUPLUSNU_PARETO:
        this->sortMuPlusNuParetoMode();
        break;

    case sortingMode::MUCOMMANU_PARETO: {
        if(this->inFirstIteration()) {
            this->sortMuPlusNuParetoMode();
        }
        else {
            this->sortMuCommaNuParetoMode();
        }
    } break;
    }

    this->markParents();

    checkThat(
        this->size() >= this->getDefaultPopulationSize(),
        "population size ",
        this->size(),
        " is smaller than ",
        this->getDefaultPopulationSize()
    );

    this->resize(this->getNParents() + this->getDefaultNChildren());

    // Drive the global-sigma controller (a no-op for the self-adaptive modes), now that the new parents
    // have been selected and sit at the front of the population.
    this->driveGlobalSigmaController();
}

/******************************************************************************/

std::shared_ptr<GPersonalityTraits> GType::getPersonalityTraits_() const {
    return std::make_shared<personality_traits_type>();
}

/******************************************************************************/
// Step-control machinery
/******************************************************************************/

void GType::init() {
    GParChild::init();

    // Mirror the chosen knobs onto the OA-owned config so the kernels read them.
    installStepController();
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: the slots' adaption state (GParChild) and, for the global
 * step-size controllers ONE_FIFTH / CSA, the global sigma -- seeded from a representative sigma in the
 * slots' scratch, the config's seed sigma -- and an empty evolution path.
 */
void GType::initRunState_() {
    GParChild::initRunState_();

    if(this->adaption_config_ and (settings_.step_control == stepControl::ONE_FIFTH or
                                   settings_.step_control == stepControl::CSA)) {
        p_sigma_ = 0.;
        global_sigma_ =
            this->empty()
                ? 1.
                : readRepresentativeSigma(this->at(0)->scratch(), *this->adaption_config_, 1.);
    }
}

/******************************************************************************/
/**
 * @brief Writes the numbers of the automatic self-adaption rates into the run's configuration: under
 * SELF_ADAPT_SCALED the dimension-scaled rate with learning_rate_c, under SELF_ADAPT the unscaled one
 * (GParChild); a given rate is used as written. Under ONE_FIFTH and CSA the global step width replaces
 * the rates of the floating-point groups: the log counts the given ones it does not use, and a bi-Gauss
 * group, which the global step width does not reach, is refused.
 *
 * @param cfg The configuration of the run
 */
void GType::adoptAdaptionRates_(GAdaptionConfig &cfg) const {
    const stepControl sc = settings_.step_control;
    if(sc == stepControl::ONE_FIFTH or sc == stepControl::CSA) {
        // One global step width replaces the per-group self-adaption of the floating-point groups
        const AdaptionRateCounts counts = cfg.resolveAutomaticRates();
        const std::string mode = Gem::Common::enumName(sc);
        checkThat(
            counts.bigauss == 0,
            "Algorithm \"",
            getAlgorithmMnemonic(),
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
                << "Algorithm \"" << getAlgorithmMnemonic() << "\": step_control " << mode
                << " steers one global step width, so the sigma_sigma given on " << counts.given_fp
                << " floating-point group(s) is not used. Leave it automatic (OA::automatic, "
                   "\"auto\" in a file), or choose step_control SELF_ADAPT or "
                   "SELF_ADAPT_SCALED to use it."
                << '\n'
                << GEM_LOGGING;
        }
        logAutomaticRates_({.automatic_int = counts.automatic_int}, cfg, std::nullopt, "");
        return;
    }
    if(sc == stepControl::SELF_ADAPT) {
        GParChild::adoptAdaptionRates_(cfg);
        return;
    }
    const double c = settings_.learning_rate_c;
    logAutomaticRates_(
        cfg.resolveAutomaticRates(c),
        cfg,
        c,
        std::format(
            " (step_control SELF_ADAPT_SCALED: learning_rate_c {} over {} adapted values)",
            c,
            cfg.adaptedDimension()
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
    const auto &cfg = this->adaption_config_;
    if(not cfg) {
        return; // a non-adapting / non-flat individual: nothing to install
    }

    controller_dim_ = cfg->adaptedDimension();

    switch(settings_.step_control) {
    case stepControl::SELF_ADAPT:
    case stepControl::SELF_ADAPT_SCALED:
        // Per-group self-adaption with the rates adoptAdaptionRates_() resolved
        break;

    case stepControl::ONE_FIFTH:
    case stepControl::CSA: {
        // The global controller owns sigma: stop the per-group log-normal self-adaption.
        cfg->suppressPerGroupSigmaSelfAdaption();
        last_p_success_ = 0.;
        // Push the global sigma into every slot so the first adaption uses it uniformly.
        for(auto const &slot : *this) {
            writeGlobalSigma(slot->scratch(), *cfg, global_sigma_);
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
 * - ONE_FIFTH: estimate the success rate as the fraction of children that beat the previous best parent
 *   and apply the Rechenberg rule (sigma *= exp((p_success - 1/5) / d) with a damping d ~ 1/3). Since the
 *   number of trials per generation is large, this is a stable, well-behaved global step controller.
 * - CSA: a scalar evolution-path proxy accumulates the SIGN of the generation's improvement; sigma is
 *   then driven up when the path is consistently positive (improving) and down otherwise. This is the
 *   O(1) scalar analogue of the vector CSA evolution path, sufficient for an isotropic global sigma.
 *
 * The updated global sigma is clamped to a sane range and pushed into every slot's scratch so the next
 * generation's adaption (and the children cloned from these parents) uses it.
 */
void GType::measureOffspringSuccess_() {
    if(settings_.step_control != stepControl::ONE_FIFTH &&
       settings_.step_control != stepControl::CSA) {
        return;
    }
    last_p_success_ = 0.;
    // The first generation has no meaningful parent-child lineage yet (comma mode even sorts as plus in
    // iteration 0); skip -- driveGlobalSigmaController() will hold sigma until we have a real measurement.
    if(this->inFirstIteration() || this->empty()) {
        return;
    }

    // At this point selection has NOT yet run: the parents that produced this generation's children sit
    // at [0, n_parents) and the children at [n_parents, size()). Rechenberg's success signal is the
    // fraction of children that IMPROVED ON THEIR OWN PARENT -- measured per offspring, pre-selection.
    // Each child records the population position of the parent it descended from (set during
    // recombination), so we compare the child's fitness against exactly that parent's fitness. This is a
    // monotone, well-posed signal in every sorting mode (unlike "survivors vs. last generation's best",
    // whose reference degrades when sigma overshoots under comma selection and drives sigma to run away).
    const std::size_t np = this->getNParents();
    std::size_t n_children = 0;
    std::size_t n_success = 0;
    for(std::size_t ci = np; ci < this->size(); ++ci) {
        const auto traits =
            this->at(ci)->template getPersonalityTraits<GBaseParChildPersonalityTraits>();
        if(not traits->parentIdSet()) {
            continue; // no recorded lineage (e.g. a cross-over child) -- leave it out of the estimate
        }
        const std::size_t parent_id = traits->getParentId();
        if(parent_id >= np) {
            continue; // defensive: a stale/out-of-range id cannot be scored against a current parent
        }
        ++n_children;
        if(minOnly_transformed_fitness(*this->at(ci)) <
           minOnly_transformed_fitness(*this->at(parent_id))) {
            ++n_success;
        }
    }
    if(n_children > 0) {
        last_p_success_ = static_cast<double>(n_success) / static_cast<double>(n_children);
    }
}

/******************************************************************************/

void GType::driveGlobalSigmaController() {
    if(settings_.step_control != stepControl::ONE_FIFTH &&
       settings_.step_control != stepControl::CSA) {
        return;
    }
    const auto &cfg = this->adaption_config_;
    if(not cfg || this->empty()) {
        return;
    }

    // The success rate was measured before selection reordered the population (measureOffspringSuccess_):
    // the fraction of children that beat their own parent -- the textbook Rechenberg signal.
    const double p_success = last_p_success_;

    // Skip the first generation of a run (warm-up): measureOffspringSuccess_ leaves last_p_success_ at
    // 0 there, which would otherwise spuriously shrink sigma before any real signal exists. A run
    // resumed from a checkpoint has a parent-child lineage in its first generation and measures it.
    if(this->afterFirstIteration()) {
        if(settings_.step_control == stepControl::ONE_FIFTH) {
            // Rechenberg 1/5 success rule: grow sigma while more than 1/5 of the offspring improve on
            // their parent, shrink it otherwise. A responsive damping lets sigma track the success rate.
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

    // Clamp to the authored per-group sigma band so the controller can never explode or collapse. In the
    // normalized coordinate model sigma is a FRACTION of the parameter range, so the config's max_sigma is
    // the meaningful ceiling.
    const double max_sigma = readRepresentativeMaxSigma(*cfg, 0.5);
    global_sigma_ = std::clamp(global_sigma_, 1e-12, max_sigma);

    // Push the new global sigma into every slot (parents now at the front; children get it on the next
    // recombine via the whole-slot copy, but writing all slots keeps the state coherent for telemetry).
    for(auto const &slot : *this) {
        writeGlobalSigma(slot->scratch(), *cfg, global_sigma_);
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
 * recombination of sigma" the classic GParChild lacks, which reduces sigma's variance and markedly
 * improves fine convergence. A no-op for the global-sigma modes (every slot already shares one
 * sigma), with a single parent, and when sigma-recombination is disabled.
 */
void GType::recombine() {
    GParChild::recombine();

    if(not settings_.recombine_sigma) {
        return;
    }
    if(settings_.step_control != stepControl::SELF_ADAPT &&
       settings_.step_control != stepControl::SELF_ADAPT_SCALED) {
        return; // the global-sigma modes share one sigma already
    }
    const auto &cfg = this->adaption_config_;
    if(not cfg || this->empty()) {
        return;
    }

    const std::size_t np = this->getNParents();
    if(np < 2) {
        return; // nothing to average with a single parent
    }

    // Children are at [np, size()).
    std::span<const std::unique_ptr<Genome::GGenome>> const population(
        GOptimizationAlgorithmBase::data_cnt_
    );
    recombineSigmaPerGroup(population.first(np), population.subspan(np), *cfg);
}

/******************************************************************************/
// Selection helpers (verbatim from GEvolutionaryAlgorithm).
/******************************************************************************/

void GType::sortMuPlusNuMode() {
    std::ranges::partial_sort(
        GOptimizationAlgorithmBase::data_cnt_.begin(),
        GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents,
        GOptimizationAlgorithmBase::data_cnt_.end(),
        Gem::Common::ascendingNaNLast,
        [](const auto &p) static { return minOnly_transformed_fitness(*p); }
    );
}

/******************************************************************************/

void GType::sortMuCommaNuMode() {
    //! [algo-ea:comma-selection]
    std::ranges::partial_sort(
        GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents,
        GOptimizationAlgorithmBase::data_cnt_.begin() + 2 * settings_.n_parents,
        GOptimizationAlgorithmBase::data_cnt_.end(),
        Gem::Common::ascendingNaNLast,
        [](const auto &p) static { return minOnly_transformed_fitness(*p); }
    );

    std::swap_ranges(
        GOptimizationAlgorithmBase::data_cnt_.begin(),
        GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents,
        GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents
    );
    //! [algo-ea:comma-selection]
}

/******************************************************************************/

void GType::sortMunu1pretainMode() {
    std::ranges::partial_sort(
        GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents,
        GOptimizationAlgorithmBase::data_cnt_.begin() + 2 * settings_.n_parents,
        GOptimizationAlgorithmBase::data_cnt_.end(),
        Gem::Common::ascendingNaNLast,
        [](const auto &p) static { return minOnly_transformed_fitness(*p); }
    );

    double const best_child = minOnly_transformed_fitness(
        (*(*(GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents)))
    );
    double const best_parent =
        minOnly_transformed_fitness((*(*GOptimizationAlgorithmBase::data_cnt_.begin())));

    if(best_child < best_parent) {
        std::swap_ranges(
            GOptimizationAlgorithmBase::data_cnt_.begin(),
            GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents,
            GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents
        );
    }
    else {
        std::swap_ranges(
            GOptimizationAlgorithmBase::data_cnt_.begin() + 1,
            GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents,
            GOptimizationAlgorithmBase::data_cnt_.begin() + settings_.n_parents
        );
    }
}

/******************************************************************************/

void GType::selectParetoParents(bool include_parents) {
    const std::size_t sz = this->size();
    const std::size_t start = include_parents ? static_cast<std::size_t>(0) : settings_.n_parents;

    // Rank the eligible individuals (the whole population for mu+nu, only the children for mu,nu) by the
    // shared NSGA-II order: non-dominated front first, ties within a front broken by DECREASING crowding
    // distance. The leading n_parents become the survivors. Crowding makes an over-full front keep a
    // well-SPREAD subset, which keeps the coverage of the trade-off surface.
    std::vector<const Genome::GGenome *> eligible;
    eligible.reserve(sz - start);
    for(std::size_t i = start; i < sz; ++i) {
        eligible.push_back(&(*this->at(i)));
    }
    const std::vector<std::size_t> order =
        nonDominatedRank(eligible); // best-first, local to [start, sz)

    // Rebuild the population: eligible individuals in NSGA-II order (so [0, n_parents) are the survivors),
    // then -- for mu,nu -- the discarded old parents at the tail (overwritten by the next recombination).
    std::vector<std::unique_ptr<Genome::GGenome>> reordered;
    reordered.reserve(sz);
    for(std::size_t const local : order) {
        reordered.push_back(std::move(this->data_cnt_[start + local]));
    }
    if(not include_parents) {
        std::ranges::move(
            this->data_cnt_ | std::views::take(settings_.n_parents),
            std::back_inserter(reordered)
        );
    }
    this->data_cnt_ = std::move(reordered);

    // Order the surviving parent block by the min-only scalar fitness -- the EA convention (parent[0] is
    // the single-objective best for reporting, and the rank drives the recombination weighting). The
    // NSGA-II step already decided WHICH mu survive; this only orders that block.
    std::ranges::sort(
        this->begin(),
        this->begin() + settings_.n_parents,
        Gem::Common::ascendingNaNLast,
        [](const auto &p) static { return minOnly_transformed_fitness(*p); }
    );
}

/******************************************************************************/

void GType::sortMuPlusNuParetoMode() {
    if(not(*this->begin())->hasMultipleFitnessCriteria()) {
        static std::once_flag warned;
        std::call_once(warned, [] {
            GEM_LOGGER
                << "A PARETO sorting mode was selected, but the individuals expose only a single"
                << '\n'
                << "fitness criterion. Pareto selection therefore degenerates to single-objective"
                << '\n'
                << "MUPLUSNU selection." << '\n'
                << GEM_WARNING;
        });
        this->sortMuPlusNuMode();
        return;
    }
    // mu+nu: parents AND children compete for the mu survivor slots.
    this->selectParetoParents(/* include_parents = */ true);
}

/******************************************************************************/

void GType::sortMuCommaNuParetoMode() {
    if(not(*this->begin())->hasMultipleFitnessCriteria()) {
        static std::once_flag warned;
        std::call_once(warned, [] {
            GEM_LOGGER
                << "A PARETO sorting mode was selected, but the individuals expose only a single"
                << '\n'
                << "fitness criterion. Pareto selection therefore degenerates to single-objective"
                << '\n'
                << "MUCOMMANU selection." << '\n'
                << GEM_WARNING;
        });
        this->sortMuCommaNuMode();
        return;
    }
    // mu,nu: only the children compete; the old parents are discarded.
    this->selectParetoParents(/* include_parents = */ false);
}

/**
 * Changes this algorithm for the standard tests: the base's change and its sorting scheme.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GType::modifyForTest() {
    GOptimizationAlgorithmBase::modifyForTest();
    if(sortingMode::MUPLUSNU_SINGLEEVAL == this->settings().sorting_mode) {
        this->settings().sorting_mode = sortingMode::MUCOMMANU_SINGLEEVAL;
    }
    else {
        this->settings().sorting_mode = sortingMode::MUPLUSNU_SINGLEEVAL;
    }
    return true;
}

/******************************************************************************/

std::ostream &operator<<(std::ostream &os, const GEvolutionaryAlgorithm &pop) {
    os << '\n' << '\n';
    for(auto it = pop.begin(); it != pop.begin() + pop.getNParents(); ++it) {
        os << (*it)->raw_fitness() << " " << (*it)->transformed_fitness() << '\n';
    }
    os << "***************************************" << '\n';

    return os;
}

/******************************************************************************/

} // namespace Gem::Geneva::OptimizationAlgorithms
