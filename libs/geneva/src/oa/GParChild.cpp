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

#include "geneva/oa/GParChild.hpp"

#include "GAdaptionConfigInternals.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonInterfaceT.hpp"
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
#include "geneva/oa/GBaseParChildPersonalityTraits.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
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
void GParChildSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    checkThat(
        amalgamation_probability >= 0. && amalgamation_probability <= 1.,
        "amalgamation_probability is ",
        amalgamation_probability,
        "; it must lie in [0, 1]"
    );
}

/******************************************************************************/
/**
 * @brief Resets the settings of this population to what was configured when
 * the optimize()-call was issued
 */
void GParChild::resetToOptimizationStart_() {
    // There is nothing to reset here, so we simply call the
    // function of the parent class
    GOptimizationAlgorithmBase::resetToOptimizationStart_();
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
std::size_t GParChild::nParents() const {
    return (std::min)(this->size(), this->settings().n_parents);
}

/******************************************************************************/
/**
 * @brief Calculates the current number of children from the number of parents and the
 * size of the vector.
 *
 * @return The number of children in the population
 */
std::size_t GParChild::nChildren() const {
    if(this->size() <= this->settings().n_parents) {
        // This will happen, when only the default population size has been set,
        // but no individuals have been added yet
        return 0;
    }
    return this->size() - this->settings().n_parents;
}

/******************************************************************************/
/**
 * @brief The nominal size of the population: the setting population_size
 *
 * @return The nominal size of the population
 */
std::size_t GParChild::configuredPopulationSize_() const {
    return this->settings().population_size;
}

/******************************************************************************/
/**
 * @brief Retrieves the expected number of children: the default population size less the number
 * of parents of the settings. A population that lost individuals (in a networked run some may not
 * return) is filled up to it.
 *
 * @return The expected number of children
 */
std::size_t GParChild::defaultNChildren() const {
    return this->settings().population_size - this->settings().n_parents;
}

/**************************************************************************/
/**
 * @brief Retrieve the number of processible items in the current iteration.
 *
 * @return The number of processible items in the current iteration
 */
std::size_t GParChild::getNProcessableItems_() const {
    std::tuple<std::size_t, std::size_t> range = this->getEvaluationRange_();

    checkThat(
        std::get<0>(range) < std::get<1>(range),
        "empty evaluation range ",
        std::get<0>(range),
        " - ",
        std::get<1>(range)
    );

    return std::get<1>(range) - std::get<0>(range);
}

/******************************************************************************/
/**
 * @brief This function assigns a new value to each child individual according to the chosen
 * recombination scheme.
 */
void GParChild::doRecombine() {
    std::vector<double> const threshold = buildRecombinationThresholds();

    // Parallel fast path: when no cross-over can occur (amalgamation disabled) and a derived algorithm
    // supplies a thread pool, run only the heavy load() deep-copies in parallel (see recombineParallel()).
    const Gem::Common::Concurrency::GThreadPool *tp = this->tp_ptr_.get();
    const std::size_t n_children = population().size() - this->settings().n_parents;
    if(tp != nullptr && this->settings().amalgamation_probability <= 0. && n_children > 1) {
        recombineParallel(threshold);
        return;
    }

    // Serial path (original behaviour; also covers the cross-over / amalgamation case).
    recombineSerial(threshold);
}

/******************************************************************************/
/**
 * @brief doRecombine() helper: builds the value-duplication weight (threshold) vector.
 *
 * The weights depend only on n_parents (a fixed population-structure parameter), so the vector is
 * identical on every call; recomputing it once per generation is correct and the O(n_parents) cost is
 * negligible against an evaluation cycle, so it is not cached.
 *
 * @return The normalized cumulative threshold vector (empty of meaning unless the value-duplication scheme is active)
 */
std::vector<double> GParChild::buildRecombinationThresholds() const {
    std::vector<double> threshold(this->settings().n_parents);
    double threshold_sum = 0.;
    if(DuplicationScheme::BY_FITNESS == this->settings().recombination_method &&
       this->settings().n_parents > 1) {
        for(std::size_t i = 0; i < this->settings().n_parents; i++) {
            threshold_sum += 1. / (static_cast<double>(i) + 2.);
        }
        for(std::size_t i = 0; i < this->settings().n_parents - 1; i++) {
            // Normalizing the sum to 1
            threshold[i] = (1. / (static_cast<double>(i) + 2.)) / threshold_sum;

            // Make sure the subsequent range is in the right position
            if(i > 0) {
                threshold[i] += threshold[i - 1];
            }
        }
        threshold[this->settings().n_parents - 1] = 1.; // Necessary due to rounding errors
    }
    return threshold;
}

/******************************************************************************/
/**
 * @brief doRecombine() fast path: select the parent for every child sequentially first (the draws happen
 * on the orchestration thread, so there is no concurrent use of the algorithm's RNG) and then run only the
 * heavy load() deep-copies in parallel. Parents are read only and each child slot is written by exactly one
 * task, so there are no data races. Only used when amalgamation is disabled and a thread pool is present.
 *
 * @param threshold The value-duplication weight vector (see buildRecombinationThresholds())
 */
void GParChild::recombineParallel(const std::vector<double> &threshold) {
    const std::size_t n_children = population().size() - this->settings().n_parents;

    // (1) sequential parent selection on the orchestration thread, then (2) the heavy load() deep-copies
    // in parallel (parents are read-only and each child slot is written by exactly one task -> no races).
    const std::vector<std::size_t> parent_pos = selectParentsForChildren(n_children, threshold);
    copyParentsIntoChildrenParallel(parent_pos);
}

/******************************************************************************/
/**
 * @brief recombineParallel() phase 1: pick each child's parent slot sequentially.
 *
 * The draws happen on the orchestration thread, so there is no concurrent use of the algorithm's RNG.
 * Each draw is the one of the serial path (selectParentForChild()).
 *
 * @param n_children The number of child slots to select a parent for
 * @param threshold The value-duplication weight vector (see buildRecombinationThresholds())
 * @return For each child, the index of its selected parent slot
 */
std::vector<std::size_t>
GParChild::selectParentsForChildren(std::size_t n_children, const std::vector<double> &threshold) {
    std::vector<std::size_t> parent_pos(n_children);
    for(std::size_t c = 0; c < n_children; ++c) {
        parent_pos[c] = selectParentForChild(threshold);
    }
    return parent_pos;
}

/******************************************************************************/
/**
 * @brief The choice of the parent slot to copy into one child, the same for the parallel and the
 * serial path.
 *
 * With one parent it is that parent. Under BY_FITNESS the parents are drawn by the weights of
 * their positions in the parent block (best first, the best most likely); in the first iteration the
 * parents carry no comparable fitness yet, so the choice is uniform there, as it always is under
 * RANDOM.
 *
 * @param threshold The value-duplication weight vector (see buildRecombinationThresholds())
 * @return The chosen parent slot index (0 with a single parent)
 */
std::size_t GParChild::selectParentForChild(const std::vector<double> &threshold) {
    if(this->settings().n_parents <= 1) {
        return 0;
    }
    if(DuplicationScheme::BY_FITNESS == this->settings().recombination_method &&
       not GOptimizationAlgorithmBase::inFirstIteration()) {
        const double rand_test = GOptimizationAlgorithmBase::uniform_real_distribution_(this->gr_);
        for(std::size_t par = 0; par < this->settings().n_parents; ++par) {
            if(rand_test < threshold[par]) {
                return par;
            }
        }
        return this->settings().n_parents -
               1; // threshold[n_parents-1] == 1, so a match is guaranteed
    }
    return this->uniform_int_distribution_(
        this->gr_,
        std::uniform_int_distribution<std::size_t>::param_type(0, this->settings().n_parents - 1)
    );
}

/******************************************************************************/
/**
 * @brief recombineParallel() phase 2: deep-copy each selected parent into its child slot in parallel.
 *
 * @param parent_pos For each child (in order), the index of its selected parent slot
 */
void GParChild::copyParentsIntoChildrenParallel(const std::vector<std::size_t> &parent_pos) {
    Gem::Common::Concurrency::GThreadPool *tp = this->tp_ptr_.get();
    const std::size_t n_children = parent_pos.size();

    std::vector<std::future<void>> futures_cnt;
    futures_cnt.reserve(n_children);
    for(std::size_t c = 0; c < n_children; ++c) {
        const std::size_t child_idx = this->settings().n_parents + c;
        const std::size_t pp = parent_pos[c];
        futures_cnt.push_back(tp->async_schedule([this, child_idx, pp] {
            std::unique_ptr<Genome::GGenome> &child = population()[child_idx];
            child->load(population()[pp]);
            child->template personalityTraits<GBaseParChildPersonalityTraits>().setParentId(pp);
        }));
    }
    tp->wait();

    // Consume futures so worker-thread exceptions are surfaced rather than dropped. get() rethrows
    // the original exception, so the caller receives it with its type.
    for(auto &f : futures_cnt) {
        f.get();
    }
}

/******************************************************************************/
/**
 * @brief doRecombine() serial path: for each child, either cross over the best parent with another random
 * parent (amalgamation) or duplicate a chosen parent per the recombination scheme. Original behaviour.
 *
 * @param threshold The value-duplication weight vector (see buildRecombinationThresholds())
 */
void GParChild::recombineSerial(const std::vector<double> &threshold) {
    std::bernoulli_distribution amalgamation_wanted(
        this->settings().amalgamation_probability
    ); // true with a likelihood of amalgamation_probability

    std::vector<std::unique_ptr<Genome::GGenome>>::iterator it;
    for(it = population().begin() + this->settings().n_parents; it != population().end(); ++it) {
        recombineOneSerial(*it, threshold, amalgamation_wanted);
    }
}

/******************************************************************************/
/**
 * @brief recombineSerial() body for a single child slot: either cross over the best parent with another
 * random parent (amalgamation) or duplicate a chosen parent per the recombination scheme.
 *
 * @param child The child slot to (re)fill
 * @param threshold The value-duplication weight vector (see buildRecombinationThresholds())
 * @param amalgamation_wanted The per-child cross-over decision distribution (drawn once per call)
 */
void GParChild::recombineOneSerial(
    const std::unique_ptr<Genome::GGenome> &child,
    const std::vector<double> &threshold,
    std::bernoulli_distribution &amalgamation_wanted
) {
    // Retrieve a random number so we can decide whether to perform cross-over or duplication
    // If we do perform cross-over, we always cross the best individual with another random parent
    if(this->settings().n_parents > 1 &&
       amalgamation_wanted(this->gr_)) { // Create individuals using a cross-over scheme
        const Genome::GGenome &best_parent = (*population().front());
        const Genome::GGenome &combiner =
            (this->settings().n_parents > 2)
                ? (
                      *(*(population().begin() +
                          this->uniform_int_distribution_(
                              this->gr_,
                              std::uniform_int_distribution<std::size_t>::param_type(
                                  1,
                                  this->settings().n_parents - 1
                              )
                          )))
                  )
                : (*(*(population().begin() + 1)));

        // The child slot becomes the best parent, then takes the other's tails in place. It has no
        // single parent whose fitness its success could be measured against, so it carries none (the
        // best parent's own id came with the load) and the step controllers leave it out.
        child->load(best_parent);
        child->crossOverInPlace(combiner);
        child->template personalityTraits<GBaseParChildPersonalityTraits>().unsetParentId();
        return;
    }

    duplicateForChild(child, threshold); // Just perform duplication
}

/******************************************************************************/
/**
 * @brief recombineOneSerial() duplication path: the child slot becomes a copy of the whole slot of the
 * parent selectParentForChild() chooses -- the individual plus the algorithm's adaption scratch, so the
 * child inherits its parent's adapted state -- and records that parent's id.
 *
 * @param child The child slot to (re)fill
 * @param threshold The value-duplication weight vector (see buildRecombinationThresholds())
 */
void GParChild::duplicateForChild(
    const std::unique_ptr<Genome::GGenome> &child,
    const std::vector<double> &threshold
) {
    const std::size_t parent_pos = selectParentForChild(threshold);
    child->load(*(population().begin() + parent_pos));
    child->template personalityTraits<GBaseParChildPersonalityTraits>().setParentId(parent_pos);
}

/******************************************************************************/
/**
 * @brief Gives individuals an opportunity to update their internal structures. Here
 * we just trigger an update of the adaptors. We only do so for parents, as
 * they will be replicated in the next iteration. We leave the best parent
 * untouched, so that otherwise successful adaptor settings may survive.
 */
void GParChild::actOnStalls_() {
    if(adaption_config_ && this->nParents() > 1) {
        // Update parent individuals. We leave the best parent untouched. Reset the per-group
        // adaption state to its seeds via the OA-owned config (the data-oriented twin of the individual's
        // updateAdaptorsOnStall()), so otherwise-successful adaptor settings are not carried into a stall.
        for(auto it = population().begin() + 1; it != population().begin() + this->nParents();
            ++it) {
            resetAdaptionState((*it)->scratch(), *adaption_config_);
        }
    }
}

/******************************************************************************/
/**
 * @brief Adapts all children in parallel, driven by the OA-owned adaption config of the run.
 * Identical for every mu/lambda algorithm, so it lives here rather than being duplicated in each
 * derived class. The config is read-only inside the parallel schedule, so the loop is lock-free.
 */
void GParChild::adaptChildren_() {
    // Retrieve the range of individuals to be adapted
    std::tuple<std::size_t, std::size_t> range = this->adaptionRange();

    // Will hold the future objects generated by the async_schedule call
    std::vector<std::future<std::size_t>> futures_cnt;

    // Loop over all requested individuals and perform the adaption
    for(auto it = (population().begin() + std::get<0>(range));
        it != (population().begin() + std::get<1>(range));
        ++it) {
        futures_cnt.push_back(tp_ptr_->async_schedule(
            // Note: may not pass it as a reference, as it is a local variable in the loop and might
            // vanish or have been altered once the thread has started and adaption is requested.
            // Drive the data-oriented adaption from the OA-owned config instead of the
            // individual's own adapt(). The config is read-only here, so the schedule stays lock-free.
            // An adaption marks the child due for evaluation; a child no adaption changed (its
            // adaption probability may have reached 0) is a copy of its parent and keeps the
            // parent's result.
            [it, cfg = adaption_config_.get()] {
                auto &flat = dynamic_cast<Genome::GGenome &>((*(*it)));
                return adaptIndividual(flat, (*it)->scratch(), *cfg);
            } // Returns the number of adaptions
        ));
    }

    // Wait for all threads in the pool to complete their work
    tp_ptr_->wait();

    // Consume futures in all build modes: after wait() they are immediately ready, so this is
    // non-blocking. Without consuming them, exceptions thrown by worker threads are silently
    // discarded when the futures are destroyed. get() rethrows the original exception, so the
    // caller receives it with its type.
    for(auto &f : futures_cnt) {
        f.get();
    }
}

/******************************************************************************/
/**
 * @brief Reconciles the population after a job submission. Identical across the mu/lambda algorithms (it was
 * duplicated verbatim in EA and SA), so it lives here. The per-algorithm parent/child personality type
 * is obtained through makePersonalityTraits() (the virtual factory), and the parent/child flags are
 * read/written through the GBaseParChildPersonalityTraits base interface -- both are uniform, so no
 * concrete-trait knowledge is needed.
 */
void GParChild::fixAfterJobSubmission() {
    const std::size_t np = this->nParents();
    const std::uint32_t iteration = this->iteration();

    // Retrieve any LATE returns the consumer buffered -- individuals that came back after their batch had
    // already been reconciled (only networked consumers produce these; local consumers return an empty
    // list). getOldWorkItems() has already applied the universal gate: only CLEAN SUCCESSES survive and
    // each lineage (submission UUID) appears at most once, de-duplicated against the live population. The
    // OA personality (parent/child role, traits) rides ON the individual, but a late return arrives
    // with a wire-stripped scratch and a stale personality, so we re-stamp a fresh concrete personality
    // below and let the subsequent selection keep each return only if it is competitive -- which makes
    // this MO-safe without any bespoke "fitness >" comparison.
    // getOldWorkItems() has also already applied this algorithm's one-generation age window (via the
    // lateReturnMaxAge() override) -- a child evaluated in iteration N typically returns during N+1, so
    // returns staler than one generation are dropped there. Only the current re-stamp remains here.
    auto old_work_items = this->getOldWorkItems();

    // Make it known to remaining old individuals that they are now part of a new iteration
    std::ranges::for_each(old_work_items, [iteration](const auto &p) {
        p->setAssignedIteration(iteration);
    });

    // Make sure that parents are at the beginning of the array. The sort is stable: the parents keep
    // their order (position 0 is the best parent, and a child's parent id is a position).
    std::ranges::stable_sort(population(), std::ranges::greater{}, [](const auto &p) {
        return p->template personalityTraits<GBaseParChildPersonalityTraits>().isParent();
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
    if(this->empty()) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer() << "Population holds no data" << '\n'
        );
    }

    // Emit a warning if no children have returned
    if(this->size() <= np) {
        GEM_LOGGER << "No child individuals have returned" << '\n'
                   << "We have a size of " << this->size() << " with " << np << " parents" << '\n'
                   << "We need to fill up the population with clones from parent individuals"
                   << '\n'
                   << GEM_WARNING;
    }

    // Check that the last individual is not unprocessed. This is a severe error.
    if(population().back()->is_due_for_processing()) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The last individual in the population is unprocessed" << '\n'
            << "so we cannot use it for cloning" << '\n'
        );
    }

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
        (*it)->template personalityTraits<GBaseParChildPersonalityTraits>().setIsParent();
    }
    for(auto it = population().begin() + np; it != population().end(); ++it) {
        (*it)->template personalityTraits<GBaseParChildPersonalityTraits>().setIsChild();
    }

    // We care for too many returned individuals in selectBest(). Older individuals might nevertheless
    // have a better quality. We do not want to lose them.
}

