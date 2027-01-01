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
#include <string_view>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The settings of the standard particle swarm optimization 2011: the base's, the swarm and
 * the number of particles each one informs.
 */
struct GStandardPSO2011Settings : GOptimizationAlgorithmSettings {
    /// The number of particles (at least 2): the population size
    std::size_t swarm_size = 40;
    std::size_t n_informed = 3; ///< The number of particles each particle informs (> 0)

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
        using S = GStandardPSO2011Settings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GOptimizationAlgorithmSettings::keys(),
                "max_stall_iterations",
                "50 is enough, whatever the number of parameters"
            ),
            std::make_tuple(
                setting(
                    "swarm_size",
                    &S::swarm_size,
                    "The number of particles in the swarm (at least 2)."
                ),
                setting(
                    "n_informed",
                    &S::n_informed,
                    "The number of particles each particle informs (K, default 3)."
                )
                    .formerly("n_informants"),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GStandardPSO2011Settings &) const = default;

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
 * @brief A from-scratch implementation of Maurice Clerc's "Standard PSO 2011" (SPSO-2011).
 *
 * @details
 * SPSO-2011 is a rotation-invariant variant of particle swarm optimization that draws the next
 * candidate position from a hypersphere built around a center of gravity, rather than updating each
 * coordinate independently. This removes the coordinate-system dependence of classical PSO.
 *
 * @par Swarm state
 * The swarm consists of \f$S\f$ particles (default \f$S = 40\f$). Particle \f$i\f$ is described by three
 * \f$n\f$-dimensional vectors, where \f$n\f$ is the number of active floating-point parameters of the
 * individual:
 * \f[
 *   x_i \in \mathbb{R}^n \quad\text{(position)},\qquad
 *   v_i \in \mathbb{R}^n \quad\text{(velocity)},\qquad
 *   p_i \in \mathbb{R}^n \quad\text{(personal best)}.
 * \f]
 * The position \f$x_i\f$ is held in the Geneva population (one individual per particle); the velocity
 * \f$v_i\f$ and personal best \f$p_i\f$ are kept in parallel arrays owned by the algorithm.
 *
 * @par Adaptive random informant topology
 * The swarm communicates through an adaptive random topology. Each particle \f$i\f$ informs \f$K\f$
 * other particles drawn uniformly at random <em>with replacement</em>, plus itself, so it informs
 * up to \f$K+1\f$ particles (default \f$K = 3\f$). This induces a directed adjacency: particle
 * \f$j\f$ is an informant of particle \f$i\f$ if \f$j\f$ chose \f$i\f$ (and every particle is its
 * own informant). The number of informants of a particle is therefore random, from itself alone to
 * the whole swarm. The <em>local best</em> of particle \f$i\f$ is
 * \f[
 *   l_i = \arg\min_{p_j,\; j \in \mathrm{informants}(i)} f(p_j),
 * \f]
 * i.e. the best personal best among all particles that inform \f$i\f$.
 *
 * The topology is regenerated at the start of an iteration <em>only if</em> the swarm's global best did
 * not improve during the previous iteration (and it is generated on the first iteration of every job).
 * A stagnating swarm therefore reshuffles its communication graph, which helps it escape local optima.
 *
 * @par Velocity and position update
 * SPSO-2011 uses the constants
 * \f[
 *   w = \frac{1}{2 \ln 2} \approx 0.721347, \qquad
 *   c = \frac{1}{2} + \ln 2 \approx 1.193147 .
 * \f]
 * For particle \f$i\f$ with personal best \f$p_i\f$ and local best \f$l_i\f$, two auxiliary points are
 * formed,
 * \f[
 *   P = x_i + c\,(p_i - x_i), \qquad
 *   L = x_i + c\,(l_i - x_i),
 * \f]
 * and the center of gravity \f$G_i\f$ is built. If the particle is its own best informant
 * (\f$p_i = l_i\f$) the 2-point center is used, otherwise the 3-point center:
 * \f[
 *   G_i =
 *   \begin{cases}
 *     \dfrac{x_i + P}{2}, & p_i = l_i, \\[2ex]
 *     \dfrac{x_i + P + L}{3}, & p_i \neq l_i .
 *   \end{cases}
 * \f]
 * A trial point \f$x'\f$ is then drawn from the hypersphere centered at \f$G_i\f$ with radius
 * \f$r = \lVert G_i - x_i \rVert\f$, by the default of the specification: a uniform direction on the
 * unit sphere, obtained from a standard normal vector \f$u \sim \mathcal{N}(0, I_n)\f$ via
 * \f$d = u / \lVert u \rVert\f$, and a uniform radius factor \f$\rho = U(0,1)\f$:
 * \f[
 *   x' = G_i + r\,\rho\,d .
 * \f]
 * The draw is denser near \f$G_i\f$ than a uniform draw from the ball. The uniform one
 * (\f$\rho = U(0,1)^{1/n}\f$) is not used: its \f$\rho\f$ tends to 1 as \f$n\f$ grows, every trial point
 * then sits at about the full radius from \f$G_i\f$, and the swarm does not contract in high dimension.
 * Finally the velocity and position are updated:
 * \f[
 *   v_i \leftarrow w\,v_i + (x' - x_i), \qquad
 *   x_i \leftarrow x_i + v_i .
 * \f]
 *
 * @par Initialization
 * The swarm works in the normalized internal coordinate, in which a bounded parameter occupies the box
 * \f$[-0.5, 0.5)\f$. Position \f$x_i\f$ is drawn uniformly from that box, the velocity by the rule of
 * the specification (its equation 3.4),
 * \f[
 *   v_{i,d} = U\bigl(-0.5 - x_{i,d},\; 0.5 - x_{i,d}\bigr),
 * \f]
 * and the personal best comes with the first evaluation,
 * \f$p_i = x_i\f$. A run resumed from a checkpoint keeps its positions, velocities and bests (they are
 * part of the checkpoint).
 *
 * @par Where Geneva departs from the specification, and why
 * - The first particles keep the individuals the run was given instead of a random position, so that a user's
 *   start point is part of the swarm, as in Geneva's other algorithms.
 * - Confinement: the specification puts a particle that left the box on the box's wall and reverses
 *   and halves the velocity component. Geneva's swarm never queries or clamps bounds: a position that
 *   overshoots a bounded parameter's range is folded back into range by the genome on assignment
 *   (continuous reflection), the velocity is kept, and an unbounded parameter roams freely. Boundaries
 *   belong to the genome, so that one rule holds for every algorithm.
 * - The update is synchronous: all particles move, then the whole swarm is evaluated at once through the
 *   one process consumer, then the bests are updated. The specification's reference code moves the
 *   particles one after the other in a random order; it names the synchronous form as the one parallel
 *   evaluation needs.
 * - Velocity cap: after the update each velocity component is clamped to \f$\pm 0.2\f$, a fifth of the
 *   normalized interval; the specification has no cap. The swarm contracts without it. Measured with 40
 *   particles over 1000 iterations and 100 parameters in [-5.12, 5.12) (10 runs each, median of the best
 *   fitness), the cap gives 2.9e-7 against 7.2e-7 on the sphere and 98 against 98 on the Rosenbrock
 *   function.
 *
 * A restart (the setting max_restarts) keeps the size of the swarm: a swarm that doubles each time was
 * neither better nor worse on multimodal functions for the same number of evaluations.
 *
 * @note Clean-room implementation: derived solely from the published SPSO-2011 specification, not adapted
 * from any existing PSO codebase, keeping it free of copyleft entanglement with Geneva's Apache-2.0
 * licence.
 *
 * @par References
 * - M. Clerc, "Standard Particle Swarm Optimisation -- From 2006 to 2011", version of 2012-09-23,
 *   HAL hal-00764996 (the SPSO-2011 specification).
 */
class GStandardPSO2011 // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GStandardPSO2011> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GStandardPSO2011";
    static constexpr std::string_view oa_algorithm_name = "Standard PSO 2011";
    static constexpr std::string_view oa_mnemonic = "spso2011";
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
     * The configuration and the swarm's run state (velocities, personal and global bests) are
     * persisted, so a run resumed from a checkpoint goes on with them; the informant topology is
     * transient (see below).
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("velocities_", self.velocities_),
            Gem::Common::makeCloneableContainerMember("personal_bests_", self.personal_bests_),
            Gem::Common::makeMember("global_best_fitness_", self.global_best_fitness_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    GStandardPSO2011() = default;
    /** @brief The copy constructor: the personal bests are cloned */
    GStandardPSO2011(const GStandardPSO2011 &cp);
    ~GStandardPSO2011() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GStandardPSO2011Settings;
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
     * @brief Changes this algorithm for the standard tests: the base's change and the number of
     * particles each one informs.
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
    /** @brief Builds the run state of a new run: the positions, velocities and bests */
    void initRunState_() override;

    /***************************************************************************/

private:
    /***************************************************************************/
    // Overloaded or virtual base functions. name_(), clone_(), getAlgorithmName_(),
    // getAlgorithmMnemonic_() are generated by the GOptimizationAlgorithmT scaffold.

    /** @brief The actual business logic performed during each iteration */
    Fitness cycleLogic_() override;
    /** @brief Triggers fitness calculation of all individuals via the one process consumer */
    void evaluatePopulation_() override;

    /**
     * @brief A particle whose evaluation failed goes to its own personal best, with its velocity: no
     * other particle's point becomes its best. A start point, which has none yet, is drawn anew;
     * the default's copy fills it after the last round.
     */
    void repairSlots_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    ) override;

    /**
     * @brief The evaluations of the next iteration (exact)
     * @return The size of the swarm, in the first iteration without the start individuals that arrived
     * evaluated
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /** @brief Draws the floating-point parameters of a new start @param start It */
    void drawStart_(Genome::GGenome &start) const override {
        drawFloatingPointStart_(start);
    }

    /** @brief Resizes the population to the swarm size, counts the floating point parameters, checks */
    void adjustPopulation_() override;
    /** @brief The nominal size of the population: the swarm size @return It */
    [[nodiscard]] std::size_t configuredPopulationSize_() const override;
    /** @brief The start individuals a new run uses @return Their number and the key that sets it */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed_() const override {
        return {.n = settings_.swarm_size, .setting = "swarm_size"};
    }

    /***************************************************************************/
    // Algorithm-internal helpers

    /** @brief (Re-)builds the random informant topology */
    void buildTopology();
    /** @brief Updates the velocity and position of every particle */
    void updatePositions();
    /** @brief Updates the personal bests and the global best; returns the best fitness of this iteration */
    Fitness updateBests();
    /** @brief The particle whose personal best is the best among the informants of a particle */
    std::size_t localBest(std::size_t particle) const;

    /***************************************************************************/
    // User-facing strategy parameters (configured by the user / factory)

    /***************************************************************************/
    // The swarm's run state: built by initRunState_() for a new run, held by a resumed run's checkpoint

    /// transient: the number of active floating point parameters, from the genome in adjustPopulation_()
    std::size_t n_fp_parms_ = 0;

    /// The per-particle velocity vectors
    std::vector<std::vector<double>> velocities_;
    /// The per-particle personal bests, evaluated and without scratch; empty before the first evaluation
    std::vector<std::unique_ptr<Genome::GGenome>> personal_bests_;

    /// The globally best (minimization) fitness
    double global_best_fitness_ = 0.;

    /**
     * transient: informs_[i][j] == true iff particle i informs particle j; the first iteration of
     * every job (a resumed one as well) builds the random topology anew
     */
    std::vector<std::vector<bool>> informs_;

    /**
     * transient: whether the global best improved in the previous iteration; it gates the topology
     * rebuild of the next one. init() clears it, so the first iteration of every job builds the
     * topology
     */
    bool global_best_improved_ = true;

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
