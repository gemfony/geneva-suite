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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Boost headers

// Geneva headers
#include "common/GMemberReflectionT.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "courtier/GSlotOutcome.hpp"
#include "geneva/oa/GActionCriterionT.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GHaltCriteria.hpp" // HaltScope
#include "geneva/oa/GHaltCriterionT.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief Ends the evaluation of an umbrella-individual whose sub-run a stop request cut short: the
 * candidate gets no result, and the meta-EA drops the meta-iteration (see GMetaEvolutionaryAlgorithm)
 */
[[noreturn]] void throwSubRunInterrupted(std::string_view umbrella);

/******************************************************************************/
/**
 * @brief The growing budget of a meta-optimization: the iterations every sub-run of a meta-iteration
 * gets, the same for all its candidates and growing from one meta-iteration to the next
 */
struct GMetaBudget {
    double start = 1.;     ///< The budget of the first meta-iteration
    double factor = 1.;    ///< The growth from one meta-iteration to the next
    std::uint32_t cap = 1; ///< The largest budget

    /** @brief The budget of a meta-iteration g: min(cap, round(start * factor^g)), at least 1 */
    [[nodiscard]] std::uint32_t iterations(std::uint32_t meta_iteration) const;
};

/******************************************************************************/
/**
 * @brief What GMetaEvolutionaryAlgorithm and GMetaOptimizationMonitor ask of an umbrella-individual:
 * how many evaluations may run at once, how the cost of an evaluation grows with the meta-iteration,
 * the values of the knobs it stands for, and its rating after the search. An umbrella that does not
 * implement it is evaluated without a limit and at a constant cost, and is not rated again.
 */
class GMetaUmbrellaI { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    virtual ~GMetaUmbrellaI() = default;
    /** @brief The evaluations that may run at once (0: no limit) @return Their number */
    [[nodiscard]] virtual std::size_t maxConcurrentEvaluations() const = 0;
    /**
     * @brief The relative cost of an evaluation in a meta-iteration, in any unit
     * @param meta_iteration The meta-iteration @return The cost
     */
    [[nodiscard]] virtual double iterationCost(std::uint32_t meta_iteration) const = 0;
    /** @brief The knobs and their values, in a fixed order @return Name and value of each */
    [[nodiscard]] virtual std::vector<std::pair<std::string, double>> knobs() const = 0;
    /**
     * @brief How many times as many sub-runs as evaluate() finalRating() makes
     * @return The factor; 0: the settings are not rated again after the search
     */
    [[nodiscard]] virtual std::size_t finalRatingFactor() const = 0;
    /**
     * @brief Rates the knobs' values after the search, with new sub-runs (finalRatingFactor()) that
     * are reduced to a result as those of evaluate() are. Called for several umbrellas at once
     * @return The raw results, as many as evaluate() returns
     */
    [[nodiscard]] virtual std::vector<double> finalRating() const = 0;
};

