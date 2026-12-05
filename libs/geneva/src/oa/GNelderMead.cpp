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

#include "geneva/oa/GNelderMead.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>

#include "common/GChecks.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ranges>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GNelderMead) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: the base's, no simplices, and coefficients outside their
 * ranges (alpha > 0, gamma > 1, rho and sigma in ]0,1[, initial_edge > 0).
 */
void GNelderMeadSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    checkThat(n_simplices > 0, "Got invalid number of simplices (0).");
    checkThat(alpha > 0., "alpha must be > 0, got ", alpha);
    checkThat(gamma > 1., "gamma must be > 1, got ", gamma);
    checkThat(rho > 0. && rho < 1., "rho must be in ]0,1[, got ", rho);
    checkThat(sigma > 0. && sigma < 1., "sigma must be in ]0,1[, got ", sigma);
    checkThat(initial_edge > 0., "initial_edge must be > 0, got ", initial_edge);
}

/******************************************************************************/
/**
 * @brief Number of population slots used per simplex (vertices + trial slots).
 *
 * @return The block size, i.e. (n_fp_parms_first_ + 1) vertices plus NM_NTRIALS trial slots
 */
std::size_t GNelderMead::simplexBlockSize() const {
    return n_fp_parms_first_ + 1 + NM_NTRIALS;
}

/******************************************************************************/
/**
 * @brief Population index of vertex v in simplex s.
 *
 * @param s The simplex index
 * @param v The vertex index within the simplex
 * @return The flat population position of the requested vertex
 */
std::size_t GNelderMead::vertexPos(std::size_t s, std::size_t v) const {
    return (s * simplexBlockSize()) + v;
}

/******************************************************************************/
/**
 * @brief Population index of trial slot t in simplex s.
 *
 * @param s The simplex index
 * @param t The trial-slot index within the simplex (e.g. NM_REFLECT, NM_EXPAND, NM_CONTRACT, NM_OCONTRACT)
 * @return The flat population position of the requested trial slot
 */
std::size_t GNelderMead::trialPos(std::size_t s, std::size_t t) const {
    return (s * simplexBlockSize()) + (n_fp_parms_first_ + 1) + t;
}

/******************************************************************************/
/**
 * @brief Resets transient state so a fresh optimization run can start.
 *
 * Clears the pending-trials flags, then delegates to the base class.
 */
