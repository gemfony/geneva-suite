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

#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"

#include "hap/GRandomDistributionsT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <ranges>
#include <tuple>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPopulationTools.hpp"

GEM_REGISTER_ARCHIVABLE(
    Gem::Geneva::OptimizationAlgorithms::GGeneralizedSimulatedAnnealing
) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Geneva::ActivityMode;

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's, no chains, a q_v outside [1,3[, a negative start
 * temperature, a cooling timescale below 1, an unknown cooling schedule and an alpha outside ]0,1[. q_v = 1 and q_a = 1 are the limits of classical
 * simulated annealing.
 */
void GGeneralizedSimulatedAnnealingSettings::check() const {
    using Gem::Common::checkThat;
    GOptimizationAlgorithmSettings::check();
    checkThat(n_chains > 0, "n_chains is ", n_chains, "; it must be at least 1");
    // The Tsallis visiting form is defined for 1 < q_v < 3; q_v = 1 is its Gaussian limit
    checkThat(qv >= 1. && qv < 3., "qv is ", qv, "; it must lie in [1, 3[");
    checkThat(t0 >= 0., "t0 is ", t0, "; it must be >= 0 (0 derives it from the parameter ranges)");
    checkThat(
        cooling_timescale >= 1.,
        "cooling_timescale is ",
        cooling_timescale,
        "; it must be >= 1 (1: the strict Tsallis schedule)"
    );
    checkThat(
        std::ranges::contains(Gem::Common::Detail::enum_values_v<CoolingSchedule>, cooling),
        "cooling is ",
        Gem::Common::enumName(cooling),
        "; it is one of ",
        Gem::Common::enumNameList<CoolingSchedule>()
    );
    checkThat(alpha > 0. && alpha < 1., "alpha is ", alpha, "; it must lie in ]0, 1[");
    submission.checkWaitsForAll("generalized simulated annealing");
}

/******************************************************************************/
/**
 * The default constructor: the stall limit of this algorithm is DEFAULT_GSA_MAX_STALL_IT (the default
 * of its configuration file as well).
 */
GGeneralizedSimulatedAnnealing::GGeneralizedSimulatedAnnealing() {
    settings_.max_stall_iterations = DEFAULT_GSA_MAX_STALL_IT;
}

/******************************************************************************/
/**
 * The nominal size of the population: two slots per chain.
 *
 * @return The nominal size of the population
 */
std::size_t GGeneralizedSimulatedAnnealing::configuredPopulationSize_() const {
    return settings_.n_chains * GSA_SLOTS_PER_CHAIN;
}

/******************************************************************************/
/** Population index of the current point of chain c. */
std::size_t GGeneralizedSimulatedAnnealing::currentPos(std::size_t c) {
    return (c * GSA_SLOTS_PER_CHAIN) + GSA_CURRENT;
}

/******************************************************************************/
/** Population index of the proposal point of chain c. */
std::size_t GGeneralizedSimulatedAnnealing::proposalPos(std::size_t c) {
    return (c * GSA_SLOTS_PER_CHAIN) + GSA_PROPOSAL;
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GGeneralizedSimulatedAnnealing::resetToOptimizationStart_() {
    n_fp_parms_ = 0;
    t0_effective_ = 0.;
    chain_step_.clear();
    chain_best_energy_.clear();
    chain_stall_.clear();

    GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing>::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * Sizes the population to 2 * settings_.n_chains (each chain occupies two consecutive slots:
 * [current | proposal]) and does error checks. Runs at setup, BEFORE setIndividualPersonalities() and
 * init(), so every slot (including the freshly cloned ones) receives a personality.
 *
 * The current slots of the first chains take the individuals the run was given; the other chains' current
 * slots are randomized within the parameter ranges (in initRunState_()). Each proposal slot starts as a
 * clone of its chain's current slot.
 */
void GGeneralizedSimulatedAnnealing::adjustPopulation_() {
    this->leaveOutRepeatedGiven_(1);
    this->resizePopulation_(settings_.n_chains * GSA_SLOTS_PER_CHAIN, SlotFill::CLONE);
}

/******************************************************************************/
/**
 * Does some preparatory work before every start of a run: determines the floating-point parameter count,
 * derives the effective initial visiting temperature and checks the per-chain clocks -- built by
 * initRunState_() or held by the checkpoint of a resumed run -- against the number of chains.
 */
void GGeneralizedSimulatedAnnealing::init() {
    GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing>::init();

    // The chains move in the normalized internal coordinate, so no per-parameter bounds are needed; only
    // the count of active floating point parameters matters (the proposal jump is dimensionless).
    n_fp_parms_ = this->requireFloatingPointGenome_("Generalized Simulated Annealing");

    // Derive the effective initial visiting temperature. If the user supplied a positive settings_.t0, use it
    // directly; otherwise the initial visiting *jump* scale is one normalized parameter range.
    //
    // The jump scale is the visiting temperature: tau(t) = T_qv(t) (see drawVisitingJump()), so the
    // initial scale is tau(1) = T_qv(1) and then shrinks *polynomially* with the power-law cooling toward
    // local moves. Parameters live in the normalized internal coordinate (interval width 1), so the derived
    // T_qv(1) is simply 1 (the full box width, a dimensionless fraction of the range) -- no per-parameter
    // span averaging. Tying the scale to T_qv(t) (rather than to the strictly faithful
    // Tsallis exponent T^{1/(3-qv)}, which collapses far too fast) is what keeps the step schedule
    // practical over a finite iteration budget -- broad early exploration, fine late refinement.
    t0_effective_ = (settings_.t0 > 0.) ? settings_.t0 : 1.;

    Gem::Common::checkThat(
        chain_step_.size() == settings_.n_chains &&
            chain_best_energy_.size() == settings_.n_chains &&
            chain_stall_.size() == settings_.n_chains,
        "The chain state does not fit the population: expected ",
        settings_.n_chains,
        " chains, found ",
        chain_step_.size()
    );
}

/******************************************************************************/
/**
 * Builds the run state of a new run: seeds the chains (the current slots of the first chains take the
 * individuals the run was given; the other chains' current slots are randomized uniformly inside
 * the box; each proposal slot is initialized from its current slot) and initializes the per-chain
 * cooling clocks.
 */
void GGeneralizedSimulatedAnnealing::initRunState_() {
    GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing>::initRunState_();

    // Seed the chains. The individuals given, which stand first, become the current points of the first
    // chains, unchanged (from the last one on, so that none is moved twice); the other chains'
    // current slots are randomized uniformly inside the box. Each proposal slot is initialized from its
    // chain's current slot.
    std::size_t const n_kept = std::min(this->nGiven_(), settings_.n_chains);
    for(std::size_t c = n_kept; c-- > 0;) {
        std::swap(population().at(c), population().at(currentPos(c)));
    }
    for(std::size_t c = n_kept; c < settings_.n_chains; ++c) {
        population().at(currentPos(c))->randomInit(ActivityMode::ADAPTED);
    }
    for(std::size_t c = 0; c < settings_.n_chains; ++c) {
        population().at(proposalPos(c))->load((*population().at(currentPos(c))));
    }

    // Initialize the per-chain cooling clocks and stall trackers.
    chain_step_.assign(settings_.n_chains, 1u);
    chain_best_energy_.assign(settings_.n_chains, std::numeric_limits<double>::max());
    chain_stall_.assign(settings_.n_chains, 0u);
}

/******************************************************************************/
/**
 * The Tsallis power-law visiting temperature at step t (t = 1, 2, ...):
 *
 *   T_qv(t) = T_qv(1) * (2^{qv-1} - 1) / ((1 + t_eff)^{qv-1} - 1),
 *
 * where t_eff = 1 + (t - 1) / settings_.cooling_timescale stretches the schedule. With the faithful default
 * timescale of 1, t_eff == t and the strict Tsallis schedule is recovered. At qv = 1 it is the limit of
 * this quotient, the logarithmic schedule of classical simulated annealing,
 *
 *   T_qv(t) = T_qv(1) * ln 2 / ln(1 + t_eff).
 *
 * The GEOMETRIC schedule replaces the power law by T_qv(t) = T_qv(1) * alpha^(t_eff - 1); a chain's
 * reannealing restarts it, as its clock goes back to 1.
 */
double GGeneralizedSimulatedAnnealing::effectiveTime(std::uint32_t t) const {
    return 1. + ((static_cast<double>(t) - 1.) / settings_.cooling_timescale);
}

/******************************************************************************/
double GGeneralizedSimulatedAnnealing::visitingTemperature(std::uint32_t t) const {
    const double t_eff = this->effectiveTime(t);
    if(settings_.cooling == CoolingSchedule::GEOMETRIC) {
        return t0_effective_ * std::pow(settings_.alpha, t_eff - 1.);
    }
    const double log_one_plus_t = std::log1p(t_eff);
    if(settings_.qv == 1.) {
        return t0_effective_ * (std::numbers::ln2 / log_one_plus_t);
    }
    // The effective time is at least 1 and the exponent positive, so the denominator is at least
    // the numerator, 2^(qv-1) - 1 > 0; expm1 keeps both precise for a qv close to 1
    const double exponent = settings_.qv - 1.;
    const double numerator = std::expm1(exponent * std::numbers::ln2);
    const double denominator = std::expm1(exponent * log_one_plus_t);
    return t0_effective_ * (numerator / denominator);
}

/******************************************************************************/
/**
 * Draws a single Tsallis-style heavy-tailed visiting jump of dimension n_fp_parms_ for a given visiting
 * temperature tqv. The construction is documented in the class header. The jump scale is the
 * temperature itself (decaying polynomially, as T_qv does) so it does not collapse within a finite
 * iteration budget:
 *
 *   tau   = tqv                 (in normalized parameter ranges)
 *   dx_k  = tau * g_k / |z|^{(qv-1)/2},  g_k ~ N(0,1),  z ~ N(0,1), |z| >= eps
 *
 * The initial jump scale tau(1) is thus T_qv(1): one normalized parameter range when it is derived, t0
 * ranges when t0 is given; tau(t) decays exactly with the visiting temperature. The unit-Gaussian vector g
 * supplies a well-behaved core; the shared random scalar divisor |z|^{-(qv-1)/2} injects the heavy tail
 * (heavier as qv -> 3, absent at qv = 1, where the jump is Gaussian). The whole jump scales with tau,
 * so it shrinks as the temperature cools. Reuses the algorithm's inherited RNG (gr_) and hap's normal distribution, exactly as
 * the sibling strategies draw their randomness.
 */
std::vector<double> GGeneralizedSimulatedAnnealing::drawVisitingJump(double tqv) {
    Gem::Hap::GNormalDistributionT<double> gauss(0., 1.);

    // The scale is the visiting temperature: tau(1) == T_qv(1), and tau decays polynomially with the
    // power-law cooling.
    const double tau = tqv;

    // A single heavy-tail scalar shared across all coordinates of this jump.
    constexpr double EPS = 1.e-12;
    double z = std::fabs(gauss(gr_));
    z = std::max(z, EPS);
    const double tail = std::pow(z, (settings_.qv - 1.) / 2.); // |z|^{(qv-1)/2}

    std::vector<double> dx(n_fp_parms_);
    for(std::size_t k = 0; k < n_fp_parms_; ++k) {
        const double g = gauss(gr_);
        dx[k] = tau * g / tail;
    }
    return dx;
}

/******************************************************************************/
/**
 * The generalized (Tsallis) acceptance probability for an uphill move with energy difference delta_e
 * (> 0) and acceptance temperature tqa:
 *
 *   P_qa = [ 1 - (1 - qa) * delta_e / tqa ]^{1/(1-qa)}  if the bracket > 0,
 *        = 0                                            otherwise.
 *
 * The temperature is positive. For qa < 1 the bracket lies below 1 and its power with the positive
 * exponent in [0, 1); for qa > 1 the bracket exceeds 1 and the exponent is negative. Either way the
 * probability lies in [0, 1]. At qa = 1 it is the limit of this power, the Metropolis criterion
 * exp(-delta_e / tqa).
 */
// clang-format off
//! [gsa-acceptance]
double GGeneralizedSimulatedAnnealing::acceptanceProbability(
    double delta_e,
    double tqa
) const {
    if(settings_.qa == 1.) {
        return std::exp(-delta_e / tqa);
    }

    const double one_minus_qa = 1. - settings_.qa;
    const double bracket = 1. - (one_minus_qa * (delta_e / tqa));

    if(bracket <= 0.) {
        return 0.;
    }

    return std::pow(bracket, 1. / one_minus_qa);
}
//! [gsa-acceptance]
// clang-format on

/******************************************************************************/
/**
 * Proposes a new point for every chain by drawing a heavy-tailed Tsallis jump (scaled by the chain's
 * current visiting temperature) and adding it to the chain's current point. The jump is taken in the
 * normalized internal coordinate; the result is written into the proposal slot via the internal FP
 * channel, which folds a bounded parameter's overshooting jump back into the canonical [-0.5, 0.5).
 */
void GGeneralizedSimulatedAnnealing::proposeMoves() {
    for(std::size_t c = 0; c < settings_.n_chains; ++c) {
        const double tqv = this->visitingTemperature(chain_step_[c]);

        auto const x = population().at(currentPos(c))->internalFpValues(ActivityMode::ADAPTED);

        const std::vector<double> dx = this->drawVisitingJump(tqv);

        std::vector<double> x_new(n_fp_parms_);
        for(std::size_t k = 0; k < n_fp_parms_; ++k) {
            x_new[k] = x[k] + dx[k];
        }

        population().at(proposalPos(c))->setInternalFpValues(x_new, ActivityMode::ADAPTED);
    }
}

/******************************************************************************/
/**
 * Applies the generalized acceptance rule to the proposals evaluated in the previous iteration. For each
 * chain: a downhill proposal is always accepted; an uphill proposal is accepted with probability
 * P_qa(delta_e, T_qa(t)). On acceptance the proposal is loaded into the current slot (carrying its
 * already known fitness with it). The chain's cooling clock then advances; a chain that has not improved
 * its own best energy for settings_.reannealing_threshold steps has its clock reset toward T_qv(1).
 */
void GGeneralizedSimulatedAnnealing::applyAcceptance() {
    for(std::size_t c = 0; c < settings_.n_chains; ++c) {
        const double e_cur = minOnlyTransformedFitness((*population().at(currentPos(c))));
        const double e_new = minOnlyTransformedFitness((*population().at(proposalPos(c))));

        // Downhill or equal is tested before the difference is formed: for two equal
        // infinities it would be NaN
        bool accepted = false;
        if(e_new <= e_cur) {
            accepted = true;
        }
        else {
            const double delta_e = e_new - e_cur;
            const std::uint32_t t = chain_step_[c];
            const double tqv = this->visitingTemperature(t);
            const double tqa =
                tqv / this->effectiveTime(t); // coupled acceptance temperature (stretched time)
            const double p_pass = this->acceptanceProbability(delta_e, tqa);

            const double challenge = uniform_real_distribution_(
                gr_,
                std::uniform_real_distribution<double>::param_type(0., 1.)
            );
            if(challenge < p_pass) {
                accepted = true;
            }
        }

        if(accepted) {
            // Loading also transfers the proposal's already known fitness.
            population().at(currentPos(c))->load((*population().at(proposalPos(c))));
        }

        // Track per-chain improvement for reannealing.
        const double e_after = minOnlyTransformedFitness((*population().at(currentPos(c))));
        if(e_after < chain_best_energy_[c]) {
            chain_best_energy_[c] = e_after;
            chain_stall_[c] = 0;
        }
        else {
            ++chain_stall_[c];
        }

        // Advance the cooling clock for this chain.
        ++chain_step_[c];

        // Reannealing: restart the cooling clock if the chain has stalled.
        if(settings_.reannealing_threshold > 0 &&
           chain_stall_[c] >= settings_.reannealing_threshold) {
            chain_step_[c] = 1;
            chain_stall_[c] = 0;
        }
    }
}

/******************************************************************************/
/**
 * The evaluations the next iteration requests: the proposal of every chain. The first iteration evaluates
 * the current points as well, of which one that arrived evaluated keeps its result.
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GGeneralizedSimulatedAnnealing::nextIterationEvaluations_() const {
    auto const current_points =
        std::views::iota(0UZ, settings_.n_chains) | std::views::transform([this](std::size_t c) {
            return population().at(currentPos(c)).get();
        });
    return settings_.n_chains + (this->afterFirstIteration() ? 0 : countDue(current_points));
}

/******************************************************************************/
/**
 * Submits the whole population to the one process consumer, which evaluates the individuals that changed,
 * and waits for processed items. Mirrors the
 * stock EA's submission path (workOnPopulation reconciles the contiguous range in place).
 */
void GGeneralizedSimulatedAnnealing::evaluatePopulation_() {
    // Only the proposals changed, so only they are evaluated; a current point keeps its result. A
    // failed proposal comes back as its chain's current point (repairSlots_()); when every proposal
    // fails, the algorithm ends early.
    this->workOnPopulation(0, this->size());
}

/******************************************************************************/
/**
 * Repairs the slots without a result from their own chain (see the header).
 *
 * @param items The whole population, as evaluatePopulation_() submits it
 * @param outcome The outcome of the submission so far
 * @param more_rounds Whether an individual marked due will be evaluated
 */
void GGeneralizedSimulatedAnnealing::repairSlots_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    bool more_rounds
) {
    std::size_t n_drawn = 0;
    for(std::size_t c = 0; c < settings_.n_chains; ++c) {
        auto &current = items[currentPos(c)];
        if(outcome.slots[currentPos(c)].unresolved()) {
            n_drawn += more_rounds && current->randomInit(ActivityMode::ADAPTED) ? 1 : 0;
        }
        else if(outcome.slots[proposalPos(c)].unresolved()) {
            fillSlot_(items[proposalPos(c)], *current);
        }
    }
    if(n_drawn > 0) {
        GEM_LOGGER << "The start points of " << n_drawn << " of " << settings_.n_chains
                   << " chains of the algorithm " << this->algorithmMnemonic()
                   << " have no result; they are drawn anew" << '\n'
                   << GEM_WARNING;
    }
    if(not more_rounds) {
        GOptimizationAlgorithmBase::repairSlots_(items, outcome, more_rounds);
    }
}

/******************************************************************************/
/**
 * The actual business logic to be performed during each iteration.
 *
 * Ordering:
 *   1. After the first iteration, apply the generalized acceptance rule to the proposals evaluated in
 *      the previous iteration (cooling + reannealing).
 *   2. Propose a new point for every chain (into its proposal slot).
 *   3. Evaluate the proposals (a current point is unchanged and keeps its result).
 *
 * The global best is retained across iterations by the base class's global priority queue, which is fed
 * the whole population every iteration; cycleLogic_ therefore reports the best (raw, transformed)
 * fitness among all the individuals of this iteration.
 *
 * @return The best (current or proposal) energy found in this iteration
 */
// clang-format off
//! [gsa-cycle-logic]
Fitness GGeneralizedSimulatedAnnealing::cycleLogic_() {
    if(this->afterFirstIteration()) {
        this->applyAcceptance();
    }

    this->proposeMoves();

    evaluatePopulation_();

    // Report the best (raw, transformed) fitness among all individuals of this iteration
    return bestFitness(population());
}
//! [gsa-cycle-logic]
// clang-format on

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change and its visiting parameter q_v.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GGeneralizedSimulatedAnnealing::modifyForTest() {
    GOptimizationAlgorithmBase::modifyForTest();
    settings_.qv = settings_.qv + 0.01;
    return true;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