/******************************************************************************/
/**
 * @brief The meta-optimization evolutionary algorithm: an EA that tunes an optimization algorithm's own
 * parameters by treating each candidate parameter-set as an individual whose fitness is the quality the
 * tuned algorithm achieves.
 *
 * @details
 * This is a standard evolutionary algorithm whose population members are "umbrella" individuals
 * (GMetaOptimizerIndividualT), each encoding a vector of hyper-parameters \f$\boldsymbol{\theta}\f$ for an
 * inner algorithm (e.g. an EA's \f$\sigma\f$ bounds, \f$\sigma\f$-adaption strength, adaption probability,
 * parent/child counts). The meta-objective is the @e expected solution quality the inner algorithm reaches
 * with those parameters: evaluating an umbrella individual runs \f$R\f$ independent sub-optimizations of
 * the target problem configured with \f$\boldsymbol{\theta}\f$ and aggregates their results,
 * \f[
 *   F(\boldsymbol{\theta}) \;=\; \frac{1}{R}\sum_{r=1}^{R} q_r(\boldsymbol{\theta}),
 * \f]
 * where \f$q_r\f$ is the best fitness (or the solver-call count, per the configured target) of run
 * \f$r\f$. Averaging over \f$R\f$ runs damps the stochastic noise of a single optimization so the meta-EA
 * selects on robust, repeatable performance rather than a lucky seed. The outer loop is then the ordinary
 * EA: \f$(\mu,\lambda)\f$ / \f$(\mu+\lambda)\f$ selection, adaption and sorting over the
 * \f$\boldsymbol{\theta}\f$ genomes. It is the SINGLE facility for meta-optimization in Geneva.
 *
 * @par Two-tier evaluation (deadlock-free nesting)
 * The only thing it changes about GEvolutionaryAlgorithm is WHERE its population is evaluated: a meta-EA
 * evaluates its umbrella-individuals on its OWN orchestration thread pool, NOT through the process-wide
 * work consumer. Each umbrella-individual's evaluation in turn runs a sub-optimization whose fine-grained
 * work items DO go to the one work consumer. So the meta level is just an orchestration pool -- never a
 * second consumer -- which keeps the "one consumer per process" rule intact AND avoids deadlock: the
 * orchestration pool and the work consumer are distinct pools, so an umbrella-individual blocking on its
 * sub-optimization's results (handled by the work consumer) never starves the pool it is running on.
 *
 * @par An umbrella-individual of your own creates its sub-run in evaluate()
 * What an individual holds by std::shared_ptr it shares with its clones, and the clones are evaluated
 * at the same time. An inner algorithm (or a GOptimizer, a factory, a monitor of the sub-run) kept as
 * such a member would run in several threads at once. So evaluate() creates them, in each call, as
 * GMetaOptimizerIndividualT does; a member holds only what the evaluations read.
 *
 * @par An interrupted meta-iteration is dropped
 * When a stop was requested (a batch system's warning, Gem::Common::stopRequested()) and an umbrella
 * of the iteration has no result -- its sub-run was cut short (throwSubRunInterrupted()) or not
 * started --, the meta-iteration is dropped as that of any algorithm (dropIteration_()): the run ends
 * with the state before it, which its final checkpoint holds, and a run resumed from it makes the
 * iteration again. It counts neither as an iteration nor as one without improvement. A candidate
 * that was scored before the stop still joins the archive of the bests. An interrupted first
 * iteration has no state before it: the run writes no checkpoint, and a new run starts from the
 * beginning.
 *
 * @par Limits of a meta-run
 * At most n_orchestration_threads umbrellas (0: the hardware threads) are evaluated at once, and
 * no more than an umbrella's GMetaUmbrellaI::maxConcurrentEvaluations(). With max_duration set, a
 * meta-iteration that would end beyond it does not start: the estimate is the time of the last
 * meta-iteration, scaled by the rounds the orchestration pool needs for the candidates of either and
 * by the growth of GMetaUmbrellaI::iterationCost().
 *
 * @par The final rating
 * The best of many noisy ratings is too good, and the setting it belongs to is partly the luckiest
 * one. So after the last meta-iteration every setting in the archive of the bests is rated with new
 * sub-runs, GMetaUmbrellaI::finalRatingFactor() times as many as in the search (default 3, 0: off) and
 * with the budget of the last meta-iteration. The archive then holds these ratings alone, one entry per
 * setting, and is sorted by them: its best is the setting chosen. Its rating is again the best of
 * several, so this setting is rated once more, independently, with as many sub-runs. That value is
 * the one bestGlobalFitness() returns and the log gives; the archive's entry keeps the rating it was
 * chosen by, and getBestGlobalIndividual() with it.
 *
 * The ratings count as evaluations, one each. They are left out, which the log says, in a PARETO
 * sorting mode (it has no single best), after a stop, after an early end, and where they would exceed
 * max_evaluations, max_duration or the limits of the whole run; with a time limit they are estimated
 * from the last meta-iteration of this job, and left out if it made none. A rating that a stop request
 * or an error cuts short changes nothing. The final checkpoint is written before: it holds the ratings of the
 * search, and a run resumed from it is rated at its own end.
 *
 * That promising settings get more runs than others is published practice: racing goes on evaluating
 * the configurations that survive (Birattari et al. 2002), SMAC compares with its incumbent on more and
 * more runs (Hutter et al. 2011), and an evolution strategy evaluates solutions again to see how much
 * noise changes their order (Hansen et al. 2009).
 * - M. Birattari, T. Stuetzle, L. Paquete, K. Varrentrapp, "A Racing Algorithm for Configuring
 *   Metaheuristics", GECCO 2002, pp. 11-18.
 * - F. Hutter, H. H. Hoos, K. Leyton-Brown, "Sequential Model-Based Optimization for General Algorithm
 *   Configuration", LION 5, LNCS 6683, pp. 507-523, 2011.
 * - N. Hansen, A. S. P. Niederberger, L. Guzzella, P. Koumoutsakos, "A Method for Handling Uncertainty
 *   in Evolutionary Optimization With an Application to Feedback Control of Combustion", IEEE
 *   Transactions on Evolutionary Computation 13(1), pp. 180-197, 2009.
 *
 * It derives from GEvolutionaryAlgorithm to reuse all of the evolutionary machinery (selection, adaption,
 * sorting, personality traits -- its individuals are evolved exactly like an EA's, hence the EA's
 * mnemonic "ea", which it inherits); it overrides only the per-generation evaluation seam
 * (evaluatePopulationRange_), the last offer to the archive (offerLastPopulation_) and clone_(). It
 * derives through GOptimizationAlgorithmT so that the name it states is the one it reports.
 */