void GNelderMead::resetToOptimizationStart_() {
    trials_pending_.clear();
    vertex_births_.clear();

    GOptimizationAlgorithmBase::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * @brief The actual business logic to be performed during each iteration.
 *
 * Ordering (mirrors the gradient-descent-style decision/propose/evaluate pattern):
 *   1. apply the Nelder-Mead acceptance rules using the trials proposed and
 *      evaluated in the previous iteration (skipped until real trials exist),
 *   2. propose new reflection / expansion / contraction trial points,
 *   3. evaluate what changed: the new trial points, and vertices moved by a shrink or a restart
 *      (an unchanged vertex keeps its result).
 *
 * @return A tuple holding the best achieved fitness (raw, transformed) of this iteration
 */
std::tuple<double, double> GNelderMead::cycleLogic_() {
    // Oriented restart on stagnation (opt-in). Fires once every settings_.restart_threshold
    // stalled iterations: rebuild each simplex around its best vertex so a degenerate
    // collapse can be escaped. The restarted vertices invalidate any pending trials, so
    // the decision is skipped; fresh trials follow once the vertices are evaluated. Done here (not in
    // actOnStalls_, which must not dirty individuals) because the moved vertices are evaluated
    // in this iteration's submission.
    if(settings_.restart_threshold != 0 && afterFirstIteration() &&
       getStallCounter() >= settings_.restart_threshold &&
       (getStallCounter() % settings_.restart_threshold == 0) && this->restartSimplices()) {
        trials_pending_.clear();
    }

    if(afterFirstIteration()) {
        this->applyNelderMeadDecision();
        this->proposeTrials();
    }

    evaluatePopulation_();

    // The best of the vertices of all simplices; the trial slots are not reported
    std::size_t const n_vertices = n_fp_parms_first_ + 1;
    return bestFitness(
        std::views::iota(std::size_t{0}, settings_.n_simplices * n_vertices) |
        std::views::transform([this, n_vertices](std::size_t i) {
            return population().at(vertexPos(i / n_vertices, i % n_vertices)).get();
        })
    );
}

/******************************************************************************/
/**
 * @brief Proposes the reflection, expansion, inside-contraction and outside-contraction trial points for every simplex.
 *
 * The worst vertex and the centroid of the
 * remaining vertices are determined from the most recent evaluation; the four
 * candidates are written into the trial slots so they are evaluated in this
 * iteration. The acceptance rules (next iteration) then pick at most one of them.
 *
 * A simplex with a vertex that is not evaluated yet (moved by a shrink in this iteration or by a
 * restart) gets no trials: which vertex is the worst is only known once they are evaluated, so the
 * simplex waits one iteration.
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: one Nelder-Mead trial-generation step per simplex (worst vertex, centroid, then the four reflect/expand/contract/ocontract candidates derived from that same centroid); splitting would scatter one tightly coupled formula set
void GNelderMead::proposeTrials() {
    trials_pending_.assign(settings_.n_simplices, false);
    for(std::size_t s = 0; s < settings_.n_simplices; s++) {
        const std::size_t n_vert = n_fp_parms_first_ + 1;

        // Collect vertex parameter vectors and (minimization) fitnesses. (A vertex never holds a
        // failed evaluation: the strict submission policy ends the run.)
        std::vector<std::vector<double>> vparm(n_vert);
        std::vector<double> vfit(n_vert);
        bool evaluated = true;
        for(std::size_t v = 0; v < n_vert && evaluated; v++) {
            auto &ind = population().at(vertexPos(s, v));
            evaluated = not ind->is_due_for_processing();
            if(evaluated) {
                vparm[v] = ind->internalFPValues(activityMode::ACTIVEONLY);
                vfit[v] = minOnly_transformed_fitness((*ind));
            }
        }
        if(not evaluated) {
            continue;
        }
        trials_pending_[s] = true;

        const std::size_t w = rankVertices(s, vfit).worst;

        // Centroid of all vertices except the worst
        std::vector<double> centroid(n_fp_parms_first_, 0.);
        for(std::size_t v = 0; v < n_vert; v++) {
            if(v == w) {
                continue;
            }
            for(std::size_t k = 0; k < n_fp_parms_first_; k++) {
                centroid[k] += vparm[v][k];
            }
        }
        const auto denom = static_cast<double>(n_vert - 1);
        for(std::size_t k = 0; k < n_fp_parms_first_; k++) {
            centroid[k] /= denom;
        }

        const std::vector<double> &xw = vparm[w];

        std::vector<double> reflect(n_fp_parms_first_);
        std::vector<double> expand(n_fp_parms_first_);
        std::vector<double> contract(n_fp_parms_first_);
        std::vector<double> ocontract(n_fp_parms_first_);
        for(std::size_t k = 0; k < n_fp_parms_first_; k++) {
            reflect[k] = centroid[k] + (settings_.alpha * (centroid[k] - xw[k]));
            expand[k] = centroid[k] + (settings_.gamma * (centroid[k] - xw[k]));
            contract[k] =
                centroid[k] + (settings_.rho * (xw[k] - centroid[k])); // inside  contraction
            ocontract[k] =
                centroid[k] + (settings_.rho * (reflect[k] - centroid[k])); // outside contraction
        }

        population()
            .at(trialPos(s, NM_REFLECT))
            ->assignFPValueVectorInternal(reflect, activityMode::ACTIVEONLY);
        population()
            .at(trialPos(s, NM_EXPAND))
            ->assignFPValueVectorInternal(expand, activityMode::ACTIVEONLY);
        population()
            .at(trialPos(s, NM_CONTRACT))
            ->assignFPValueVectorInternal(contract, activityMode::ACTIVEONLY);
        population()
            .at(trialPos(s, NM_OCONTRACT))
            ->assignFPValueVectorInternal(ocontract, activityMode::ACTIVEONLY);
    }
}

/******************************************************************************/
/**
 * @brief Applies the standard Nelder-Mead acceptance rules.
 *
 * The reflection, expansion
 * and inside-contraction candidates were proposed in the previous iteration
 * (around the then-worst vertex) and have just been evaluated. Only a simplex
 * with pending trials is decided: its trials were built from evaluated vertices,
 * which were not modified since, so the worst vertex recomputed here (the same
 * values and ages, the same rankVertices()) is the one the trials were built for.
 *
 * Accepting a trial is done via load(): the vertex thereby also
 * inherits the trial's already-known fitness, so proposeTrials() in the same
 * iteration can rank it; a shrunk simplex waits for its evaluation.
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent decision procedure: the standard Nelder-Mead acceptance tree (best/worst/second-worst ranking feeding the reflect/expand/contract/shrink cascade) per simplex; splitting the cascade would scatter one textbook algorithm's decision logic
void GNelderMead::applyNelderMeadDecision() {
    for(std::size_t s = 0; s < trials_pending_.size(); s++) {
        if(not trials_pending_[s]) {
            continue;
        }
        const std::size_t n_vert = n_fp_parms_first_ + 1;

        std::vector<double> vfit(n_vert);
        for(std::size_t v = 0; v < n_vert; v++) {
            vfit[v] = minOnly_transformed_fitness((*population().at(vertexPos(s, v))));
        }

        const auto [b, w, sw] = rankVertices(s, vfit);

        const double f_best = vfit[b];
        const double f_worst = vfit[w];
        const double f_second = vfit[sw];

        const double f_r = minOnly_transformed_fitness((*population().at(trialPos(s, NM_REFLECT))));
        const double f_e = minOnly_transformed_fitness((*population().at(trialPos(s, NM_EXPAND))));
        const double f_c =
            minOnly_transformed_fitness((*population().at(trialPos(s, NM_CONTRACT))));
        const double f_oc =
            minOnly_transformed_fitness((*population().at(trialPos(s, NM_OCONTRACT))));

        const auto accept_trial_into_worst = [&](std::size_t trial_slot) {
            population().at(vertexPos(s, w))->load(population().at(trialPos(s, trial_slot)));
            markVertexBorn(s, w);
        };

        if(f_r < f_best) {
            // Reflection is the new best -> try to expand further
            if(f_e < f_r) {
                accept_trial_into_worst(NM_EXPAND);
            }
            else {
                accept_trial_into_worst(NM_REFLECT);
            }
        }
        else if(f_r < f_second) {
            // Reflection is an improvement (but not the best) -> accept it
            accept_trial_into_worst(NM_REFLECT);
        }
        else if(f_r < f_worst) {
            // f_second <= f_r < f_worst: try the OUTSIDE contraction (between the
            // centroid and the reflected point). Accept it if it is no worse than
            // the reflection, otherwise shrink.
            if(f_oc <= f_r) {
                accept_trial_into_worst(NM_OCONTRACT);
            }
            else {
                shrinkTowardsBest(s, b);
            }
        }
        else {
            // f_r >= f_worst: try the INSIDE contraction (between the centroid and
            // the worst vertex). Accept it if it improves on the worst vertex,
            // otherwise shrink the simplex towards the best vertex.
            if(f_c < f_worst) {
                accept_trial_into_worst(NM_CONTRACT);
            }
            else {
                shrinkTowardsBest(s, b);
            }
        }
    }
}

/******************************************************************************/
/**
 * @brief Shrinks simplex s by moving every non-best vertex a fraction settings_.sigma of the way towards the best vertex.
 *
 * The shrunk vertices are left unevaluated (their stored fitness is now stale); they are re-evaluated by
 * evaluatePopulation_() later in the same iteration.
 *
 * @param s The index of the simplex to shrink
 * @param b The index (within the simplex) of the best vertex, towards which the others are contracted
 */
void GNelderMead::shrinkTowardsBest(std::size_t s, std::size_t b) {
    const std::size_t n_vert = n_fp_parms_first_ + 1;
    auto const xb = population().at(vertexPos(s, b))->internalFPValues(activityMode::ACTIVEONLY);
    for(std::size_t v = 0; v < n_vert; v++) {
        if(v == b) {
            continue;
        }
        auto xv = population().at(vertexPos(s, v))->internalFPValues(activityMode::ACTIVEONLY);
        for(std::size_t k = 0; k < n_fp_parms_first_; k++) {
            xv[k] = xb[k] + (settings_.sigma * (xv[k] - xb[k]));
        }
        population().at(vertexPos(s, v))->assignFPValueVectorInternal(xv, activityMode::ACTIVEONLY);
        markVertexBorn(s, v);
    }
}

/******************************************************************************/
/**
 * @brief Ranks the vertices of a simplex: the best, the worst and the second-worst.
 *
 * A vertex ranks worse than another if its min-only fitness is strictly worse (NaN is worse than every
 * number), or, at equal fitness, if it took its point in a later iteration: of tied vertices the newest
 * counts as worst and is the next to be reflected, and an old best stays the best when new points tie
 * with it -- the ordering rules of Lagarias, Reeds, Wright and Wright, "Convergence properties of the
 * Nelder-Mead simplex method in low dimensions", SIAM J. Optim. 9(1), 1998. Of vertices equal in
 * fitness and age the one with the lower index ranks better.
 *
 * @param s The index of the simplex
 * @param vfit The min-only fitness of each of its vertices
 * @return The indices (within the simplex) of the best, the worst and the second-worst vertex
 */
GNelderMead::VertexRanks
GNelderMead::rankVertices(std::size_t s, std::span<const double> vfit) const {
    const std::span<const std::uint32_t> born =
        std::span(vertex_births_).subspan(s * vfit.size(), vfit.size());
    const auto ranks_worse = [&](std::size_t a, std::size_t b) {
        using Gem::Common::sortOrder;
        if(Gem::Common::isStrictlyBetter(vfit[a], vfit[b], sortOrder::LOWERISBETTER)) {
            return false;
        }
        return Gem::Common::isStrictlyWorse(vfit[a], vfit[b], sortOrder::LOWERISBETTER) ||
               born[a] > born[b] || (born[a] == born[b] && a > b);
    };

    VertexRanks r;
    for(std::size_t v = 1; v < vfit.size(); v++) {
        if(ranks_worse(r.best, v)) {
            r.best = v;
        }
        if(ranks_worse(v, r.worst)) {
            r.worst = v;
        }
    }
    r.second_worst = r.worst == 0 ? 1 : 0;
    for(std::size_t v = 0; v < vfit.size(); v++) {
        if(v != r.worst && ranks_worse(v, r.second_worst)) {
            r.second_worst = v;
        }
    }
    return r;
}

/******************************************************************************/
/**
 * @brief Records that a vertex took a new point in the current iteration.
 *
 * @param s The index of the simplex
 * @param v The index of the vertex within the simplex
 */
void GNelderMead::markVertexBorn(std::size_t s, std::size_t v) {
    vertex_births_.at((s * (n_fp_parms_first_ + 1)) + v) = this->getIteration();
}

/******************************************************************************/
/**
 * @brief Adds local configuration options to a GParserBuilder object.
 *
 * @param gpb The GParserBuilder to which the Nelder-Mead file-configuration options are added
 */
void GNelderMead::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    GOptimizationAlgorithmBase::addConfigurationOptions_(gpb);
    Gem::Common::registerFileSettings(gpb, settings_);
}

