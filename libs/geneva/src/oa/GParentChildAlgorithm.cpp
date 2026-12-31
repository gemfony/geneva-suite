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

#include "geneva/oa/GParentChildAlgorithm.hpp"

#include "GAdaptionConfigInternals.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GEnumerate.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: the base's, and a cross-over likelihood outside [0, 1].
 */
void GParentChildSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    checkThat(
        amalgamation_probability >= 0. && amalgamation_probability <= 1.,
        "amalgamation_probability is ",
        amalgamation_probability,
        "; it must lie in [0, 1]"
    );
    // The population grows only up to that size: with a smaller one the growth would not take place
    checkThat(
        growth_rate == 0 || max_population_size >= population_size,
        "growth_rate is ",
        growth_rate,
        ", but max_population_size (",
        max_population_size,
        ") is below the population size (",
        population_size,
        "), so that the population could not grow"
    );
    checkThat(
        growth_rate == 0 || max_restarts == 0,
        "restarts.max_restarts is ",
        max_restarts,
        " and population_growth.growth_rate ",
        growth_rate,
        ", but the size a new attempt begins with is not defined for a population that grows "
        "within an attempt as well. Set one of the two to 0"
    );
}

/******************************************************************************/
/**
 * @brief Retrieve the number of parents as set by the user. This is a fixed parameter and
 * should not be changed after it has first been set. Note that, if the size of the
 * population is smaller than the alleged number of parents, the function will return
 * the size of the population instead, thus interpreting its individuals as parents.
 *
 * @return The number of parents in the population
 */
std::size_t GParentChildAlgorithm::nParents() const {
    return (std::min)(this->size(), this->runParents_());
}

/******************************************************************************/
/**
 * @brief Calculates the current number of children from the number of parents and the
 * size of the vector.
 *
 * @return The number of children in the population
 */
std::size_t GParentChildAlgorithm::nChildren() const {
    if(this->size() <= this->runParents_()) {
        // This will happen, when only the default population size has been set,
        // but no individuals have been added yet
        return 0;
    }
    return this->size() - this->runParents_();
}

/******************************************************************************/
/**
 * @brief The nominal size of the population: the setting population_size, grown by the restarts
 *
 * @return The nominal size of the population
 */
std::size_t GParentChildAlgorithm::configuredPopulationSize_() const {
    return grownSize_(this->settings().population_size, this->attemptGrowth_());
}

/******************************************************************************/
/**
 * @brief Retrieves the expected number of children: the default population size less the number
 * of parents of the settings. A population that lost individuals (in a networked run some may not
 * return) is filled up to it.
 *
 * @return The expected number of children
 */
std::size_t GParentChildAlgorithm::defaultNChildren() const {
    return this->configuredPopulationSize() - this->runParents_();
}

/**************************************************************************/
/**
 * @brief This function assigns a new value to each child individual according to the chosen
 * recombination scheme: the origins of all children are drawn first, then the children are filled
 * from them in the thread pool.
 */
void GParentChildAlgorithm::doRecombine() {
    fillChildren_(drawOrigins_(this->settings().amalgamation_probability));
}

/******************************************************************************/
/**
 * @brief The first child that is made from the parents (see the header)
 * @return Its position
 */
std::size_t GParentChildAlgorithm::firstMadeChild_() const {
    const std::size_t n_parents = this->runParents_();
    return this->inFirstIteration() ? std::clamp(this->nGiven_(), n_parents, this->size())
                                    : n_parents;
}

/******************************************************************************/
/**
 * @brief Draws the origin of every child that is made, on the calling thread, so all random numbers of the
 * recombination come from the algorithm's generator in one place. With the probability
 * @p amalgamation_probability (and more than one parent) a child is a cross-over of the best parent
 * with another parent drawn uniformly; otherwise it is a copy of one parent. Under BY_RANK that
 * parent is drawn with the weight 1/(i+2) of its position i in the parent block (the best most
 * likely); in the first iteration the parents carry no comparable fitness yet, so the choice is
 * uniform there, as it always is under RANDOM.
 *
 * @param amalgamation_probability The probability of a cross-over
 * @return The origin of each child made, in the order of their slots, from firstMadeChild_() on
 */
