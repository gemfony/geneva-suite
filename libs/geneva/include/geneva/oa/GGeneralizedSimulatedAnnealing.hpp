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
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <utility>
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

/** @brief Number of population slots used per chain (current + proposal) */
inline constexpr std::size_t GSA_SLOTS_PER_CHAIN = 2;
/** @brief Slot offset of the current ("incumbent") point within a chain block */
inline constexpr std::size_t GSA_CURRENT = 0;
/** @brief Slot offset of the proposal point within a chain block */
inline constexpr std::size_t GSA_PROPOSAL = 1;
/**
 * @brief The default of max_iterations without improvement of generalized simulated annealing: its
 * slowly cooling chains take longer for an improvement than the stall limit of the other algorithms
 */
inline constexpr std::uint32_t DEFAULT_GSA_MAX_STALL_IT = 50;

/**
 * @brief How generalized simulated annealing lowers its visiting temperature (the setting cooling)
 */
enum class CoolingSchedule : std::uint8_t {
    TSALLIS = 0,  ///< The power law of the Tsallis schedule (logarithmic at q_v = 1; the default)
    GEOMETRIC = 1 ///< The temperature falls by the factor alpha per step of the clock
};

/** @brief The names of the cooling schedules, as a configuration file holds them */
constexpr auto gem_enum_names(CoolingSchedule) {
    return std::to_array<std::pair<CoolingSchedule, std::string_view>>(
        {{CoolingSchedule::TSALLIS, "TSALLIS"}, {CoolingSchedule::GEOMETRIC, "GEOMETRIC"}}
    );
}

/******************************************************************************/
/**
 * @brief The settings of generalized simulated annealing: the base's, the chains and the Tsallis
 * parameters of visiting, acceptance and cooling.
 */