/******************************************************************************/
/**
 * @brief Triggers fitness calculation of all individuals via the consumer. Every vertex comes back
 * evaluated: the strict submission policy (getSubmissionPolicy_()) ends the run otherwise.
 */
void GNelderMead::evaluatePopulation_() {
    this->workOnPopulation(0, population().size());
}

/******************************************************************************/
/**
 * @brief Does some preparatory work before every start of a run.
 *
 * Checks the population -- laid out by initRunState_() or held by the checkpoint of a resumed run --
 * against the simplices and their trial slots, and records each individual's population position. (The
 * algorithm is boundary-agnostic: it works in the normalized internal coordinate.)
 */
void GNelderMead::init() {
    GOptimizationAlgorithmBase::init();

    checkThat(
        this->size() == this->getDefaultPopulationSize(),
        "The population held does not fit the population of the simplices: expected ",
        this->getDefaultPopulationSize(),
        " individuals (the simplices and their trial slots), found ",
        this->size()
    );
    checkThat(
        vertex_births_.size() == settings_.n_simplices * (n_fp_parms_first_ + 1),
        "The ages of the vertices do not fit the simplices: expected ",
        settings_.n_simplices * (n_fp_parms_first_ + 1),
        ", found ",
        vertex_births_.size()
    );
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: the population layout and the initial simplices.
 *
 * The layout is settings_.n_simplices blocks of (n_fp_parms_first_ + 1) vertices plus NM_NTRIALS speculative trial
 * slots each. Each simplex gets a seed individual; simplices beyond the supplied individuals are seeded
 * with randomized clones of the first, and the remaining slots of every block are filled with clones,
 * around which buildInitialSimplices() then constructs the initial simplex. No trials are pending yet.
 */
void GNelderMead::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();

    const std::size_t block_size = this->getDefaultPopulationSize() / settings_.n_simplices;

    // Make sure we have one (randomized) seed individual per simplex first.
    this->resizePopulation_(settings_.n_simplices, SlotFill::RANDOM);

    // The seeds currently sit at positions 0 .. settings_.n_simplices-1. Re-order them so
    // that seed s ends up at vertexPos(s,0) and fill the rest of every block
    // with clones; the last slot of a block gets the seed itself.
    std::vector<std::unique_ptr<Genome::GGenome>> seeds;
    seeds.reserve(settings_.n_simplices);
    for(std::size_t s = 0; s < settings_.n_simplices; s++) {
        seeds.push_back(population().at(s)->clone<Genome::GGenome>());
    }

    this->clear();
    for(std::size_t s = 0; s < settings_.n_simplices; s++) {
        for(std::size_t r = 0; r + 1 < block_size; r++) {
            this->push_back(seeds[s]->clone()); // vertex 0 of simplex s first
        }
        this->push_back(std::move(seeds[s]));
    }

    trials_pending_.clear();
    vertex_births_.assign(settings_.n_simplices * (n_fp_parms_first_ + 1), 0);
    buildInitialSimplices();
}

