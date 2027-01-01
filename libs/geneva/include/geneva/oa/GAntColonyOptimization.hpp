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

// Standard headers go here
#include <cstddef>
#include <ostream>
#include <random>
#include <string_view>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GFixedSizePriorityQueueT.hpp" // the solution archive IS the bounded top-k queue
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief One archived ACOR solution: a candidate parameter vector plus the fitness it scored.
 *
 * The parameters are the individual's ACTIVE floating-point values in the normalized internal
 * coordinate; the fitness is the min-only transformed one, so the archive always ranks as a
 * minimization regardless of the problem's MaxMode.
 */
struct ACOSolution {
    std::vector<double> parms; ///< The candidate's active floating-point parameters
    double fitness = 0.;       ///< Its min-only transformed fitness (smaller is better)

    /**
     * @brief Value equality over both members.
     * @param other The solution to compare against. @return true iff both records are equal.
     */
    bool operator==(const ACOSolution &other) const = default;
};

/**
 * @brief Streams a solution, so the comparison DSL can report a differing archive entry.
 * @param stream The stream to write to. @param sol The solution to write. @return The stream.
 */
inline std::ostream &operator<<(std::ostream &stream, const ACOSolution &sol) {
    stream << "ACOSolution{fitness=" << sol.fitness << ", n_parms=" << sol.parms.size() << "}";
    return stream;
}

/**
 * @brief Non-intrusive GArchive (de)serializer for a solution record.
 * @tparam archive_type The GArchive codec type. @param ar The archive. @param sol The record.
 */
template <class archive_type>
void gem_archive_serialize(archive_type &ar, ACOSolution &sol) {
    Gem::Common::archiveNamed(ar, "parms", sol.parms);
    Gem::Common::archiveNamed(ar, "fitness", sol.fitness);
}

/******************************************************************************/
/**
 * @brief ACOR's solution archive: the k best solutions seen, ranked best-first.
 *
 * This is exactly the fixed-size priority queue's contract -- a runtime capacity, insertion that
 * keeps the container ordered, eviction of the worst on overflow, and a bulk add that merges a batch
 * and truncates in one call -- so it IS that queue rather than a second implementation of it. Value
 * storage is the natural holder: a solution record is plain data with no identity of its own.
 *
 * The archive is the algorithm's run state: initRunState_() builds it for a new run, and it is part of
 * the algorithm's member list, so a checkpoint carries it and a resumed run goes on with it.
 */
class GACOSolutionArchive // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<
        GACOSolutionArchive,
        Gem::Common::GValueFixedSizePriorityQueueT<ACOSolution>> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief This class adds no own members; the explicit empty declaration is required
     * (the mixin's deleted fallback rejects a missing one).
     */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GACOSolutionArchive";

    /** @brief The default constructor (an unsized archive; initRunState_() sets the capacity k). */
    GACOSolutionArchive() = default;
    /**
     * @brief Initialization with the archive size k.
     * @param max_size The maximum number of solutions the archive keeps.
     */
    explicit GACOSolutionArchive(std::size_t max_size)
      : Gem::Common::GReflectiveInterfaceT<
            GACOSolutionArchive,
            Gem::Common::GValueFixedSizePriorityQueueT<ACOSolution>>(max_size) {
    }
    /** @brief The copy constructor. @param cp The archive to copy. */
    GACOSolutionArchive(const GACOSolutionArchive &cp) = default;
    ~GACOSolutionArchive() override = default;

protected:
    /**
     * @brief The ranking criterion: the record's own (min-only) fitness.
     * @param sol The archived solution. @return Its fitness.
     */
    [[nodiscard]] double evaluation(const ACOSolution &sol) const override {
        return sol.fitness;
    }
};

/******************************************************************************/
/**
 * @brief The settings of ant colony optimization (ACOR): the base's, the archive and the ants.
 */
struct GAntColonyOptimizationSettings : GOptimizationAlgorithmSettings {
    /// The archive size k (the continuous pheromone model, at least 2): the population size
    std::size_t archive_size = 50;
    std::size_t n_ants = 10; ///< The number of ants m constructed per iteration (> 0)
    double q = 1.e-4;        ///< The locality / intensification parameter (> 0)
    double xi = 0.85;        ///< The evaporation / convergence-speed parameter (> 0)

