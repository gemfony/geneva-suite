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
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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

GEM_REGISTER_ARCHIVABLE(
    Gem::Geneva::OptimizationAlgorithms::GGeneralizedSimulatedAnnealing
) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Geneva::activityMode;

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's, no chains, a q_v outside ]1,3[, a q_a of 1, a negative
 * start temperature and a cooling timescale below 1.
 */
void GGeneralizedSimulatedAnnealingSettings::check() const {
    using Gem::Common::checkThat;
    GOptimizationAlgorithmSettings::check();
    checkThat(n_chains > 0, "Got invalid number of chains (0).");
    // The Tsallis visiting form is defined for 1 < q_v < 3
    checkThat(qv > 1. && qv < 3., "q_v must be in ]1,3[, got ", qv);
    // q_a == 1 is the classical exponential limit, intentionally excluded here
    checkThat(qa != 1., "q_a must not be exactly 1 (the classical exponential limit).");
    checkThat(t0 >= 0., "t0 must be >= 0 (0 means derive from parameter ranges), got ", t0);
    checkThat(
        cooling_timescale >= 1.,
        "The cooling timescale must be >= 1 (1: the strict Tsallis schedule), got ",
        cooling_timescale
    );
}

/******************************************************************************/
/**
 * Initialization with the number of chains (0 is replaced by the default number).
 */
GGeneralizedSimulatedAnnealing::GGeneralizedSimulatedAnnealing(std::size_t n_chains) {
    settings_.n_chains = (n_chains >= 1) ? n_chains : DEFAULTGSANCHAINS;
}

/******************************************************************************/
/**
 * The nominal size of the population: two slots per chain.
 *
 * @return The nominal size of the population
 */
std::size_t GGeneralizedSimulatedAnnealing::defaultPopulationSize_() const {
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
 * Adds local configuration options to a GParserBuilder object.
 */
void GGeneralizedSimulatedAnnealing::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing>::addConfigurationOptions_(gpb);
    Gem::Common::registerFileSettings(gpb, settings_);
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
 * Chain 0's current slot is seeded from the registered start individual; the remaining chains' current
 * slots are randomized within the parameter ranges (in initRunState_()). Each proposal slot starts as a
 * clone of its chain's current slot.
 */
void GGeneralizedSimulatedAnnealing::adjustPopulation_() {
    if(this->empty()) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "No individuals found in the population. You need to add at least" << '\n'
            << "one individual before the call to optimize()." << '\n'
        );
    }

    const std::size_t total_size = settings_.n_chains * GSA_SLOTS_PER_CHAIN;

    while(this->size() < total_size) {
        this->push_back(this->at(0)->clone());
    }
    if(this->size() > total_size) {
        this->resize(total_size);
    }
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
    n_fp_parms_ = this->at(0)->countFPParameters(activityMode::ACTIVEONLY);

    if(n_fp_parms_ == 0) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "The individual exposes no floating point parameters; Generalized Simulated" << '\n'
            << "Annealing requires a continuous (double / float) genome." << '\n'
        );
    }

    // Derive the effective initial visiting temperature. If the user supplied a positive settings_.t0, use it
    // directly; otherwise the initial visiting *jump* scale is one normalized parameter range.
    //
    // The jump scale tracks the visiting temperature linearly: tau(t) = L * T_qv(t) / T_qv(1) (see
    // drawVisitingJump()), so the initial scale is tau(1) = L and then shrinks *polynomially* with the
    // power-law cooling toward local moves. Parameters live in the normalized internal coordinate (interval
    // width 1), so L is simply 1 (the full box width, a dimensionless fraction of the range) -- no
    // per-parameter span averaging. Tying the scale to T_qv(t) (rather than to the strictly faithful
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
    markIndividualPositions();
}

/******************************************************************************/
/**
 * Builds the run state of a new run: seeds the chains (chain 0's current slot keeps the registered start
 * individual; the other chains' current slots are randomized uniformly inside the box; each proposal slot
 * is initialized from its current slot) and initializes the per-chain cooling clocks.
 */