std::vector<GParentChildAlgorithm::Origin>
GParentChildAlgorithm::drawOrigins_(double amalgamation_probability) {
    const std::size_t n_parents = this->runParents_();
    const bool by_rank = ParentChoice::BY_RANK == this->settings().parent_choice &&
                         not GOptimizationAlgorithmBase::inFirstIteration();
    std::vector<double> weights(n_parents, 1.);
    if(by_rank) {
        for(auto &&[i, w] : Gem::Common::enumerate(weights)) {
            w = 1. / (static_cast<double>(i) + 2.);
        }
    }
    std::discrete_distribution<std::size_t> copied_parent(weights.begin(), weights.end());
    std::uniform_int_distribution<std::size_t> other_parent(
        1,
        std::max<std::size_t>(n_parents, 2) - 1
    );
    Gem::Hap::GBernoulliDistributionT amalgamation_wanted(amalgamation_probability);

    std::vector<Origin> origins(population().size() - this->firstMadeChild_());
    for(Origin &origin : origins) {
        if(n_parents > 1 && amalgamation_wanted(this->gr_)) {
            origin = {.parent = 0, .combiner = other_parent(this->gr_)};
        }
        else {
            origin = {.parent = copied_parent(this->gr_), .combiner = std::nullopt};
        }
    }
    return origins;
}

/******************************************************************************/
/**
 * @brief Fills the child slots from their origins in the thread pool: each child becomes a copy of
 * the whole slot of its parent -- the individual plus the algorithm's adaption scratch, so it
 * inherits its parent's adapted state -- and records that parent's id. A cross-over child then
 * takes the other parent's tails in place; it has no single parent whose fitness its success could
 * be measured against, so it carries no parent id and the step controllers leave it out. Parents
 * are read only and each child slot is written by exactly one task, so there are no data races.
 *
 * @param origins The origin of each child made, in the order of their slots
 */
void GParentChildAlgorithm::fillChildren_(const std::vector<Origin> &origins) {
    const std::size_t first = this->firstMadeChild_();
    tp_ptr_->for_each_or_rethrow(std::span<const Origin>(origins), [&](const Origin &origin) {
        const auto child_idx = first + static_cast<std::size_t>(&origin - origins.data());
        std::unique_ptr<Genome::GGenome> &child = population()[child_idx];
        child->load(*population()[origin.parent]);
        auto &traits = child->template personalityTraits<GParentChildPersonalityTraits>();
        if(origin.combiner) {
            child->crossOverInPlace(*population()[*origin.combiner]);
            traits.unsetParentId();
        }
        else {
            traits.setParentId(origin.parent);
        }
    });
}

/******************************************************************************/
/**
 * @brief Gives individuals an opportunity to update their internal structures. Here
 * we just trigger an update of the adaptors. We only do so for parents, as
 * they will be replicated in the next iteration. We leave the best parent
 * untouched, so that otherwise successful adaptor settings may survive.
 */
void GParentChildAlgorithm::actOnStalls_() {
    if(this->nParents() > 1) {
        // Update parent individuals. We leave the best parent untouched. Reset the per-group
        // adaption state to its seeds via the OA-owned config, so that otherwise successful adaptor
        // settings are not carried into a stall.
        for(auto it = population().begin() + 1; it != population().begin() + this->nParents();
            ++it) {
            resetAdaptionState((*it)->scratch(), adaption_config_.value());
        }
    }
}

/******************************************************************************/
/**
 * @brief Adapts all children in parallel, driven by the OA-owned adaption config of the run.
 * Identical for every mu/lambda algorithm, so it lives here rather than being duplicated in each
 * derived class. The config is read-only inside the parallel schedule, so the loop is lock-free.
 */