class GMetaEvolutionaryAlgorithm // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GMetaEvolutionaryAlgorithm, GEvolutionaryAlgorithm> {
protected:
    /***************************************************************************/
    /**
     * @brief Single declaration of this class's local data members (mutable access). The transient
     * orchestration_pool_ is deliberately NOT part of this tuple. Defined before its inline callers
     * (serialize(), the copy constructor) so the deduced return type is available to them.
     *
     * @return A tuple of named, comparable/serializable references to this object's local data members
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("n_orchestration_threads_", self.n_orchestration_threads_)
        );
    }

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    // serialize(), load_(), compare_(), name_() and clone_() are all generated by the
    // GOptimizationAlgorithmT scaffold from class_name and localMembers_(). The mixin's clone_() builds a
    // GMetaEvolutionaryAlgorithm (Derived), so it deep-clones the whole meta-EA with no slicing. The transient orchestration_pool_ stays out of
    // localMembers_(), so it is neither serialized, compared, nor copied (rebuilt on first use).
    ///////////////////////////////////////////////////////////////////////

public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold. The mnemonic (oa_mnemonic,
    // inherited) stays the EA's "ea": the umbrella-individuals are evolved exactly like an EA's and
    // carry EA traits, and the EA's adaption config (registered under "ea") applies to them.
    static constexpr std::string_view class_name = "GMetaEvolutionaryAlgorithm";
    static constexpr std::string_view oa_algorithm_name = "Meta Evolutionary Algorithm";

    /** @brief The default constructor */
    GMetaEvolutionaryAlgorithm();
    /**
     * @brief The copy constructor. The orchestration pool is transient run state, so a copy starts
     * without one (it is re-established on first use); the local config members are copied through
     * localMembers_(), the same single source serialize()/load_()/compare_() use.
     * @param cp The meta-EA to copy
     */
    GMetaEvolutionaryAlgorithm(const GMetaEvolutionaryAlgorithm &cp)
      : GOptimizationAlgorithmT<GMetaEvolutionaryAlgorithm, GEvolutionaryAlgorithm>(cp) {
        Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
        /* orchestration_pool_ deliberately left null -- rebuilt on first use */
    }
    /**
     * @brief Takes over every setting of a configured evolutionary algorithm, its adaption
     * configuration or the rules of its adaption file included
     */
    explicit GMetaEvolutionaryAlgorithm(const GEvolutionaryAlgorithm &settings);
    ~GMetaEvolutionaryAlgorithm() override = default;

    /**
     * @brief Sets the number of umbrella-individuals evaluated in parallel on the orchestration pool.
     * @param n The orchestration-pool size; 0 means the hardware threads assigned to the process
     */
    void setNOrchestrationThreads(unsigned int n) {
        n_orchestration_threads_ = n;
    }
    /**
     * @brief Retrieves the configured orchestration-pool size (0: the assigned hardware threads).
     * @return The configured number of orchestration threads
     */
    [[nodiscard]] unsigned int nOrchestrationThreads() const {
        return n_orchestration_threads_;
    }

protected:
    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Clears what the last run left: the times of its meta-iterations and its pool */
    void init() override;

    /***************************************************************************/
    /**
     * @brief Evaluates the population's [start, end) range on this meta-EA's OWN orchestration thread
     * pool instead of the process-wide work consumer. Each item's process() runs an umbrella-individual
     * (which spawns a sub-optimization that uses the work consumer). A local evaluation never stays
     * outstanding -- process() either succeeds (PROCESSED) or records a caught exception. A failed
     * umbrella-individual is treated as in every algorithm of parents and children
     * (repairSlots_()): its slot is filled with a copy of an evaluated candidate; a start parent
     * that was filled in at random is drawn anew and evaluated.
     *
     * @param start First population index to evaluate (inclusive)
     * @param end One past the last population index to evaluate
     * @return The outcome of every slot of the range
     */
    Gem::Courtier::GBatchOutcome
    evaluatePopulationRange_(std::size_t start, std::size_t end) override;

    /**
     * @brief One iteration of the EA, whose time is kept for the look-ahead
     * @return The best fitness of the iteration
     */
    Fitness cycleLogic_() override;
    /** @brief An interrupted iteration is dropped (see the class) @return true */
    [[nodiscard]] bool keepsStateBefore_() const override {
        return true;
    }
    /**
     * @brief The meta-EA cannot be restarted: whether a new search over whole optimization runs is of
     * use has not been looked at, and its look-ahead on the time knows no attempts
     * @return Nothing
     */
    [[nodiscard]] std::optional<std::uint64_t>
    attemptEvaluations_([[maybe_unused]] double growth) const override {
        return std::nullopt;
    }
    /** @brief Offers the last population as the EA does, then rates the archive anew (see the class) */
    void offerLastPopulation_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;