/******************************************************************************/
/**
 * @brief Builds a non-degenerate initial simplex around each seed vertex.
 *
 * Vertex 0 of
 * every simplex is the (user-supplied or randomized) seed; the remaining n
 * vertices are obtained by perturbing one coordinate each by a dimensionless fraction
 * (settings_.initial_edge) of the normalized unit interval.
 */
void GNelderMead::buildInitialSimplices() {
    for(std::size_t s = 0; s < settings_.n_simplices; s++) {
        auto const p0 =
            population().at(vertexPos(s, 0))->internalFPValues(activityMode::ACTIVEONLY);

        for(std::size_t v = 1; v <= n_fp_parms_first_; v++) {
            std::vector<double> p = p0;
            const std::size_t k = v - 1; // coordinate perturbed for this vertex

            // The simplex edge is a dimensionless fraction of the normalized unit interval (the same for
            // every parameter); positions live in the internal coordinate, so no per-parameter range.
            const double edge = settings_.initial_edge;

            p[k] += edge;
            population()
                .at(vertexPos(s, v))
                ->assignFPValueVectorInternal(p, activityMode::ACTIVEONLY);
        }

        // The trial slots start as copies of the seed; they are overwritten by
        // proposeTrials() before they are first used for a decision.
        for(std::size_t t = 0; t < NM_NTRIALS; t++) {
            population()
                .at(trialPos(s, t))
                ->assignFPValueVectorInternal(p0, activityMode::ACTIVEONLY);
        }
    }
}