void GParentChildAlgorithm::adaptChildren_() {
    // Retrieve the range of individuals to be adapted
    const auto [first, last] = this->adaptionRange();

    // Drive the data-oriented adaption from the OA-owned config. The config is read-only here, so the loop stays lock-free. An adaption marks the
    // child due for evaluation; a child no adaption changed (its adaption probability may have
    // reached 0) is a copy of its parent and keeps the parent's result.
    const auto &cfg = adaption_config_.value();
    tp_ptr_->for_each_or_rethrow(
        std::span(population()).subspan(first, last - first),
        [&cfg](std::unique_ptr<Genome::GGenome> &child) {
            (void)adaptIndividual(*child, child->scratch(), cfg); // the number of adaptions
        }
    );
}

/******************************************************************************/
/**
 * @brief Whether a position holds a parent filled in at random (see the header).
 *
 * @param position A position in the population
 * @return true if it does
 */
bool GParentChildAlgorithm::isRandomStartParent_(std::size_t position) const {
    return this->inFirstIteration() && position >= this->nGiven_() && position < this->nParents();
}

/******************************************************************************/
/**
 * @brief Fills the slots without a result unless a given parent reported an error, draws the random
 * ones that did anew, and takes the parent id off the individuals it filled the slots with (see the
 * header).
 *
 * @param items The individuals submitted
 * @param outcome The outcome of the submission so far
 * @param more_rounds Whether an individual marked due will be evaluated
 */
void GParentChildAlgorithm::repairSlots_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    bool more_rounds
) {
    const auto open = [&outcome](std::size_t k) { return outcome.slots[k].unresolved(); };
    const auto failed_parent = [&](std::size_t k) {
        return open(k) && outcome.slots[k].state == Gem::Courtier::SlotState::ERROR_REPORTED &&
               items[k]->personalityTraits<GParentChildPersonalityTraits>().isParent();
    };
    // Other items than a range of the population hold no start parent
    const auto *const begin = population().data();
    const bool of_population =
        std::greater_equal{}(items.data(), begin) &&
        std::less_equal{}(items.data() + items.size(), begin + population().size());
    const auto random_parent = [&](std::size_t k) {
        return of_population &&
               this->isRandomStartParent_(static_cast<std::size_t>(items.data() - begin) + k);
    };
    for(std::size_t k = 0; k < items.size(); ++k) {
        if(failed_parent(k) && not random_parent(k) && not haltEnds_(outcome)) {
            return;
        }
    }
    if(more_rounds) {
        redrawSlots_(items, outcome, [&](std::size_t k) {
            return failed_parent(k) && random_parent(k);
        });
    }
    GOptimizationAlgorithmBase::repairSlots_(items, outcome, more_rounds);
    for(std::size_t k = 0; k < items.size(); ++k) {
        if(open(k) && items[k]->is_processed()) {
            items[k]->personalityTraits<GParentChildPersonalityTraits>().unsetParentId();
        }
    }
}

/******************************************************************************/
/**
 * @brief Reconciles the population after a job submission. Identical across the mu/lambda algorithms,
 * so it lives here. The per-algorithm parent/child personality type
 * is obtained through makePersonalityTraits() (the virtual factory), and the parent/child flags are
 * read/written through the GParentChildPersonalityTraits base interface -- both are uniform, so no
 * concrete-trait knowledge is needed.
 */