void GGeneralizedSimulatedAnnealing::initRunState_() {
    GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing>::initRunState_();

    // Seed the chains. Chain 0's current slot keeps the registered start individual unchanged; the other
    // chains' current slots are randomized uniformly inside the box. Each proposal slot is initialized
    // from its chain's current slot.
    for(std::size_t c = 1; c < settings_.n_chains; ++c) {
        this->at(currentPos(c))->randomInit(activityMode::ACTIVEONLY);
    }
    for(std::size_t c = 0; c < settings_.n_chains; ++c) {
        this->at(proposalPos(c))->load((*this->at(currentPos(c))));
    }

    // Initialize the per-chain cooling clocks and stall trackers.
    chain_step_.assign(settings_.n_chains, 1u);
    chain_best_energy_.assign(settings_.n_chains, std::numeric_limits<double>::max());
    chain_stall_.assign(settings_.n_chains, 0u);
}

/******************************************************************************/
/**
 * Does any necessary finalization work.
 */
void GGeneralizedSimulatedAnnealing::finalize() {
    GOptimizationAlgorithmT<GGeneralizedSimulatedAnnealing>::finalize();
}

/******************************************************************************/
/**
 * Retrieve a GPersonalityTraits object belonging to this algorithm.
 */
std::shared_ptr<GPersonalityTraits> GGeneralizedSimulatedAnnealing::getPersonalityTraits_() const {
    return std::make_shared<personality_traits_type>();
}

/******************************************************************************/
/**
 * The Tsallis power-law visiting temperature at step t (t = 1, 2, ...):
 *
 *   T_qv(t) = T_qv(1) * (2^{qv-1} - 1) / ((1 + t_eff)^{qv-1} - 1),
 *
 * where t_eff = 1 + (t - 1) / settings_.cooling_timescale stretches the schedule. With the faithful default
 * timescale of 1, t_eff == t and the strict Tsallis schedule is recovered.
 */
double GGeneralizedSimulatedAnnealing::effectiveTime(std::uint32_t t) const {
    return 1. + ((static_cast<double>(t) - 1.) / settings_.cooling_timescale);
}

/******************************************************************************/
double GGeneralizedSimulatedAnnealing::visitingTemperature(std::uint32_t t) const {
    const double exponent = settings_.qv - 1.;
    const double numerator = std::pow(2., exponent) - 1.;
    const double denominator = std::pow(1. + this->effectiveTime(t), exponent) - 1.;

    if(denominator <= 0.) {
        // Only happens at t == 1 (denominator == numerator) which is fine; this guards against any
        // pathological rounding. Fall back to the initial value.
        return t0_effective_;
    }
    return t0_effective_ * (numerator / denominator);
}

/******************************************************************************/
/**
 * Draws a single Tsallis-style heavy-tailed visiting jump of dimension n_fp_parms_ for a given visiting
 * temperature tqv. The construction is documented in the class header. The jump scale tracks the
 * temperature *linearly* (polynomially, since T_qv itself decays polynomially) so it does not collapse
 * within a finite iteration budget:
 *
 *   tau   = L * tqv / T_qv(1)   (== tqv / t0_effective_ scaled by L; here L == t0_effective_, so tau = tqv)
 *   dx_k  = tau * g_k / |z|^{(qv-1)/2},  g_k ~ N(0,1),  z ~ N(0,1), |z| >= eps
 *
 * Because the derived initial visiting temperature is set to L (the mean parameter span), tau == tqv,
 * i.e. tau(1) == L and tau(t) decays exactly with the visiting temperature. The unit-Gaussian vector g
 * supplies a well-behaved core; the shared random scalar divisor |z|^{-(qv-1)/2} injects the heavy tail
 * (heavier as qv -> 3, vanishing as qv -> 1). The whole jump scales with tau, so it shrinks as the
 * temperature cools. Reuses the algorithm's inherited RNG (gr_) and std::normal_distribution, exactly as
 * the sibling strategies draw their randomness.
 */
std::vector<double> GGeneralizedSimulatedAnnealing::drawVisitingJump(double tqv) {
    std::normal_distribution<double> gauss(0., 1.);

    // The scale tracks the visiting temperature linearly. With t0_effective_ == L (the mean span), this
    // is simply tau = tqv: tau(1) == L and tau decays polynomially with the power-law cooling.
    const double tau = std::max(tqv, 0.);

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
 *        = 0                                            otherwise,
 *
 * clamped to [0,1].
 */
// clang-format off
//! [gsa-acceptance]
double GGeneralizedSimulatedAnnealing::acceptanceProbability(
    double delta_e,
    double tqa
) const {
    if(tqa <= 0.) {
        return 0.; // zero temperature => never accept an uphill move
    }

    const double one_minus_qa = 1. - settings_.qa;
    const double bracket = 1. - (one_minus_qa * (delta_e / tqa));

    if(bracket <= 0.) {
        return 0.;
    }

    double p = std::pow(bracket, 1. / one_minus_qa);

    // Clamp to [0,1] to guard against rounding.
    if(p < 0.) {
        p = 0.;
    }
    else if(p > 1.) {
        p = 1.;
    }
    return p;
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

        auto const x = this->at(currentPos(c))->internalFPValues(activityMode::ACTIVEONLY);

        const std::vector<double> dx = this->drawVisitingJump(tqv);

        std::vector<double> x_new(n_fp_parms_);
        for(std::size_t k = 0; k < n_fp_parms_; ++k) {
            x_new[k] = x[k] + dx[k];
        }

        this->at(proposalPos(c))->assignFPValueVectorInternal(x_new, activityMode::ACTIVEONLY);
        this->at(proposalPos(c))->mark_as_due_for_processing();
    }
}