struct GGeneralizedSimulatedAnnealingSettings : GOptimizationAlgorithmSettings {
    std::size_t n_chains = 4; ///< The number of independent Markov chains (> 0)
    /// The visiting (distribution) parameter q_v, in [1,3[ (1: Gaussian; 2.62: GenSA's default)
    double qv = 2.62;
    /// The acceptance parameter q_a (1: Metropolis acceptance; -5: GenSA's default)
    double qa = -5.0;
    double t0 = 0.; ///< The initial visiting temperature (0: derived from the ranges)
    /// The steps of a chain without improvement after which its cooling clock restarts (0: never)
    std::uint32_t reannealing_threshold = 0;
    /// Divides the step counter of the schedule (1: strict Tsallis; larger cools slower; >= 1)
    double cooling_timescale = 3.;
    /// How the visiting temperature falls
    CoolingSchedule cooling = CoolingSchedule::TSALLIS;
    double alpha = 0.95; ///< The factor per step of the GEOMETRIC schedule, in ]0,1[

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
        using S = GGeneralizedSimulatedAnnealingSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GOptimizationAlgorithmSettings::keys(),
                "max_stall_iterations",
                "Where cooling_timescale is raised, take about 20 times its value: the slower\n"
                "the chains cool, the longer they take for an improvement"
            ),
            std::make_tuple(
                setting("n_chains", &S::n_chains, "The number of independent Markov chains"),
                setting(
                    "qv",
                    &S::qv,
                    "The Tsallis visiting (distribution) parameter q_v, in [1,3[\n"
                    "(1: Gaussian jumps, as in classical simulated annealing)"
                ),
                setting(
                    "qa",
                    &S::qa,
                    "The generalized acceptance parameter q_a\n"
                    "(1: Metropolis acceptance, as in classical simulated annealing)"
                ),
                setting(
                    "t0",
                    &S::t0,
                    "The initial visiting temperature T_qv(1)\n"
                    "(0 => derive from the parameter ranges)"
                ),
                setting(
                    "reannealing_threshold",
                    &S::reannealing_threshold,
                    "0: never. The number of steps of a chain without improvement after which\n"
                    "its cooling clock starts again"
                )
                    .formerly("reannealing_steps"),
                setting(
                    "cooling_timescale",
                    &S::cooling_timescale,
                    "Cooling timescale stretching the schedule (1 = strict Tsallis; larger = "
                    "slower "
                    "cooling, better for long high-dimensional runs)"
                ),
                setting(
                    "cooling",
                    &S::cooling,
                    "How the visiting temperature falls. Options\n"
                    "TSALLIS: the power law of the Tsallis schedule (logarithmic at qv = 1)\n"
                    "GEOMETRIC: by the factor alpha per step, as in classical simulated\n"
                    "   annealing"
                ),
                setting(
                    "alpha",
                    &S::alpha,
                    "The factor by which the GEOMETRIC schedule lowers the visiting\n"
                    "temperature per step, in ]0,1["
                ),
                Gem::Common::settingBlock("submission", &S::submission)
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
 * At its defaults GSA differs from classical simulated annealing in three ways:
 * a heavy-tailed (Tsallis) **visiting** distribution, a **generalized** acceptance
 * probability, and a **power-law** cooling schedule.
 *
 * \par The classical limit
 * \f$q_v = 1\f$ and \f$q_a = 1\f$ are allowed and give classical simulated annealing
 * with its own chains (Tsallis & Stariolo 1996): Gaussian visiting jumps, the Metropolis
 * acceptance \f$\exp(-\Delta E/T_{q_a})\f$ and the logarithmic schedule
 * \f$T_{q_v}(t) = T_{q_v}(1)\,\ln 2/\ln(1+t)\f$, the limit of the power law below. Each
 * formula is evaluated at its limit there, not as a quotient of two vanishing terms.
 * The logarithmic schedule lowers the jump scale by about one decade over thousands of steps,
 * too slowly for a practical budget; the classical algorithm therefore cools geometrically
 * (below).
 *
 * \par Geometric cooling
 * With the setting \c cooling at \c GEOMETRIC the visiting temperature falls by the factor
 * \f$\alpha\f$ (the setting \c alpha) per step of the stretched clock,
 * \f$T_{q_v}(t) = T_{q_v}(1)\,\alpha^{\,t_{\mathrm{eff}}-1}\f$, in place of the power law; the
 * acceptance temperature stays coupled to it as below, and reannealing restarts it at
 * \f$T_{q_v}(1)\f$ by sending the chain's clock back to 1.
 * Classical simulated annealing is \f$q_v = q_a = 1\f$ with \c GEOMETRIC cooling and
 * \c max_stall_iterations at 0, so that the iteration limit ends the run (the stall limit would
 * end it while the temperature is still high).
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
 * jumps remain possible for many more steps; at \f$q_v = 1\f$ it is the
 * logarithmic limit above. The acceptance temperature is
 * coupled to it (Xiang, Sun & Gong 2000; Tsallis & Stariolo set \f$T_{q_a} = T_{q_v}\f$) by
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
 * \f$\kappa=1\f$ recovers the exact Tsallis schedule (\f$t_{\mathrm{eff}}=t\f$); larger
 * values cool proportionally more slowly so the jumps stay useful across a long, time-bounded,
 * high-dimensional search. The default is \f$\kappa=3\f$, with four chains and a stall limit of
 * DEFAULT_GSA_MAX_STALL_IT iterations: a single chain that has not come close to the optimum in its
 * first iterations freezes, and a slower schedule needs more iterations for an improvement than the
 * stall limit of the other algorithms.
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
 * \par The sampler implemented here
 * Rather than the exact (fiddly) inverse transform, this class draws a jump from
 * a Gaussian-core / heavy-tail mixture that reproduces the qualitative
 * behaviour of \f$g_{q_v}\f$ and -- crucially for a practical iteration budget --
 * makes the jump scale track the temperature \em polynomially. The strictly
 * faithful Tsallis exponent \f$1/(3-q_v)\f$ collapses the step size far too
 * quickly to be useful within a finite run, so the scale is instead the
 * visiting temperature itself (which decays polynomially), measured in
 * normalized parameter ranges:
 * \f[
 *   \tau(t) \;=\; T_{q_v}(t) .
 * \f]
 * The derived initial visiting temperature is \f$T_{q_v}(1)=1\f$ (one normalized
 * parameter range), so that the \em initial jump scale is \f$\tau(1)=1\f$ -- the
 * full normalized range; an explicit \c t0 sets the initial jump scale to \c t0
 * ranges. \f$\tau(t)\f$ then decays exactly with the visiting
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
 * heavier as \f$q_v\to 3\f$ and absent at \f$q_v = 1\f$ (\f$\Delta x = \tau\,g\f$, a
 * pure Gaussian). Because every jump is multiplied by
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
 * clamped to \f$[0,1]\f$. For \f$q_a<1\f$ the rule has a cutoff: an uphill move
 * with \f$\Delta E \ge T_{q_a}/(1-q_a)\f$ is never accepted (at the default
 * \f$q_a=-5\f$, one sixth of the acceptance temperature), so it is stricter than
 * the exponential Metropolis criterion for large steps uphill. Its limit for
 * \f$q_a\to 1\f$ is the Metropolis criterion \f$\exp(-\Delta E/T_{q_a})\f$, which
 * \f$q_a = 1\f$ uses.
 *
 * \par Reannealing
 * If a chain fails to improve its own best energy for a configurable number of
 * steps (\c reannealing_threshold, 0 = disabled), that chain's cooling clock is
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
 * copies the proposal into the current slot. A proposal whose evaluation fails is replaced by the
 * chain's own current point (repairSlots_()), so a failure never moves a chain.
 *
 * \par Reuse of Geneva facilities
 * Candidate parameters are read and written through the standard flat genome FP
 * channels (internalFpValues, setInternalFpValues) with
 * ActivityMode::ADAPTED, and the population is submitted to the one
 * process consumer via workOnPopulation(), mirroring the other from-scratch
 * flat-genome optimizers (e.g. GSepCmaEvolutionStrategy, GStandardPSO2011,
 * GAntColonyOptimization). Ranking uses the min-only transformed fitness helper
 * (Gem::Geneva::minOnlyTransformedFitness) together with isStrictlyBetter()/settings().max_mode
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
 * - Y. Xiang, D. Y. Sun and X. G. Gong, "Generalized simulated annealing studies on
 *   structures and properties of Ni_n (n = 2-55) clusters", J. Phys. Chem. A,
 *   104(12):2746-2751, 2000 (the acceptance temperature \f$T_{q_a} = T_{q_v}/t\f$).
 * - Y. Xiang, S. Gubian, B. Suomela and J. Hoeng, "Generalized Simulated Annealing for
 *   Global Optimization: The GenSA Package", The R Journal, 5(1):13-28, 2013 (the defaults
 *   \f$q_v = 2.62\f$, \f$q_a = -5\f$).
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
    // The test-access point: the unit tests pin the schedule, the jumps and the acceptance at given
    // temperatures (GGeneralizedSimulatedAnnealingTests.cpp); no public function computes them alone.
    friend struct GGeneralizedSimulatedAnnealingTestAccess;

    /**
     * @brief Single declaration of this class's local data members (drives serialize/load/compare).
     * The configuration and the per-chain run state (cooling clocks, best energies, stall counters)
     * are persisted, so a run resumed from a checkpoint goes on with them; the chains' points are the
     * population.
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("chain_step_", self.chain_step_),
            Gem::Common::makeMember("chain_best_energy_", self.chain_best_energy_),
            Gem::Common::makeMember("chain_stall_", self.chain_stall_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor: the stall limit of this algorithm is DEFAULT_GSA_MAX_STALL_IT */
    GGeneralizedSimulatedAnnealing();
    GGeneralizedSimulatedAnnealing(const GGeneralizedSimulatedAnnealing &) = default;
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
     * @brief Changes this algorithm for the standard tests: the base's change and its visiting parameter q_v.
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
    /** @brief Builds the run state of a new run: the chains and their cooling clocks */
    void initRunState_() override;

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
    Fitness cycleLogic_() override;
    /** @brief Triggers fitness calculation of the relevant individuals via the one process consumer */
    void evaluatePopulation_() override;

    /**
     * @brief Repairs the slots without a result from their own chain: a failed proposal becomes a
     * copy of the chain's current point, so that the acceptance rule leaves the chain where it is and
     * its clock advances as after a rejection. A current point is evaluated in the first iteration
     * only; one that fails there is drawn anew, and a failed proposal of its chain waits for it.
     * What is left in the last call is the default's.
     */
    void repairSlots_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    ) override;

    /**
     * @brief The evaluations of the next iteration (exact)
     * @return The proposal of every chain, in the first iteration also the current points that are due
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /** @brief The evaluations of the first iteration of an attempt @param growth 1 @return All points */
    [[nodiscard]] std::optional<std::uint64_t>
    attemptEvaluations_([[maybe_unused]] double growth) const override {
        return settings_.n_chains * GSA_SLOTS_PER_CHAIN;
    }

    /** @brief Resizes the population to the desired level and does some error checks */
    void adjustPopulation_() override;
    /** @brief The nominal size of the population: two slots per chain @return It */
    [[nodiscard]] std::size_t configuredPopulationSize_() const override;
    /** @brief The start individuals a new run uses @return Their number and the key that sets it */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed_() const override {
        return {.n = settings_.n_chains, .setting = "n_chains"};
    }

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

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