/******************************************************************************/
/**
 * @brief Rebuilds every simplex around its current best vertex to escape a degenerate collapse.
 *
 * A degenerate collapse occurs when vertices have become near-coplanar so the simplex can no longer
 * explore some directions). Called from cycleLogic_() once the run has stalled
 * for settings_.restart_threshold iterations.
 *
 * The restart is *oriented*: each of the n new vertices perturbs one coordinate
 * of the best vertex, and the sign of the perturbation follows the local descent
 * estimate -- the direction from the centroid of the other vertices towards the
 * best vertex (which, the best being the lowest, is the downhill direction). This
 * biases the fresh simplex down the slope instead of re-exploring symmetrically,
 * so it is far less likely to immediately re-collapse. The edge length is the same
 * fraction (settings_.initial_edge) of the parameter range used by buildInitialSimplices().
 *
 * Only the n non-best vertices are moved (and thereby invalidated); the best
 * vertex -- and hence the best-so-far recorded globally -- is preserved, so a
 * restart can never worsen the reported result.
 *
 * @return true if at least one simplex was restarted (its vertices then need re-evaluation),
 *   false otherwise
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: one oriented-restart step per simplex (best vertex, descent-orienting centroid, then the per-coordinate perturbation of every non-best vertex derived from that centroid); splitting would scatter one tightly coupled procedure
bool GNelderMead::restartSimplices() {
    const std::size_t n_vert = n_fp_parms_first_ + 1;
    for(std::size_t s = 0; s < settings_.n_simplices; s++) {
        // Best vertex and the centroid of the remaining vertices (for the descent orientation).
        std::vector<std::vector<double>> vparm(n_vert);
        std::vector<double> vfit(n_vert);
        for(std::size_t v = 0; v < n_vert; v++) {
            auto &ind = population().at(vertexPos(s, v));
            vparm[v] = ind->internalFPValues(activityMode::ACTIVEONLY);
            vfit[v] = minOnly_transformed_fitness((*ind));
        }
        const std::size_t b = rankVertices(s, vfit).best;

        std::vector<double> centroid(n_fp_parms_first_, 0.);
        for(std::size_t v = 0; v < n_vert; v++) {
            if(v == b) {
                continue;
            }
            for(std::size_t k = 0; k < n_fp_parms_first_; k++) {
                centroid[k] += vparm[v][k];
            }
        }
        const auto denom = static_cast<double>(n_vert - 1);
        for(std::size_t k = 0; k < n_fp_parms_first_; k++) {
            centroid[k] /= denom;
        }

        const std::vector<double> &xb = vparm[b];

        // Rebuild the n non-best vertices around xb, one perturbed coordinate each.
        std::size_t k = 0; // coordinate assigned to the current non-best vertex
        for(std::size_t v = 0; v < n_vert; v++) {
            if(v == b) {
                continue; // keep the best vertex in place
            }
            std::vector<double> p = xb;

            // The simplex edge is a dimensionless fraction of the normalized unit interval (see
            // buildInitialSimplices); positions live in the internal coordinate, so no per-parameter range.
            const double edge = settings_.initial_edge;

            // Orient the perturbation downhill: step in the direction leading from the
            // (worse) centroid towards the best vertex. Fall back to + when they coincide.
            const double descent = xb[k] - centroid[k];
            const double sign = (descent >= 0.) ? 1. : -1.;
            p[k] += sign * edge;

            population()
                .at(vertexPos(s, v))
                ->assignFPValueVectorInternal(p, activityMode::ACTIVEONLY);
            markVertexBorn(s, v);
            k++;
        }
    }
    return settings_.n_simplices > 0;
}

/******************************************************************************/
/**
 * @brief Performs any necessary finalization work after the optimization has ended.
 *
 * Currently just delegates to the base class.
 */