/******************************************************************************/
/**
 * @brief Emits a name for this class / object
 *
 * @return The string "GParChild"
 */
std::string GParChild::name_() const {
    return {"GParChild"};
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
void GParChild::recombine() {
    // We require at this stage that at least the default number of
    // children is present. If individuals can get lost in your setting,
    // you must add mechanisms to "repair" the population.
    checkThat(
        this->size() - this->settings().n_parents >= this->defaultNChildren(),
        "Too few children: ",
        this->size() - this->settings().n_parents,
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
 * @return A tuple holding the half-open [start, end) range of population positions to be adapted (children only)
 */
std::tuple<std::size_t, std::size_t> GParChild::adaptionRange() const {
    return std::tuple<std::size_t, std::size_t>{this->settings().n_parents, this->size()};
}

/******************************************************************************/
/**
 * @brief This helper function marks the first n_parents individuals in the population as parents.
 */
void GParChild::markParents() {
    std::vector<std::unique_ptr<Genome::GGenome>>::iterator it;
    for(it = population().begin(); it != population().begin() + this->settings().n_parents; ++it) {
        (*it)->template personalityTraits<GBaseParChildPersonalityTraits>().setIsParent();
    }
}

/******************************************************************************/
/**
 * @brief This helper function marks the individuals behind the parents as children
 */
void GParChild::markChildren() {
    for(auto const &child : population() | std::views::drop(this->settings().n_parents)) {
        child->template personalityTraits<GBaseParChildPersonalityTraits>().setIsChild();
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
Fitness GParChild::cycleLogic_() {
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
void GParChild::init() {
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
void GParChild::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();

    if(adaption_config_) {
        for(auto const &slot : population()) {
            seedAdaptionState(slot->scratch(), *adaption_config_);
        }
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
void GParChild::setAdaptionConfig(const GAdaptionConfig &config) {
    provided_adaption_config_ = std::make_shared<const GAdaptionConfig>(config);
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
void GParChild::setAdaptionRules(std::shared_ptr<const GAdaptionRules> rules) {
    adaption_rules_ = std::move(rules);
    provided_adaption_config_.reset();
}

/******************************************************************************/
/**
 * @brief Does any necessary finalization work
 */
void GParChild::finalize() {
    // Last action
    GOptimizationAlgorithmBase::finalize();
}

/******************************************************************************/
/**
 * @brief The function checks that the population size meets the requirements and resizes the
 * population to the appropriate size, if required. An obvious precondition is that at
 * least one individual has been added to the population. Individuals that have already
 * been added will not be replaced. It also adopts the adaption config of the run. This function is
 * called once before the optimization cycle from within GOptimizationAlgorithmBase::optimize()
 */
void GParChild::adjustPopulation_() {
    // Has the population size been set at all ?
    if(GOptimizationAlgorithmBase::configuredPopulationSize() == 0) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The population size is 0." << '\n'
            << "Did you call GOptimizationAlgorithmBase::setParentsAndPopulationSize() ?" << '\n'
        );
    }

    // Fill up with random individuals; more than the population size are cut by the selection
    if(this->size() < GOptimizationAlgorithmBase::configuredPopulationSize()) {
        this->resizePopulation_(
            GOptimizationAlgorithmBase::configuredPopulationSize(),
            SlotFill::RANDOM
        );
    }

    // Adopt the OA-owned adaption configuration for this run (all individuals share the same genome
    // layout, so the first one stands for all). It drives the data-oriented adaption free functions
    // and is transient run scratch, adopted anew at every start of a run. A configuration that was
    // given (setAdaptionConfig()) must fit the population's genome and must give
    // every active group an adaptor; the rules of an adaption file are resolved for the genome and
    // must give every active group one as well; without either, the default is derived from the
    // genome, and the log says so.
    adaption_config_.reset();
    if(not this->empty()) {
        const Genome::GGenome &genome = *population().at(0);
        if(provided_adaption_config_) {
            provided_adaption_config_->checkConsistency(genome);
            checkActiveGroupsHaveAdaptors(*provided_adaption_config_, algorithmMnemonic());
            // A copy: the algorithm rewrites its configuration (the EA's step control), and the
            // given object is the user's and may be given to the next algorithm of a chain too. The
            // copy is of the base on purpose: the class has no virtual function besides its
            // destructor, so an algorithm reads nothing a derived class could add.
            adaption_config_ = std::make_shared<GAdaptionConfig>(*provided_adaption_config_);
        }
        else if(adaption_rules_) {
            adaption_config_ = std::make_shared<GAdaptionConfig>(adaption_rules_->resolve(genome));
            checkActiveGroupsHaveAdaptors(*adaption_config_, algorithmMnemonic());
            GEM_LOGGER << "Algorithm \"" << algorithmMnemonic()
                       << "\": the adaption configuration comes from the adaption file "
                       << adaption_rules_->file().string() << '\n'
                       << GEM_LOGGING;
        }
        else {
            const GaussSettings gauss{};
            const FlipSettings flip{};
            adaption_config_ =
                std::make_shared<GAdaptionConfig>(defaultAdaptionConfig(genome, gauss, flip));
            GEM_LOGGER << "Algorithm \"" << algorithmMnemonic()
                       << "\": no adaption configuration was given, so the default is derived from "
                          "the genome: a Gauss adaptor (sigma "
                       << gauss.sigma << " of the range) on "
                       << adaption_config_->doubleGroups().size() << " double and "
                       << adaption_config_->floatGroups().size()
                       << " float groups, an integer Gauss adaptor on "
                       << adaption_config_->int32Groups().size()
                       << " int32 groups, a flip adaptor (probability " << flip.adaption_probability
                       << ") on " << adaption_config_->boolGroups().size() << " bool groups."
                       << '\n'
                       << "To choose another, give an adaption file, -a \"" << algorithmMnemonic()
                       << "(adaption=<file>)\", or a configuration with setAdaptionConfig()."
                       << '\n'
                       << GEM_LOGGING;
        }
        adoptAdaptionRates_(*adaption_config_);
    }
}

/******************************************************************************/
/**
 * @brief Writes the unscaled number (DEFAULT_SIGMA_SIGMA) into every automatic self-adaption rate of
 * the configuration and states it in the log; a given rate is used as written.
 *
 * @param cfg The configuration of the run
 */
void GParChild::adoptAdaptionRates_(GAdaptionConfig &cfg) const {
    logAutomaticRates_(resolveAutomaticRates(cfg), cfg, std::nullopt, "");
}

/******************************************************************************/
/**
 * @brief States the automatic self-adaption rates of a run in one line: the number of groups of each
 * kind and the rate each kind got. Nothing is written when no rate is automatic.
 *
 * @param counts The groups by kind, as resolveAutomaticRates() returned them
 * @param cfg The configuration of the run
 * @param scaled_c The constant of the dimension-scaled rate, or nothing for the unscaled one
 * @param rule Names the rule behind the rates, for the log ("" for the unscaled rate)
 */
void GParChild::logAutomaticRates_(
    const AdaptionRateCounts &counts,
    const GAdaptionConfig &cfg,
    std::optional<double> scaled_c,
    std::string_view rule
) const {
    std::vector<std::string> parts;
    const auto add = [&parts](double rate, std::size_t n_groups, std::string_view groups) {
        if(n_groups > 0) {
            parts.push_back(std::format("{:.4g} on {} {}", rate, n_groups, groups));
        }
    };
    if(scaled_c) {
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
bool GParChild::populationGrowthDue_() const {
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
 * population growth adds at the start of the iteration (cycleLogic_()). The count is exact, unless a
 * child no adaption changed is not evaluated again (then it is an upper bound).
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GParChild::nextIterationEvaluations_() const {
    auto const [start, end] = this->getEvaluationRange_();
    std::size_t const next_end =
        (this->afterFirstIteration() && this->populationGrowthDue_())
            ? this->configuredPopulationSize() + this->settings().growth_rate // grown to this size
            : end;
    return static_cast<std::uint64_t>(next_end - start);
}

/******************************************************************************/
/**
 * @brief Increases the population size if requested by the user. This will happen until the population
 * size exceeds a predefined value, the setting max_population_size. The growth changes the setting
 * population_size: the population of the run, and of a run resumed from its checkpoint, is the
 * grown one.
 */
void GParChild::performScheduledPopulationGrowth() {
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