private:
    /// What the orchestration pool runs for an individual
    using task_type = void (*)(Genome::GGenome &);
    /**
     * @brief Builds the orchestration pool on first use
     * @param sample An individual, which may limit the evaluations at once; empty: no limit
     */
    void preparePool_(Genome::GGenome const *sample);
    /**
     * @brief Runs a task for each individual on the orchestration pool and waits for all of them
     * @param individuals The individuals @param task The task, which processes one
     * @return The message of the exception that ended each task; empty: none did
     */
    std::vector<std::string>
    runOnPool_(std::vector<Genome::GGenome *> const &individuals, task_type task);
    /** @brief The final rating of the settings in the archive (see the class) */
    void rateAnew_(Genome::GGenomeFixedSizePriorityQueue &best_individuals);
    /** @brief Rates individuals anew (GMetaUmbrellaI::finalRating()) */
    bool rate_(std::vector<Genome::GGenome *> const &individuals);
    /** @brief Why the final rating is left out; empty: it is not */
    [[nodiscard]] std::string whyNotRated_(std::size_t n_settings, std::size_t factor) const;
    /**
     * @brief Evaluates the due candidates of a range on the orchestration pool and writes how each
     * evaluation went into the range's outcome; reports the failures. A stop request that left a
     * candidate without a result drops the iteration.
     * @param start The first population index of the range
     * @param outcome The outcome of the range, one slot per position
     */
    void evaluateDue_(std::size_t start, Gem::Courtier::GBatchOutcome &outcome);

    class GDurationLookAhead;
    /**
     * @brief The time a limit leaves for further meta-iterations
     * @param scope Whose limit: the setting max_duration, or that of the whole run
     * @return The time; not set without the limit
     */
    [[nodiscard]] std::optional<std::chrono::duration<double>> timeLeft_(HaltScope scope) const;
    /**
     * @brief The rounds in which the orchestration pool evaluates candidates, each at most as many as it
     * has threads
     * @param n_candidates Their number @return The rounds
     */
    [[nodiscard]] double poolRounds_(std::uint64_t n_candidates) const;

    /***************************************************************************/
    std::unique_ptr<Gem::Common::Concurrency::GThreadPool>
        orchestration_pool_; ///< transient: a run-time resource, built on first use
    /// transient: the time the meta-iterations of this job took (a resumed job measures its own)
    std::chrono::duration<double> job_time_{0.};
    /// transient: the time of the last meta-iteration per round of the orchestration pool
    std::chrono::duration<double> round_time_{0.};
    unsigned int n_orchestration_threads_ =
        0; ///< Orchestration-pool size (0: the hardware threads assigned to the process)
};

/******************************************************************************/
/**
 * The next meta-iteration would end beyond the setting max_duration, or beyond the time limit of
 * the whole run, by the time the last one took ("max_duration", "max_run_duration"; LIMIT). Either
 * ends the algorithm alone: what is left of the run may do for a later one
 */
class GMetaEvolutionaryAlgorithm::GDurationLookAhead final
  : public GActionCriterionT<GDurationLookAhead, GHaltCriterionT<GMetaEvolutionaryAlgorithm>> {
public:
    /** @brief The constructor @param scope Whose time limit is looked at */
    explicit GDurationLookAhead(HaltScope scope)
      : GActionCriterionT(
            HaltAction::END_ALGORITHM,
            scope == HaltScope::RUN ? "max_run_duration" : "max_duration",
            HaltKind::LIMIT
        )
      , scope_(scope) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GMetaEvolutionaryAlgorithm const &meta, HaltContext const &now) override;
    [[nodiscard]] bool isOff_(GOptimizationAlgorithmBase const &algorithm) const override;

    HaltScope scope_; ///< Whose time limit is looked at
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
