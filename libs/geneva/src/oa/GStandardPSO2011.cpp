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

#include "geneva/oa/GStandardPSO2011.hpp"

#include "hap/GRandomDistributionsT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <random>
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

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GStandardPSO2011) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Geneva::ActivityMode;

/******************************************************************************/
/** The SPSO-2011 inertia / acceleration constants */
namespace {
const double SPSO_C = 0.5 + std::numbers::ln2; ///< acceleration c = 1/2 + ln 2
} // namespace

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's, a swarm of fewer than two particles and no
 * informants.
 */
void GStandardPSO2011Settings::check() const {
    GOptimizationAlgorithmSettings::check();
    Gem::Common::checkThat(
        swarm_size >= 2,
        "swarm_size is ",
        swarm_size,
        "; it must be at least 2"
    );
    Gem::Common::checkThat(
        n_informants > 0,
        "n_informants is ",
        n_informants,
        "; it must be at least 1"
    );
    submission.checkWaitsForAll("PSO 2011");
}

/******************************************************************************/
/**
 * The nominal size of the population: the swarm size.
 *
 * @return The swarm size
 */
std::size_t GStandardPSO2011::configuredPopulationSize_() const {
    return settings_.swarm_size;
}

/******************************************************************************/
/**
 * The copy constructor. The members are copied through localMembers_(), which clones the personal
 * bests; the rest is transient and built at the start of every run.
 *
 * @param cp The original
 */