/******************************************************************************/
/**
 * Applies the generalized acceptance rule to the proposals evaluated in the previous iteration. For each
 * chain: a downhill proposal is always accepted; an uphill proposal is accepted with probability
 * P_qa(delta_e, T_qa(t)). On acceptance the proposal is loaded into the current slot (carrying its
 * already known fitness with it). The chain's cooling clock then advances; a chain that has not improved
 * its own best energy for settings_.reannealing_steps steps has its clock reset toward T_qv(1).
 */
void GGeneralizedSimulatedAnnealing::applyAcceptance() {
    for(std::size_t c = 0; c < settings_.n_chains; ++c) {
        const double e_cur = minOnly_transformed_fitness((*this->at(currentPos(c))));
        const double e_new = minOnly_transformed_fitness((*this->at(proposalPos(c))));
        const double delta_e = e_new - e_cur;

        bool accepted = false;
        if(delta_e <= 0.) {
            accepted = true;
        }
        else {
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
            this->at(currentPos(c))->load((*this->at(proposalPos(c))));
            this->at(currentPos(c))
                ->getPersonalityTraits<GPositionPersonalityTraits>()
                ->setPopulationPosition(currentPos(c));
        }

        // Track per-chain improvement for reannealing.
        const double e_after = minOnly_transformed_fitness((*this->at(currentPos(c))));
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
        if(settings_.reannealing_steps > 0 && chain_stall_[c] >= settings_.reannealing_steps) {
            chain_step_[c] = 1;
            chain_stall_[c] = 0;
        }
    }
}

/******************************************************************************/
/**
 * Submits the whole population to the one process consumer and waits for processed items. Mirrors the
 * stock EA's submission path (workOnPopulation reconciles the contiguous range in place).
 */
void GGeneralizedSimulatedAnnealing::evaluatePopulation_() {
    // The consumer returns every slot evaluated (a failed one refilled with a marked substitute).
    this->workOnPopulation(0, this->size());
}

/******************************************************************************/
/**
 * The actual business logic to be performed during each iteration.
 *
 * Ordering:
 *   1. After the first iteration, apply the generalized acceptance rule to the proposals evaluated in
 *      the previous iteration (cooling + reannealing).
 *   2. Propose a new point for every chain (into its proposal slot).
 *   3. (Re-)evaluate the whole population.
 *
 * The global best is retained across iterations by the base class's global priority queue, which is fed
 * the whole population every iteration; cycleLogic_ therefore reports the best (raw, transformed)
 * fitness among all the individuals evaluated this iteration.
 *
 * @return The best (current or proposal) energy found in this iteration
 */
// clang-format off
//! [gsa-cycle-logic]
std::tuple<double, double> GGeneralizedSimulatedAnnealing::cycleLogic_() {
    if(this->afterFirstIteration()) {
        this->applyAcceptance();
    }

    this->proposeMoves();

    evaluatePopulation_();

    // Report the best (raw, transformed) fitness among all evaluated individuals this
    // iteration, using the standard EA/ES ranking helpers (isBetter / settings().max_mode).
    const auto m = this->at(0)->settings().max_mode;

    std::tuple<double, double> best_fitness = std::make_tuple(
        this->at(0)->getWorstCase(),
        this->at(0)->getWorstCase()
    );

    for(const auto & pos : *this) {
        const auto &ind = (*pos);
        if(isBetter(
               ind.transformed_fitness(0),
               std::get<G_TRANSFORMED_FITNESS>(best_fitness),
               m
           )) {
            best_fitness = ind.getFitnessTuple();
        }
    }

    return best_fitness;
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