void GNelderMead::finalize() {
    GOptimizationAlgorithmBase::finalize();
}

/******************************************************************************/
/**
 * @brief Creates the personality traits object associated with this algorithm.
 *
 * @return A shared pointer to a freshly created GPositionPersonalityTraits object
 */
std::shared_ptr<GPersonalityTraits> GNelderMead::getPersonalityTraits_() const {
    return std::make_shared<personality_traits_type>();
}

/******************************************************************************/
/**
 * @brief Determines the sizes of the population and does some error checks.
 *
 * The number of floating-point parameters is read from the first individual; any integer or boolean
 * parameters are left untouched (Nelder-Mead operates only on the continuous parameter space) and merely
 * logged. The population holds settings_.n_simplices blocks of (n_fp_parms_first_ + 1) vertices plus NM_NTRIALS
 * trial slots each; initRunState_() lays it out for a new run, a resumed run keeps the population of its
 * checkpoint.
 */
void GNelderMead::adjustPopulation_() {
    // Non-empty population + at least one active FP parameter; logs a note for int/bool riders
    // (the shared precondition of the floating-point-only algorithms).
    n_fp_parms_first_ = this->requireFloatingPointGenome_("GNelderMead");
    GOptimizationAlgorithmBase::setDefaultPopulationSize(
        settings_.n_simplices * (n_fp_parms_first_ + 1 + NM_NTRIALS)
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