void GParentChildAlgorithm::fixAfterJobSubmission() {
    const std::size_t np = this->nParents();
    const std::uint32_t iteration = this->iteration();

    // Retrieve any LATE returns the consumer buffered -- individuals that came back after their batch had
    // already been reconciled (only networked consumers produce these; local consumers return an empty
    // list). getOldWorkItems() has already applied the universal gate: only CLEAN SUCCESSES survive,
    // and no submission UUID appears twice. The OA personality (parent/child role, traits) rides ON
    // the individual, but a late return arrives with a wire-stripped scratch and a stale personality,
    // so we re-stamp a fresh concrete personality below and let the subsequent selection keep each
    // return only if it is competitive -- which makes this MO-safe without any bespoke "fitness >"
    // comparison. How many late returns are kept is the consumer's (late_return_capacity_factor).
    auto old_work_items = this->getOldWorkItems();

    // Make it known to remaining old individuals that they are now part of a new iteration
    std::ranges::for_each(old_work_items, [iteration](const auto &p) {
        p->setAssignedIteration(iteration);
    });

    // Make sure that parents are at the beginning of the array. The sort is stable: the parents keep
    // their order (position 0 is the best parent, and a child's parent id is a position).
    std::ranges::stable_sort(population(), std::ranges::greater{}, [](const auto &p) {
        return p->template personalityTraits<GParentChildPersonalityTraits>().isParent();
    });

    // Attach all surviving old work items to the end of the current population and clear the array of old
    // items. A late return arrives with a stale/empty personality, so install the correct concrete one
    // (the marking loop below, and selection, dereference it). It is tagged as a child by that marking loop.
    for(auto &item_ptr : old_work_items) {
        item_ptr->setPersonality(this->makePersonalityTraits());
        this->push_back(std::move(item_ptr));
    }
    old_work_items.clear();

    // Check that individuals do exist in the population. We cannot continue, if this is not the case
    checkThat(not this->empty(), "Population holds no data");

    // Emit a warning if no children have returned
    if(this->size() <= np) {
        GEM_LOGGER << "No child individuals have returned" << '\n'
                   << "We have a size of " << this->size() << " with " << np << " parents" << '\n'
                   << "We need to fill up the population with clones from parent individuals"
                   << '\n'
                   << GEM_WARNING;
    }

    // Check that the last individual is not unprocessed. This is a severe error.
    checkThat(
        not population().back()->is_due_for_processing(),
        "The last individual in the population is unprocessed, so it cannot be used for cloning"
    );

    // Add missing individuals, as clones of the last item. A submission through courtier returns a
    // full range; only an evaluation outside it (the meta-EA's) erases failed individuals.
    if(this->size() < this->configuredPopulationSize()) {
        const std::size_t fix_size = this->configuredPopulationSize() - this->size();
        for(std::size_t i = 0; i < fix_size; i++) {
            // This function will create a clone of its argument
            population().push_back(population().back()->clone());
        }
    }

    // Mark the first np individuals as parents and the rest as children, so we have a sane population.
    for(auto it = population().begin(); it != population().begin() + np; ++it) {
        (*it)->template personalityTraits<GParentChildPersonalityTraits>().setIsParent();
    }
    for(auto it = population().begin() + np; it != population().end(); ++it) {
        (*it)->template personalityTraits<GParentChildPersonalityTraits>().setIsChild();
    }

    // We care for too many returned individuals in selectBest(). Older individuals might nevertheless
    // have a better quality. We do not want to lose them.
}

/******************************************************************************/
/**
 * @brief Emits a name for this class / object
 *
 * @return The string "GParentChildAlgorithm"
 */
std::string GParentChildAlgorithm::name_() const {
    return {"GParentChildAlgorithm"};
}

/******************************************************************************/
/**
 * @brief This function is called from GOptimizationAlgorithmBase::optimize() and performs the
 * actual recombination, based on the recombination schemes defined by the user.
 *
 * Note that this implementation will enforce a minimum number of children,
 * as implied by the initial sizes of the population and the number of parents
 * present. If individuals can get lost in your setting, you must add mechanisms
 * to "repair" the population.
 */