GStandardPSO2011::GStandardPSO2011(const GStandardPSO2011 &cp)
  : GOptimizationAlgorithmT<GStandardPSO2011>(cp) {
    Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GStandardPSO2011::resetToOptimizationStart_() {
    n_fp_parms_ = 0;
    velocities_.clear();
    personal_bests_.clear();
    global_best_fitness_ = 0.;
    informs_.clear();
    global_best_improved_ = true;

    GOptimizationAlgorithmT<GStandardPSO2011>::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * Sizes the population to the swarm size, determines the floating-point parameter count and does error
 * checks. Runs at setup, BEFORE setIndividualPersonalities() and init(), so every slot (including the
 * freshly cloned ones) receives a personality. Missing particles are filled with clones of the seed
 * individual; surplus particles are removed.
 */
void GStandardPSO2011::adjustPopulation_() {
    this->leaveOutRepeatedGiven_(1);
    this->resizePopulation_(settings_.swarm_size, SlotFill::CLONE);
    // The swarm works in the normalized internal coordinate (boundary-agnostic): a bounded parameter
    // occupies the unit interval [-0.5, 0.5) and an unbounded one its init-range image, so no per-parameter
    // bounds are needed -- only the count of active floating point parameters.
    n_fp_parms_ = this->requireFloatingPointGenome_("Standard PSO 2011");
}

/******************************************************************************/
/**
 * Does some preparatory work before every start of a run: the topology and the particle bookkeeping. The
 * positions, velocities and bests -- built by initRunState_() or held by the checkpoint of a resumed
 * run -- are checked against the swarm size and the genome.
 */
void GStandardPSO2011::init() {
    GOptimizationAlgorithmT<GStandardPSO2011>::init();

    // The topology is transient: the first iteration of every job, a resumed one as well, builds it
    informs_.assign(settings_.swarm_size, std::vector<bool>(settings_.swarm_size, false));
    global_best_improved_ = false;

    Gem::Common::checkThat(
        velocities_.size() == settings_.swarm_size &&
            personal_bests_.size() == settings_.swarm_size &&
            std::ranges::all_of(
                velocities_,
                [this](auto const &v) { return v.size() == n_fp_parms_; }
            ) &&
            std::ranges::all_of(
                personal_bests_,
                [this](auto const &best) {
                    return not best ||
                           best->countFpParameters(ActivityMode::ADAPTED) == n_fp_parms_;
                }
            ),
        "The swarm state does not fit the population: expected ",
        settings_.swarm_size,
        " particles with ",
        n_fp_parms_,
        " floating point parameters, found ",
        velocities_.size(),
        " particles with ",
        velocities_.empty() ? 0UZ : velocities_.front().size(),
        " parameters."
    );
}

/******************************************************************************/
/**
 * Builds the run state of a new run: randomly initializes all particles (but the first ones, which
 * keep the individuals the run was given), draws each velocity component uniformly from [-0.5 - x_d, 0.5 - x_d]
 * (SPSO 2011). The personal bests come with the first evaluation.
 */
void GStandardPSO2011::initRunState_() {
    GOptimizationAlgorithmT<GStandardPSO2011>::initRunState_();

    velocities_.assign(settings_.swarm_size, std::vector<double>(n_fp_parms_, 0.));
    personal_bests_.clear();
    personal_bests_.resize(settings_.swarm_size);
    global_best_fitness_ = std::numeric_limits<double>::max();

    for(std::size_t i = 0; i < settings_.swarm_size; ++i) {
        auto pos = population().at(i)->internalFpValues(ActivityMode::ADAPTED);

        // The first particles keep the individuals given; all others are randomized uniformly within the
        // normalized unit interval [-0.5, 0.5) (an out-of-range value is folded back by the genome).
        if(i >= this->nGiven_()) {
            for(std::size_t d = 0; d < n_fp_parms_; ++d) {
                pos[d] = uniform_real_distribution_(
                    gr_,
                    std::uniform_real_distribution<double>::param_type(-0.5, 0.5)
                );
            }
            population().at(i)->setInternalFpValues(pos, ActivityMode::ADAPTED);
        }

        // Velocity initialization of SPSO 2011 (Clerc, eq. 3.4) in the normalized box:
        // v_d = U(-0.5 - x_d, 0.5 - x_d), so that the first move x + v lands inside the box.
        for(std::size_t d = 0; d < n_fp_parms_; ++d) {
            velocities_[i][d] = uniform_real_distribution_(
                gr_,
                std::uniform_real_distribution<double>::param_type(-0.5 - pos[d], 0.5 - pos[d])
            );
        }
    }
}

/******************************************************************************/
/**
 * The evaluations the next iteration requests: every particle moves, but the first iteration evaluates the
 * start points, of which one that arrived evaluated keeps its result.
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GStandardPSO2011::nextIterationEvaluations_() const {
    return this->afterFirstIteration() ? static_cast<std::uint64_t>(this->size())
                                       : countDue(population());
}

/******************************************************************************/
/**
 * Submits all particles to the one process consumer and waits for processed items. Mirrors the stock
 * EA's submission path (workOnPopulation reconciles the range in place).
 */
void GStandardPSO2011::evaluatePopulation_() {
    this->workOnPopulation(0, this->size());
}

/******************************************************************************/
/**
 * Sends the particles without a result to their personal bests and draws start points anew (see the
 * header).
 *
 * @param items The whole swarm, as evaluatePopulation_() submits it
 * @param outcome The outcome of the submission so far
 * @param more_rounds Whether an individual marked due will be evaluated
 */
void GStandardPSO2011::repairSlots_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    bool more_rounds
) {
    if(this->inFirstIteration()) {
        if(more_rounds) {
            redrawSlots_(items, outcome);
        }
        GOptimizationAlgorithmBase::repairSlots_(items, outcome, more_rounds);
        return;
    }
    for(std::size_t i = 0; i < items.size(); ++i) {
        if(outcome.slots[i].unresolved()) {
            fillSlotKeepingScratch_(items[i], *personal_bests_[i]);
        }
    }
}

/******************************************************************************/
/**
 * (Re-)builds the random informant topology. Each particle informs K others chosen uniformly at random
 * with replacement, plus itself.
 */
void GStandardPSO2011::buildTopology() {
    for(auto &row : informs_) {
        std::ranges::fill(row, false);
    }

    for(std::size_t i = 0; i < settings_.swarm_size; ++i) {
        informs_[i][i] = true; // a particle always informs itself
        for(std::size_t k = 0; k < settings_.n_informants; ++k) {
            // Draw a target uniformly at random in [0, settings_.swarm_size) (with replacement).
            const double u = uniform_real_distribution_(
                gr_,
                std::uniform_real_distribution<double>::param_type(
                    0.,
                    static_cast<double>(settings_.swarm_size)
                )
            );
            auto target = static_cast<std::size_t>(u);
            if(target >= settings_.swarm_size) {
                target = settings_.swarm_size -
                         1; // guard against u == settings_.swarm_size (degenerate rounding)
            }
            informs_[i][target] = true;
        }
    }
}

/******************************************************************************/
/**
 * Determines the local best of a particle: the best personal best among all particles that inform it
 * (including itself).
 *
 * @param particle The particle @return The particle whose personal best it is
 */
std::size_t GStandardPSO2011::localBest(std::size_t particle) const {
    std::size_t best = particle;
    double best_fit = std::numeric_limits<double>::max();
    bool found = false;

    for(std::size_t j = 0; j < settings_.swarm_size; ++j) {
        if(not informs_[j][particle]) {
            continue;
        }
        const double fit = minOnlyTransformedFitness(*personal_bests_[j]);
        if(not found || fit < best_fit) {
            best = j;
            best_fit = fit;
            found = true;
        }
    }

    return best;
}

/******************************************************************************/
/**
 * Updates the velocity and position of every particle using the SPSO 2011 hypersphere rule. Positions are
 * contained by the genome's write-fold on assignment (no explicit boundary clamping).
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: the SPSO-2011 hypersphere update per particle (center-of-gravity G, sampling radius, uniform direction draw, in-ball sample x', velocity clamp/position update), each step consuming the previous step's output; splitting would scatter one textbook algorithm
void GStandardPSO2011::updatePositions() {
    Gem::Hap::GNormalDistributionT<double> gauss(0., 1.);

    for(std::size_t i = 0; i < settings_.swarm_size; ++i) {
        auto x = population().at(i)->internalFpValues(ActivityMode::ADAPTED);

        const auto p = personal_bests_[i]->internalFpValues(ActivityMode::ADAPTED);
        const auto l = personal_bests_[localBest(i)]->internalFpValues(ActivityMode::ADAPTED);

        // The particle is its own best informant iff its local best position equals its personal best.
        const bool p_is_local = (l == p);

        // Build the center of gravity G (g_center).
        std::vector<double> g_center(n_fp_parms_, 0.);
        if(p_is_local) {
            // 2-point center: G = (x + p') / 2, with p' = x + c (p - x) (p_prime).
            for(std::size_t d = 0; d < n_fp_parms_; ++d) {
                const double p_prime = x[d] + (SPSO_C * (p[d] - x[d]));
                g_center[d] = 0.5 * (x[d] + p_prime);
            }
        }
        else {
            // 3-point center: G = (x + p' + l') / 3, with l' = x + c (l - x) (l_prime).
            for(std::size_t d = 0; d < n_fp_parms_; ++d) {
                const double p_prime = x[d] + (SPSO_C * (p[d] - x[d]));
                const double l_prime = x[d] + (SPSO_C * (l[d] - x[d]));
                g_center[d] = (x[d] + p_prime + l_prime) / 3.;
            }
        }

        // Radius of the sampling hypersphere: r = || G - x || .
        double r2 = 0.;
        for(std::size_t d = 0; d < n_fp_parms_; ++d) {
            const double diff = g_center[d] - x[d];
            r2 += diff * diff;
        }
        const double r = std::sqrt(r2);

        // Draw a uniform direction on the unit sphere from a normal vector.
        std::vector<double> dir(n_fp_parms_, 0.);
        double norm2 = 0.;
        for(std::size_t d = 0; d < n_fp_parms_; ++d) {
            dir[d] = gauss(gr_);
            norm2 += dir[d] * dir[d];
        }
        const double norm = std::sqrt(norm2);

        // The radius factor of the SPSO 2011 default, a uniform radius U(0,1): the draw is denser near G
        // than a uniform draw from the ball would be (that one needs U(0,1)^(1/n), whose radius tends to
        // the full radius in high dimension and stops the swarm from contracting).
        const double radius_factor = uniform_real_distribution_(
            gr_,
            std::uniform_real_distribution<double>::param_type(0., 1.)
        );

        // Sample x' inside the ball around G of radius r.
        std::vector<double> x_prime(n_fp_parms_, 0.);
        if(norm > 0. && r > 0.) {
            for(std::size_t d = 0; d < n_fp_parms_; ++d) {
                x_prime[d] = g_center[d] + (r * radius_factor * (dir[d] / norm));
            }
        }
        else {
            // Degenerate sphere (r == 0): the trial point collapses to G.
            x_prime = g_center;
        }

        // Velocity and position update, with per-dimension velocity clamping (Vmax), which SPSO 2011
        // does not have. The swarm contracts without it; with it, the results on the sphere, Rastrigin
        // and Rosenbrock functions are as good or slightly better (see the class documentation).
        std::vector<double> &v = velocities_[i];
        for(std::size_t d = 0; d < n_fp_parms_; ++d) {
            v[d] = ((1. / (2. * std::numbers::ln2)) * v[d]) + (x_prime[d] - x[d]);
            // Velocity stabilization (not boundary clamping): cap each component to 0.2, a
            // dimensionless fraction of the normalized unit interval (uniform across parameters).
            v[d] = std::clamp(v[d], -0.2, 0.2);
            x[d] = x[d] + v[d];
        }

        // A coordinate that left its range is folded back by the genome on assignment (continuous
        // reflection); no explicit boundary confinement here.
        population().at(i)->setInternalFpValues(x, ActivityMode::ADAPTED);
    }
}

/******************************************************************************/
/**
 * Updates the personal bests of all particles and the global best, using the just-computed fitnesses.
 * Returns the best (raw, transformed) fitness tuple of this iteration and sets the global_best_improved_
 * flag for the next iteration's topology decision.
 */
Fitness GStandardPSO2011::updateBests() {
    global_best_improved_ = false;

    for(std::size_t i = 0; i < settings_.swarm_size; ++i) {
        const auto &ind = (*population().at(i));
        const double fit = minOnlyTransformedFitness(ind);

        // Update the personal best (lower minimization fitness is always better).
        auto &best = personal_bests_[i];
        if(not best || fit < minOnlyTransformedFitness(*best)) {
            if(best) {
                best->load(ind);
            }
            else {
                best = ind.clone<Genome::GGenome>();
            }
            best->resetPersonality(); // the best is a point, not a particle
        }

        // Update the global best.
        if(fit < global_best_fitness_) {
            global_best_fitness_ = fit;
            global_best_improved_ = true;
        }
    }

    return bestFitness(population());
}

/******************************************************************************/
/**
 * The actual business logic to be performed during each iteration.
 *
 *   1. (Re-)build the random informant topology if needed (always in the first iteration of a job;
 *      thereafter only if the global best did not improve).
 *   2. In iterations after the first, update all velocities and positions.
 *   3. (Re-)evaluate the whole swarm.
 *   4. Update the personal bests and the global best.
 *
 * @return The best fitness found in this iteration
 */
//! [spso-cycle]
Fitness GStandardPSO2011::cycleLogic_() {
    if(not global_best_improved_) {
        buildTopology();
    }

    if(afterFirstIteration()) {
        updatePositions();
    }

    evaluatePopulation_();

    return updateBests();
}
//! [spso-cycle]

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change and its number of informants.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GStandardPSO2011::modifyForTest() {
    GOptimizationAlgorithmBase::modifyForTest();
    settings_.n_informants = settings_.n_informants + 1;
    return true;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
