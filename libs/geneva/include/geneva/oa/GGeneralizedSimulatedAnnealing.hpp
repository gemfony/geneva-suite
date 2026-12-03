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
#include <cstdint>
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
 * Default values for the Generalized (Dual) Simulated Annealing algorithm.
 */
constexpr std::size_t DEFAULTGSANCHAINS = 1; ///< Number of independent Markov chains
constexpr double DEFAULTGSAQV = 2.62;        ///< Visiting (distribution) parameter q_v
constexpr double DEFAULTGSAQA = -5.0;        ///< Acceptance parameter q_a
constexpr double DEFAULTGSAT0 = 0.; ///< Initial visiting temperature (0 => derive from ranges)
constexpr std::uint32_t DEFAULTGSAREANNEAL =
    0; ///< Per-chain stall steps before a cooling-clock restart (0 = disabled)
constexpr double DEFAULTGSACOOLING =
    1.; ///< Cooling timescale: divides the step counter in the schedule (1 = strict/faithful schedule)

/** @brief Number of population slots used per chain (current + proposal) */
constexpr std::size_t GSA_SLOTS_PER_CHAIN = 2;
/** @brief Slot offset of the current ("incumbent") point within a chain block */
constexpr std::size_t GSA_CURRENT = 0;
/** @brief Slot offset of the proposal point within a chain block */
constexpr std::size_t GSA_PROPOSAL = 1;

/******************************************************************************/
/**
 * @brief The settings of generalized simulated annealing: the base's, the chains and the Tsallis
 * parameters of visiting, acceptance and cooling.
 */