void GParentChildAlgorithm::recombine() {
    // We require at this stage that at least the default number of
    // children is present. If individuals can get lost in your setting,
    // you must add mechanisms to "repair" the population.
    checkThat(
        this->size() - this->runParents_() >= this->defaultNChildren(),
        "Too few children: ",
        this->size() - this->runParents_(),
        " < ",
        this->defaultNChildren()
    );

    // Do the actual recombination
    doRecombine();

    // Let children know they are children
    markChildren();
}

/******************************************************************************/
/**
 * @brief Retrieves the adaption range in a given iteration and sorting scheme.
 *
 * @return A tuple holding the half-open [start, end) range of population positions to be adapted
 * (the children made from the parents only)
 */
std::tuple<std::size_t, std::size_t> GParentChildAlgorithm::adaptionRange() const {
    return std::tuple<std::size_t, std::size_t>{this->firstMadeChild_(), this->size()};
}

/******************************************************************************/
/**
 * @brief This helper function marks the first n_parents individuals in the population as parents.
 */
void GParentChildAlgorithm::markParents() {
    std::vector<std::unique_ptr<Genome::GGenome>>::iterator it;
    for(it = population().begin(); it != population().begin() + this->runParents_(); ++it) {
        (*it)->template personalityTraits<GParentChildPersonalityTraits>().setIsParent();
    }
}

/******************************************************************************/
/**
 * @brief This helper function marks the individuals behind the parents as children
 */
void GParentChildAlgorithm::markChildren() {
    for(auto const &child : population() | std::views::drop(this->runParents_())) {
        child->template personalityTraits<GParentChildPersonalityTraits>().setIsChild();
    }
}

/******************************************************************************/
/**
 * @brief This function implements the logic that constitutes evolutionary algorithms. The
 * function is called by GOptimizationAlgorithmBase for each cycle of the optimization,
 *
 * @return A tuple holding the best raw and transformed fitness achieved this iteration
 */
//! [algo-ea:cycle-logic]
Fitness GParentChildAlgorithm::cycleLogic_() {
    // After the first iteration, check whether the population needs to grow
    if(GOptimizationAlgorithmBase::afterFirstIteration()) {
        performScheduledPopulationGrowth();
    }

    // create new children from parents
    recombine();

    // adapt children
    adaptChildren_();

    // calculate the children's (and possibly their parents' values)
    evaluatePopulation_();

    // find out the best individuals of the population
    selectBest_();

    checkThat(
        population().at(0)->is_processed(),
        "Expected a processed individual in the best position"
    );

    // Return the primary fitness of the best individual in the collection
    return population().at(0)->fitness();
}
//! [algo-ea:cycle-logic]

/******************************************************************************/
/**
 * @brief The function checks that the population size meets the requirements and does some
 * tagging. It is called from within GOptimizationAlgorithmBase::optimize(), before the
 * actual optimization cycle starts.
 */
void GParentChildAlgorithm::init() {
    // To be performed before any other action
    GOptimizationAlgorithmBase::init();

    // Perform some checks regarding population sizes
    populationSanityChecks_();

    // Let parents know they are parents
    markParents();
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: seeds each slot's OA-owned scratch with the per-group
 * adaption state (sigma / ad_prob / counter, ...) of the adaption config. Children created by
 * recombination copy their chosen parent's whole slot (scratch included), so the evolved state propagates
 * with the parent; a resumed run goes on with the state its checkpoint holds in the slots.
 */
void GParentChildAlgorithm::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();

    for(auto const &slot : population()) {
        seedAdaptionState(slot->scratch(), adaption_config_.value());
    }
}

/******************************************************************************/
/**
 * @brief Stores a copy of the given adaption configuration. adjustPopulation_() adopts it -- after
 * checking that it fits the population's genome and gives every active group an adaptor -- by
 * copying it into the algorithm's run config, so the stored copy is never changed by a run; one
 * object can be given to several algorithms. Without a config provided, adjustPopulation_() derives
 * the default from the genome (defaultAdaptionConfig()) and logs that it does.
 *
 * @param config The adaption configuration (copied)
 */