    /**
     * How slow, missing and failed evaluations are treated (the all-values preset: the algorithm
     * takes no late results, so it waits for every one)
     */
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::allValues();

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GAntColonyOptimizationSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GOptimizationAlgorithmSettings::keys(),
                "max_stall_iterations",
                "100 to 200 suits most problems: an iteration is only n_ants evaluations,\n"
                "so many of them pass without an improvement"
            ),
            std::make_tuple(
                setting(
                    "archive_size",
                    &S::archive_size,
                    "The size k of the ACOR solution archive (the continuous pheromone model; at "
                    "least 2)"
                ),
                setting(
                    "n_ants",
                    &S::n_ants,
                    "The number of ants m constructed (and evaluated) per iteration"
                ),
                setting(
                    "q",
                    &S::q,
                    "The ACOR locality / intensification parameter q (> 0; small = strong "
                    "intensification)"
                ),
                setting(
                    "xi",
                    &S::xi,
                    "The ACOR evaporation / convergence-speed parameter xi (> 0)"
                ),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GAntColonyOptimizationSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * GAntColonyOptimization implements ACOR -- Ant Colony Optimization for
 * continuous domains, as introduced by Socha & Dorigo (2008). It is a
 * population-based, derivative-free global optimizer.
 *
 * @brief Continuous Ant Colony Optimization (ACOR, Socha & Dorigo 2008).
 *
 * @details
 *
 * <h3>The solution archive as a continuous pheromone model</h3>
 *
 * Classical (combinatorial) ant colony optimization deposits pheromone on the
 * edges of a discrete graph. In a continuous search space there are no
 * discrete edges, so ACOR replaces the discrete pheromone table by a
 * \em solution \em archive
 * \f[
 *   T = \{\, s_1, s_2, \dots, s_k \,\}, \qquad s_l \in \mathbb{R}^n ,
 * \f]
 * an ordered set of \f$k\f$ complete candidate solutions of dimension \f$n\f$,
 * kept sorted best-first by their (min-only transformed) fitness, so that
 * \f$s_1\f$ is the incumbent best. The archive \em is the pheromone: each
 * member spawns a Gaussian kernel from which new solutions ("ants") are
 * sampled, and intensification happens by ranking rather than by additive
 * deposition/evaporation on edges.
 *
 * <h3>Ranked Gaussian weights and selection probabilities</h3>
 *
 * Archive member \f$l\f$ (with rank \f$l=1\f$ being the best) is assigned a
 * weight drawn from a Gaussian centred on the top rank,
 * \f[
 *   w_l \;=\; \frac{1}{q\,k\,\sqrt{2\pi}}\,
 *             \exp\!\left( -\,\frac{(l-1)^2}{2\,q^2\,k^2} \right),
 *   \qquad l = 1,\dots,k .
 * \f]
 * The locality parameter \f$q>0\f$ controls intensification: a small \f$q\f$
 * concentrates the weights on the very best members (strong exploitation),
 * while a large \f$q\f$ flattens them towards a uniform preference
 * (exploration). A guiding member is then chosen by roulette-wheel selection
 * with probability
 * \f[
 *   p_l \;=\; \frac{w_l}{\displaystyle\sum_{j=1}^{k} w_j}.
 * \f]
 *
 * <h3>Per-dimension Gaussian kernel sampling</h3>
 *
 * One new solution (one ant) is built dimension by dimension and
 * independently. For each dimension \f$i = 1,\dots,n\f$:
 * <ol>
 *   <li>a guiding member \f$l\f$ is drawn from \f$\{p_l\}\f$ by roulette wheel;</li>
 *   <li>its bandwidth in dimension \f$i\f$ is the \f$\xi\f$-scaled average
 *       distance of the chosen member to all other archive members in that
 *       dimension,
 *       \f[
 *         \sigma_{l,i} \;=\; \xi \cdot \frac{1}{k-1}
 *           \sum_{\substack{e=1 \\ e \neq l}}^{k}
 *           \bigl|\, s_e[i] - s_l[i] \,\bigr| ;
 *       \f]
 *       the evaporation / convergence-speed parameter \f$\xi>0\f$ plays the
 *       role of pheromone evaporation: a smaller \f$\xi\f$ shrinks the sampling
 *       width and accelerates convergence;</li>
 *   <li>the new coordinate is drawn from the kernel
 *       \f[
 *         x_{\text{new}}[i] \;\sim\; \mathcal{N}\!\bigl( s_l[i],\, \sigma_{l,i} \bigr).
 *       \f]
 *       \f$\sigma_{l,i}\f$ is at least \f$10^{-8}\f$ of the range, so that an archive whose
 *       members agree in that dimension still moves.</li>
 * </ol>
 * The sampled vector is written back through the genome, so Geneva's
 * constrained parameter objects fold/clamp it into the feasible box
 * automatically.
 *
 * <h3>Archive update (merge + truncate)</h3>
 *
 * Per iteration \f$m\f$ ants are constructed and evaluated. The newly
 * evaluated ants are merged with the current archive, the union is re-sorted
 * best-first, and the worst members are discarded to truncate it back to the
 * best \f$k\f$:
 * \f[
 *   T' \;=\; \operatorname{best}_k\bigl( T \cup \{x^{(1)},\dots,x^{(m)}\} \bigr).
 * \f]
 * The reported best solution is always \f$s_1\f$ (archive[0]).
 *
 * <h3>Contrast with particle swarm optimization</h3>
 *
 * ACOR is fundamentally different from particle swarm optimization. A swarm
 * carries per-particle \em velocities and moves each particle deterministically
 * (plus noise) towards a blend of its personal best and the neighbourhood/global
 * best. ACOR has \em no velocities and no per-individual memory: every new
 * solution is \em sampled afresh from a probabilistic model -- a ranked archive
 * of elite solutions, each defining a Gaussian kernel. Exploration is therefore
 * governed by the spread of the archive (and \f$q\f$, \f$\xi\f$), not by inertia
 * and cognitive/social acceleration terms.
 *
 * <h3>Reuse of Geneva ES/EA facilities</h3>
 *
 * The implementation deliberately reuses existing Geneva machinery where the
 * mathematics overlaps with evolutionary strategies (ES) and evolutionary
 * algorithms (EA):
 * <ul>
 *   <li>the solution archive is conceptually the EA's ranked parent set;
 *       ranking uses the same min-only transformed fitness helper
 *       (Gem::Geneva::minOnlyTransformedFitness) and isStrictlyBetter()/settings().max_mode
 *       so that maximisation problems are handled transparently;</li>
 *   <li>the per-dimension Gaussian kernel sampling is an ES-style mutation; it
 *       reuses the algorithm's inherited random-number generator
 *       (GOptimizationAlgorithmBase::gr_) together with hap's normal distribution
 *       and the inherited uniform_real_distribution_ (the latter for the roulette
 *       wheel), exactly as the swarm and sep-CMA-ES strategies draw their
 *       randomness;</li>
 *   <li>candidate parameters are read and written through the standard flat
 *       genome FP channels (internalFpValues, setInternalFpValues) with
 *       ActivityMode::ADAPTED, and the population is evaluated through the one
 *       process consumer via workOnPopulation(), mirroring the other from-scratch
 *       flat-genome optimizers (e.g. GSepCmaEvolutionStrategy, GStandardPSO2011).</li>
 * </ul>
 *
 * ACOR is FP-only (continuous) and needs no adaption configuration: mutation is
 * performed by the algorithm's sampling, not by per-parameter adaptors.
 *
 * A restart (the setting max_restarts) keeps the sizes: with an archive and ants that double each time
 * the search came less close to the optimum of multimodal functions for the same number of evaluations,
 * and an ant takes time in proportion to the archive.
 *
 * @par References
 * - K. Socha and M. Dorigo, "Ant colony optimization for continuous domains",
 *   European Journal of Operational Research, 185(3):1155-1173, 2008.
 */
class GAntColonyOptimization // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GAntColonyOptimization> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GAntColonyOptimization";
    static constexpr std::string_view oa_algorithm_name = "Ant Colony Optimization (continuous)";
    static constexpr std::string_view oa_mnemonic = "acor";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class's local data members (drives serialize/load/compare).
     * The configuration (k, m, q, xi) and the solution archive are persisted, so a run resumed from a
     * checkpoint goes on with its archive; the selection probabilities follow from k and q.
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("archive_", self.archive_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    GAntColonyOptimization() = default;
    GAntColonyOptimization(const GAntColonyOptimization &) = default;
    ~GAntColonyOptimization() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GAntColonyOptimizationSettings;
    /**
     * @brief The settings of this algorithm; a change takes effect at the start of the next run,
     * which checks them @return The settings
     */
    [[nodiscard]] settings_type &settings() override {
        return settings_;
    }
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const settings_type &settings() const override {
        return settings_;
    }

    /**
     * @brief Changes this algorithm for the standard tests: the base's change and its archive size.
     * @return Whether the algorithm was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when optimize() was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /** @brief Builds the run state of a new run: the initial archive */
    void initRunState_() override;

    /** @brief Constructs the m new ant solutions for this iteration */
    virtual void constructAnts();
    /** @brief Merges the freshly evaluated ants into the archive and truncates to k */
    virtual void updateArchive();

    /***************************************************************************/

private:
    /***************************************************************************/
    // Overloaded or virtual base functions. name_(), clone_(), getAlgorithmName_(),
    // getAlgorithmMnemonic_() are generated by the GOptimizationAlgorithmT scaffold.

    /** @brief The actual business logic performed during each iteration */
    Fitness cycleLogic_() override;
    /** @brief Triggers fitness calculation of the relevant individuals via the one process consumer */
    void evaluatePopulation_() override;

    /**
     * @brief Draws a failed seed anew: the archive needs k seeds, and copies would narrow the kernels
     * sampled around them. The slot of a failed ant, and of a seed after the last round, gets the
     * default's copy; such an ant does not enter the archive (updateArchive()).
     */
    void repairSlots_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    ) override;

    /** @brief Fills the archive of the iteration with the individuals it evaluated */
    void updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;
    /** @brief The number of items the current iteration evaluates */
    [[nodiscard]] std::size_t getNProcessableItems_() const;

    /**
     * @brief The evaluations of the next iteration (exact): the seeds of the archive in the first
     * iteration of a run, without those that arrived evaluated, the new ants afterwards
     * @return The number of evaluations of the next iteration
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /** @brief The evaluations of the first iteration of an attempt @param growth 1 @return The archive */
    [[nodiscard]] std::optional<std::uint64_t>
    attemptEvaluations_([[maybe_unused]] double growth) const override {
        return settings_.archive_size;
    }

    /** @brief Resizes the population to the desired level and does some error checks */
    void adjustPopulation_() override;
    /** @brief The nominal size of the population: the archive size @return It */
    [[nodiscard]] std::size_t configuredPopulationSize_() const override;
    /** @brief The start individuals a new run uses @return Their number and the key that sets it */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed_() const override {
        return {.n = settings_.archive_size, .setting = "archive_size"};
    }

    /***************************************************************************/
    // Algorithm-internal helpers
    /** @brief Builds the roulette wheel over the archive ranks from the weights w_l */
    void computeSelectionProbabilities();
    /** @brief Seeds (and randomizes) the initial candidates into the first k population slots */
    void seedInitialArchive();
    /**
     * @brief Reads an evaluated population slot back into an archivable solution record
     * @param pos The population slot to read. @return The slot's parameters and min-only fitness.
     */
    ACOSolution solutionFromSlot(std::size_t pos);

    /***************************************************************************/
    // The archive: built by initRunState_() for a new run, held by a resumed run's checkpoint

    /// transient: the number of active floating point parameters, derived from the genome in init()
    std::size_t n_fp_parms_ = 0;

    /**
     * The k archived solutions (the pheromone), ranked best-first; empty until the first iteration
     * of a new run has evaluated its seeds
     */
    GACOSolutionArchive archive_;

    /// transient: the roulette wheel over the archive ranks (probabilities p_l), built from k and q in init()
    std::discrete_distribution<std::size_t> archive_choice_;

    /// transient: the outcome of the iteration's submission, which says whose slots were filled
    Gem::Courtier::GBatchOutcome outcome_;

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