struct GGeneralizedSimulatedAnnealingSettings : GOptimizationAlgorithmSettings {
    std::size_t n_chains = DEFAULTGSANCHAINS; ///< The number of independent Markov chains (> 0)
    double qv = DEFAULTGSAQV; ///< The visiting (distribution) parameter q_v, in ]1,3[
    double qa = DEFAULTGSAQA; ///< The acceptance parameter q_a (!= 1)
    double t0 = DEFAULTGSAT0; ///< The initial visiting temperature (0: derived from the ranges)
    /// The per-chain stall steps before a cooling-clock restart (0: none)
    std::uint32_t reannealing_steps = DEFAULTGSAREANNEAL;
    /// Divides the step counter of the schedule (1: strict Tsallis; larger cools slower; >= 1)
    double cooling_timescale = DEFAULTGSACOOLING;

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto settings() {
        using S = GGeneralizedSimulatedAnnealingSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            GOptimizationAlgorithmSettings::settings(),
            std::make_tuple(
                setting("n_chains", &S::n_chains, "The number of independent Markov chains"),
                setting(
                    "qv",
                    &S::qv,
                    "The Tsallis visiting (distribution) parameter q_v (in ]1,3[)"
                ),
                setting("qa", &S::qa, "The generalized acceptance parameter q_a (!= 1)"),
                setting(
                    "t0",
                    &S::t0,
                    "The initial visiting temperature T_qv(1)\n"
                    "(0 => derive from the parameter ranges)"
                ),
                setting(
                    "reannealing_steps",
                    &S::reannealing_steps,
                    "Per-chain stall steps before a cooling-clock restart (0 = disabled)"
                ),
                setting(
                    "cooling_timescale",
                    &S::cooling_timescale,
                    "Cooling timescale stretching the schedule (1 = strict Tsallis; larger = "
                    "slower "
                    "cooling, better for long high-dimensional runs)"
                )
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GGeneralizedSimulatedAnnealingSettings &) const = default;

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
 * GGeneralizedSimulatedAnnealing implements Generalized (Dual) Simulated
 * Annealing (GSA), the Tsallis-statistics generalization of classical simulated
 * annealing introduced by Tsallis & Stariolo and popularized by Xiang, Sun, Fan
 * & Gong (1997). It runs \f$P\f$ independent Markov chains in parallel
 * (Geneva-style "larger population" simulated annealing). Each chain keeps a
 * current point \f$x \in \mathbb{R}^n\f$ with energy \f$E(x)\f$ (the min-only
 * transformed fitness); the global best over all chains and iterations is
 * tracked by the standard Geneva best-individual machinery.
 *
 * GSA differs from the classical geometric-cooling Metropolis algorithm
 * (GSimulatedAnnealing) in three ways: a heavy-tailed (Tsallis) **visiting**
 * distribution, a **generalized** acceptance probability, and a **power-law**
 * cooling schedule.
 *
 * \par Power-law cooling
 * The artificial visiting temperature at step \f$t=1,2,\dots\f$ follows the
 * Tsallis schedule
 * \f[
 *   T_{q_v}(t) \;=\; T_{q_v}(1)\,
 *      \frac{2^{\,q_v-1}-1}{(1+t)^{\,q_v-1}-1},
 * \f]
 * which decays far more slowly (polynomially) than the geometric law
 * \f$T(t)=\alpha^t T(0)\f$ of the classical algorithm, so long exploratory
 * jumps remain possible for many more steps. The acceptance temperature is
 * coupled to it by
 * \f[
 *   T_{q_a}(t) \;=\; \frac{T_{q_v}(t)}{t}
 * \f]
 * With a cooling timescale (below) both use the stretched clock:
 * \f$T_{q_a}=T_{q_v}(t_{\mathrm{eff}})/t_{\mathrm{eff}}\f$.
 *
 * \par Cooling timescale (long, high-dimensional runs)
 * The strict schedule above advances its clock by one per step, so the visiting
 * temperature reaches near-local values within the first \f$\sim 10^2\f$ steps.
 * That is well matched to short or low-dimensional runs, but on a
 * high-dimensional landscape the chains freeze long before they have refined all
 * coordinates. A configurable \em cooling \em timescale \f$\kappa\ge 1\f$
 * therefore stretches the clock,
 * \f[
 *   t_{\mathrm{eff}} \;=\; 1 + \frac{t-1}{\kappa},
 * \f]
 * and both \f$T_{q_v}\f$ and \f$T_{q_a}\f$ are evaluated at \f$t_{\mathrm{eff}}\f$.
 * The faithful default \f$\kappa=1\f$ recovers the exact Tsallis schedule
 * (\f$t_{\mathrm{eff}}=t\f$); larger values cool proportionally more slowly so the
 * jumps stay useful across a long, time-bounded, high-dimensional search.
 * The initial visiting temperature \f$T_{q_v}(1)=T_0\f$ may be supplied
 * explicitly or, when left at \f$0\f$, defaults to one normalized parameter range
 * (the chains move in the normalized internal coordinate, whose interval has width 1).
 *
 * \par Tsallis visiting distribution
 * The exact generalized visiting density of Tsallis & Stariolo for a jump
 * \f$\Delta x \in \mathbb{R}^n\f$ is
 * \f[
 *   g_{q_v}(\Delta x) \;\propto\;
 *     \frac{\big[T_{q_v}(t)\big]^{-n/(3-q_v)}}
 *          {\Big\{1+(q_v-1)\,
 *             \dfrac{(\Delta x)^2}{\big[T_{q_v}(t)\big]^{2/(3-q_v)}}\Big\}^{
 *             \frac{1}{q_v-1}+\frac{n-1}{2}}}.
 * \f]
 * For \f$q_v\to 1\f$ this degenerates to a Gaussian; for \f$1<q_v<3\f$ it is a
 * heavy-tailed \f$n\f$-dimensional generalized-Cauchy/Student form whose tails
 * grow heavier (and whose long jumps become more frequent) as \f$q_v\f$
 * increases.
 *
 * \par The sampler implemented here (reproducible)
 * Rather than the exact (fiddly) inverse transform, this class draws a jump from
 * a Gaussian-core / heavy-tail mixture that reproduces the qualitative
 * behaviour of \f$g_{q_v}\f$ and -- crucially for a practical iteration budget --
 * makes the jump scale track the temperature \em polynomially. The strictly
 * faithful Tsallis exponent \f$1/(3-q_v)\f$ collapses the step size far too
 * quickly to be useful within a finite run, so the scale is instead tied
 * \em linearly to \f$T_{q_v}(t)\f$ (which itself decays polynomially):
 * \f[
 *   \tau(t) \;=\; \bar{L}\,\frac{T_{q_v}(t)}{T_{q_v}(1)} ,
 * \f]
 * where \f$\bar{L}\f$ is the jump scale. The derived initial visiting temperature
 * is set to \f$T_{q_v}(1)=\bar{L}=1\f$ (one normalized parameter range), so that the
 * \em initial jump scale is exactly \f$\tau(1)=1\f$ -- the full normalized range --
 * and \f$\tau(t)\f$ then decays exactly with the visiting
 * temperature, giving broad early exploration and fine late refinement within a
 * finite iteration budget. For each chain we then form the jump
 * \f[
 *   \Delta x \;=\; \tau(t)\;\frac{g}{|z|^{(q_v-1)/2}},
 *   \qquad g \sim \mathcal{N}(0,I_n),\;\; z \sim \mathcal{N}(0,1),
 * \f]
 * where \f$g\f$ is a fresh unit Gaussian vector and \f$z\f$ is a single scalar
 * Gaussian, clamped away from zero (\f$|z|\ge\varepsilon\f$) so the divisor is
 * finite. The Gaussian numerator gives a well-behaved core, while the random
 * scalar divisor \f$|z|^{-(q_v-1)/2}\f$ injects the heavy tail: for \f$q_v>1\f$
 * small \f$|z|\f$ occasionally produces very long jumps, with the tail growing
 * heavier as \f$q_v\to 3\f$ and vanishing (\f$\Delta x \to \tau\,g\f$, a pure
 * Gaussian) as \f$q_v\to 1\f$. Because every jump is multiplied by
 * \f$\tau(t)\f$, the step size shrinks as the temperature cools: at high
 * \f$T_{q_v}\f$ the algorithm makes large exploratory moves on the order of the
 * search box, and as \f$T_{q_v}\to 0\f$ the proposals collapse toward local
 * refinement. The proposal is \f$x_{\mathrm{new}} = x + \Delta x\f$, after which
 * the genome's constrained fold/clamp is applied (unbounded coordinates are
 * left unclamped).
 *
 * \par Generalized acceptance
 * With \f$\Delta E = E(x_{\mathrm{new}}) - E(x)\f$ a downhill move
 * (\f$\Delta E \le 0\f$) is always accepted. An uphill move is accepted with the
 * generalized-Metropolis probability
 * \f[
 *   P_{q_a} \;=\;
 *     \Big[\,1-(1-q_a)\,\frac{\Delta E}{T_{q_a}(t)}\,\Big]^{\frac{1}{1-q_a}},
 * \f]
 * evaluated only where the bracket is positive (otherwise \f$P_{q_a}=0\f$) and
 * clamped to \f$[0,1]\f$. For \f$q_a<1\f$ this is a heavy-tailed acceptance rule
 * that, unlike the exponential Metropolis criterion, still occasionally accepts
 * markedly worse moves, aiding escape from local optima. As \f$q_a\to 1\f$ it
 * recovers the classical \f$\exp(-\Delta E/T_{q_a})\f$.
 *
 * \par Reannealing
 * If a chain fails to improve its own best energy for a configurable number of
 * steps (\c reannealing_steps, 0 = disabled), that chain's cooling clock is
 * reset toward \f$T_{q_v}(1)\f$ (its step index \f$t\f$ is sent back to 1),
 * re-enabling large exploratory jumps -- a per-chain restart of the schedule.
 *
 * \par Population layout
 * Each chain occupies two consecutive population slots,
 * \f$[\,x_{\mathrm{cur}} \mid x_{\mathrm{prop}}\,]\f$, so the population holds
 * \f$2P\f$ individuals. In every iteration a proposal is written into each
 * chain's proposal slot, the population is submitted to the one process consumer
 * (which evaluates the proposals; a current point is unchanged and keeps its result), and the
 * generalized acceptance rule then (conditionally)
 * copies the proposal into the current slot.
 *
 * \par Reuse of Geneva facilities
 * Candidate parameters are read and written through the standard flat genome FP
 * channels (internalFPValues, assignFPValueVectorInternal) with
 * activityMode::ACTIVEONLY, and the population is submitted to the one
 * process consumer via workOnPopulation(), mirroring the other from-scratch
 * flat-genome optimizers (e.g. GSepCmaEvolutionStrategy, GStandardPSO2011,
 * GAntColonyOptimization). Ranking uses the min-only transformed fitness helper
 * (Gem::Geneva::minOnly_transformed_fitness) together with isStrictlyBetter()/settings().max_mode
 * so that maximisation problems are handled transparently. All randomness is drawn
 * from the algorithm's inherited generator (gr_) and inherited
 * uniform_real_distribution_, exactly as the sibling strategies draw theirs.
 *
 * The algorithm is floating-point only and needs no adaption configuration; it
 * mutates by sampling, not by per-parameter adaptors.
 *
 * @par References
 * - C. Tsallis and D. A. Stariolo, "Generalized simulated annealing",
 *   Physica A, 233(1-2):395-406, 1996.
 * - Y. Xiang, D. Y. Sun, W. Fan and X. G. Gong, "Generalized simulated annealing
 *   algorithm and its application to the Thomson model", Physics Letters A,
 *   233(3):216-220, 1997.
 */
class GGeneralizedSimulatedAnnealing // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GGeneralizedSimulatedAnnealing";
    static constexpr std::string_view oa_algorithm_name = "Generalized Simulated Annealing";
    static constexpr std::string_view oa_mnemonic = "gsa";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class'es local data members (drives serialize/load/compare).
     * The configuration and the per-chain run state (cooling clocks, best energies, stall counters)
     * are persisted, so a run resumed from a checkpoint goes on with them; the chains' points are the
     * population.
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("settings_", self.settings_),
            Gem::Common::make_member("chain_step_", self.chain_step_),
            Gem::Common::make_member("chain_best_energy_", self.chain_best_energy_),
            Gem::Common::make_member("chain_stall_", self.chain_stall_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GGeneralizedSimulatedAnnealing() = default;
    /** @brief A standard copy constructor */
    GGeneralizedSimulatedAnnealing(const GGeneralizedSimulatedAnnealing &) = default;
    /** @brief The destructor */
    ~GGeneralizedSimulatedAnnealing() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GGeneralizedSimulatedAnnealingSettings;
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
     * @brief Checks settings (settings_type::check()) and takes them over
     * @param settings The settings
     */
    void setSettings(const settings_type &settings) {
        settings.check();
        settings_ = settings;
    }

    /**
     * @brief Changes this algorithm for the standard tests: the base's change and its visiting parameter q_v.
     * @return Whether the algorithm was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    /** @brief Adds local configuration options to a GParserBuilder object */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when optimize() was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /** @brief Builds the run state of a new run: the chains and their cooling clocks */
    void initRunState_() override;
    /** @brief Does any necessary finalization work */
    void finalize() override;

    /** @brief Proposes a new point for every chain into its proposal slot */
    virtual void proposeMoves();
    /** @brief Applies the generalized acceptance rule, cools and reanneals each chain */
    virtual void applyAcceptance();

    /***************************************************************************/

private:
    /***************************************************************************/
    // Overloaded or virtual base functions. name_(), clone_(), getAlgorithmName_(),
    // getAlgorithmMnemonic_() are generated by the GOptimizationAlgorithmT scaffold.

    /** @brief The actual business logic performed during each iteration */
    std::tuple<double, double> cycleLogic_() override;
    /** @brief Triggers fitness calculation of the relevant individuals via the one process consumer */
    void evaluatePopulation_() override;

    /** @brief Retrieve a GPersonalityTraits object belonging to this algorithm */
    std::shared_ptr<GPersonalityTraits> getPersonalityTraits_() const override;

    /**
     * @brief The evaluations of the next iteration: in the first one both slots of every chain
     * (an upper bound: a current point handed over evaluated is not evaluated again), afterwards
     * the proposal of every chain (exact; a current point is unchanged)
     * @return The population size in the first iteration, the number of chains afterwards
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override {
        return static_cast<std::uint64_t>(
            this->afterFirstIteration() ? settings_.n_chains : this->size()
        );
    }

    /** @brief Resizes the population to the desired level and does some error checks */
    void adjustPopulation_() override;
    /** @brief The nominal size of the population: two slots per chain @return It */
    [[nodiscard]] std::size_t defaultPopulationSize_() const override;

    /***************************************************************************/
    // Algorithm-internal helpers

    /** @brief Maps a raw step counter to the cooling-timescale-stretched effective time */
    double effectiveTime(std::uint32_t t) const;

    /** @brief Computes the Tsallis power-law visiting temperature at step t */
    double visitingTemperature(std::uint32_t t) const;
    /** @brief Draws a single Tsallis-style heavy-tailed jump vector for a given visiting temperature */
    std::vector<double> drawVisitingJump(double tqv);
    /** @brief Generalized acceptance probability for an uphill move */
    double acceptanceProbability(double delta_e, double tqa) const;

    /** @brief Convenience: population index of the current point of chain c */
    static std::size_t currentPos(std::size_t c);
    /** @brief Convenience: population index of the proposal point of chain c */
    static std::size_t proposalPos(std::size_t c);

    /***************************************************************************/
    // User-facing strategy parameters (configured by the user / factory)

    /***************************************************************************/
    // The per-chain run state: built by initRunState_() for a new run, held by a resumed run's checkpoint

    /// transient: the number of active floating point parameters, derived from the genome in init()
    std::size_t n_fp_parms_ = 0;

    /// transient: the visiting temperature actually used (== settings_.t0 or derived), derived in init()
    double t0_effective_ = 0.;

    /// Per chain: the cooling-clock step index t (reset on reanneal)
    std::vector<std::uint32_t> chain_step_;
    /// Per chain: the best energy seen so far
    std::vector<double> chain_best_energy_;
    /// Per chain: the steps since the last improvement
    std::vector<std::uint32_t> chain_stall_;

    /** @brief Checks the settings (settings_type::check()) */
    void checkSettings_() const override {
        settings_.check();
    }

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