void GParentChildAlgorithm::setAdaptionConfig(const GAdaptionConfig &config) {
    provided_adaption_config_ = config;
    adaption_rules_.reset();
}

/******************************************************************************/
/**
 * @brief Stores the rules of an adaption file; adjustPopulation_() resolves them for the
 * population's genome. They replace a configuration given with setAdaptionConfig().
 *
 * @param rules The rules (shared: several algorithms may run with one file); null clears them
 *        and a configuration given with setAdaptionConfig(), so that the default is derived again
 */
void GParentChildAlgorithm::setAdaptionRules(std::shared_ptr<const GAdaptionRules> rules) {
    adaption_rules_ = std::move(rules);
    provided_adaption_config_.reset();
}

/******************************************************************************/
/**
 * @brief The function checks that the population size meets the requirements and resizes the
 * population to the appropriate size, if required. An obvious precondition is that at
 * least one individual has been added to the population. Individuals that have already
 * been added will not be replaced. It also adopts the adaption config of the run. This function is
 * called once before the optimization cycle from within GOptimizationAlgorithmBase::optimize()
 */
void GParentChildAlgorithm::adjustPopulation_() {
    // Has the population size been set at all ?
    checkThat(
        GOptimizationAlgorithmBase::configuredPopulationSize() != 0,
        "The population size is 0; it must be set (key population.size)"
    );

    this->leaveOutRepeatedGiven_(this->runParents_());

    // Fill up with random individuals. Of more than fit a new run uses the first ones
    if(this->size() < GOptimizationAlgorithmBase::configuredPopulationSize() ||
       not this->resumedFromCheckpoint()) {
        this->resizePopulation_(
            GOptimizationAlgorithmBase::configuredPopulationSize(),
            SlotFill::RANDOM
        );
    }
    if(this->isRestart_()) {
        return; // the adaption configuration belongs to the run
    }

    // Adopt the OA-owned adaption configuration for this run (all individuals share the same genome
    // layout, so the first one stands for all). It drives the data-oriented adaption free functions
    // and is transient run scratch, adopted anew at every start of a run. A configuration that was
    // given (setAdaptionConfig()) must fit the population's genome and must give
    // every active group an adaptor; the rules of an adaption file are resolved for the genome and
    // must give every active group one as well; without either, the default is derived from the
    // genome, and the log says so.
    adaption_config_.reset();
    const Genome::GGenome &genome = *population().at(0);
    if(provided_adaption_config_) {
        provided_adaption_config_->checkConsistency(genome);
        checkActiveGroupsHaveAdaptors(*provided_adaption_config_, algorithmMnemonic());
        // A copy: the algorithm rewrites its configuration (the EA's step control), and the
        // given object is the user's and may be given to the next algorithm of a chain too. The
        // copy is of the base on purpose: the class has no virtual function besides its
        // destructor, so an algorithm reads nothing a derived class could add.
        adaption_config_ = *provided_adaption_config_;
    }
    else if(adaption_rules_) {
        adaption_config_ = adaption_rules_->resolve(genome);
        checkActiveGroupsHaveAdaptors(adaption_config_.value(), algorithmMnemonic());
        GEM_LOGGER << "Algorithm \"" << algorithmMnemonic()
                   << "\": the adaption configuration comes from the adaption file "
                   << adaption_rules_->file().string() << '\n'
                   << GEM_LOGGING;
    }
    else {
        const GaussSettings gauss{};
        adaption_config_ = defaultAdaptionConfig(genome, gauss);
        GEM_LOGGER << "Algorithm \"" << algorithmMnemonic()
                   << "\": no adaption configuration was given, so the default is derived from "
                      "the genome: a Gauss adaptor (sigma "
                   << gauss.sigma << " of the range) on "
                   << adaption_config_.value().doubleGroups().size() << " double and "
                   << adaption_config_.value().floatGroups().size()
                   << " float groups, an integer Gauss adaptor on "
                   << adaption_config_.value().int32Groups().size()
                   << " int32 groups, a flip adaptor on "
                   << adaption_config_.value().boolGroups().size() << " bool groups." << '\n'
                   << "To choose another, give an adaption file, -a \"" << algorithmMnemonic()
                   << "(adaption=<file>)\", or a configuration with setAdaptionConfig()." << '\n'
                   << GEM_LOGGING;
    }
    adoptAdaptionRates_(adaption_config_.value());
}

/******************************************************************************/
/**
 * @brief Writes the unscaled number (DEFAULT_SIGMA_SIGMA) into every automatic self-adaption rate of
 * the configuration and states it in the log; a given rate is used as written.
 *
 * @param cfg The configuration of the run
 */
void GParentChildAlgorithm::adoptAdaptionRates_(GAdaptionConfig &cfg) const {
    logAutomaticRates_(resolveAutomaticRates(cfg), cfg, std::nullopt, "");
}

/******************************************************************************/
/**
 * @brief States the automatic numbers of a run: in one line the adaption probability of the int32
 * and bool groups, in another the lower bounds of the probabilities that adapt themselves (and a
 * warning where a given one is 0), and in a third the self-adaption rates, with the number of
 * groups of each kind and the rate each kind got. A line is left out when nothing it states is
 * automatic.
 *
 * @param counts The groups by kind, as resolveAutomaticRates() returned them
 * @param cfg The configuration of the run
 * @param scaled_c The constant of the dimension-scaled rate, or nothing for the unscaled one
 * @param rule Names the rule behind the rates, for the log ("" for the unscaled rate)
 */
void GParentChildAlgorithm::logAutomaticRates_(
    const AdaptionRateCounts &counts,
    const GAdaptionConfig &cfg,
    std::optional<double> scaled_c,
    std::string_view rule
) const {
    if(counts.automatic_probability_groups > 0) {
        std::string const bounded =
            counts.bounded_probability_groups > 0
                ? std::format(
                      "; the bounds given on {} group(s) do not allow it, so these start at the "
                      "nearer bound",
                      counts.bounded_probability_groups
                  )
                : "";
        GEM_LOGGER << "Algorithm \"" << algorithmMnemonic()
                   << "\": the automatic adaption_probability of the int32 and bool groups is "
                   << std::format(
                          "{:.4g} (1/n, n = {} adapted values of all types)",
                          counts.probabilityOfOne(),
                          counts.adapted_values
                      )
                   << bounded
                   << ". A number given in the adaption configuration is used as written." << '\n'
                   << GEM_LOGGING;
    }
    if(counts.automatic_bound_groups > 0) {
        GEM_LOGGER << "Algorithm \"" << algorithmMnemonic()
                   << "\": the automatic min_adaption_probability of "
                   << counts.automatic_bound_groups
                   << " group(s) whose adaption probability adapts itself is "
                   << std::format(
                          "{:.4g} ({}/n, n = {} adapted values of all types)",
                          counts.leastProbability(),
                          LEAST_SHARE_OF_PROBABILITY,
                          counts.adapted_values
                      )
                   << ", or the start value where that is smaller." << '\n'
                   << GEM_LOGGING;
    }
    if(counts.zero_bound_groups > 0) {
        GEM_LOGGER
            << "Algorithm \"" << algorithmMnemonic() << "\": the adaption probability of "
            << counts.zero_bound_groups
            << " group(s) adapts itself with the given min_adaption_probability 0. It can fall "
               "to nothing: the search then stands still and an iteration takes much longer. "
               "Leave the bound automatic (\"auto\" in a file), or give one above 0."
            << '\n'
            << GEM_WARNING;
    }
    std::vector<std::string> parts;
    const auto add = [&parts](double rate, std::size_t n_groups, std::string_view groups) {
        if(n_groups > 0) {
            parts.push_back(std::format("{:.4g} on {} {}", rate, n_groups, groups));
        }
    };
    if(scaled_c) {
        add(stepLearningRate(cfg, *scaled_c),
            counts.automatic_by_step,
            "floating-point group(s) whose sigma learns from the steps taken");
        add(scaledSelfAdaptionRate(cfg, *scaled_c, 1),
            counts.automatic_single,
            "floating-point group(s) of one value");
        add(scaledSelfAdaptionRate(cfg, *scaled_c, 2), counts.automatic_shared, "longer group(s)");
        add(DEFAULT_SIGMA_SIGMA, counts.automatic_int, "int32 group(s)");
    }
    else {
        add(DEFAULT_SIGMA_SIGMA,
            counts.automatic_single + counts.automatic_shared + counts.automatic_int,
            "group(s)");
    }
    if(parts.empty()) {
        return;
    }
    std::string list = parts.front();
    for(std::size_t k = 1; k < parts.size(); ++k) {
        list += (k + 1 == parts.size() ? " and " : ", ") + parts[k];
    }
    GEM_LOGGER << "Algorithm \"" << algorithmMnemonic() << "\": the automatic sigma_sigma is "
               << list << rule
               << ". A number given in the adaption configuration is used as written." << '\n'
               << GEM_LOGGING;
}

/******************************************************************************/
/**
 * @brief Whether performScheduledPopulationGrowth() grows the population when it is called next: a
 * growth rate is set and the grown population stays within the maximum population size.
 *
 * @return true if the population grows at the next call of performScheduledPopulationGrowth()
 */
bool GParentChildAlgorithm::populationGrowthDue_() const {
    return this->settings().growth_rate != 0 &&
           (this->configuredPopulationSize() + this->settings().growth_rate <=
            this->settings().max_population_size) &&
           (this->size() < this->settings().max_population_size);
}

/******************************************************************************/
/**
 * @brief The evaluations the next iteration requests (the look-ahead of the limit on evaluations):
 * the size of its evaluation range -- the whole population in the first iteration of a run, the
 * children and any parent not yet evaluated afterwards -- with the individuals a scheduled
 * population growth adds at the start of the iteration (cycleLogic_()). In the first iteration an
 * individual that arrived evaluated is not counted. The count is exact, unless a
 * child no adaption changed is not evaluated again (then it is an upper bound).
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GParentChildAlgorithm::nextIterationEvaluations_() const {
    auto const [start, end] = this->getEvaluationRange_();
    std::size_t const next_end =
        (this->afterFirstIteration() && this->populationGrowthDue_())
            ? this->configuredPopulationSize() + this->settings().growth_rate // grown to this size
            : end;
    auto const n = static_cast<std::uint64_t>(next_end - start);
    if(this->afterFirstIteration()) {
        return n;
    }
    // The start parents and the given children keep the result they arrived with
    std::size_t const n_kept = this->firstMadeChild_();
    return n - n_kept + countDue(population() | std::views::take(n_kept));
}

/******************************************************************************/
/**
 * @brief Increases the population size if requested by the user. This will happen until the population
 * size exceeds a predefined value, the setting max_population_size. The growth changes the setting
 * population_size: the population of the run, and of a run resumed from its checkpoint, is the
 * grown one.
 */
void GParentChildAlgorithm::performScheduledPopulationGrowth() {
    if(this->populationGrowthDue_()) {
        // Set a new default population size
        auto &settings = this->settings();
        settings.n_parents = this->nParents();
        settings.population_size += settings.growth_rate;

        // Add missing items as copies of the first individual
        auto &individuals = population();
        while(individuals.size() < GOptimizationAlgorithmBase::configuredPopulationSize()) {
            individuals.push_back(individuals.front()->clone());
        }
    }
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
