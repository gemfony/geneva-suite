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

#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp" // the names of the algorithm the refused keys belong to
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

#include "common/GChecks.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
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
#include <format>
#include <memory>
#include <numeric>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "GLeadsOut.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GConjugateGradientDescent) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

namespace {
/**
 * @brief The dot product of two vectors of the same length, each product and the sum in long double
 * @param a The first vector @param b The second vector @return The dot product
 */
long double dot(std::span<const double> a, std::span<const double> b) {
    return std::inner_product(
        a.begin(),
        a.end(),
        b.begin(),
        0.L,
        std::plus<>{},
        [](double x, double y) { return static_cast<long double>(x) * y; }
    );
}

/**
 * @brief A long double as a double; what is too large for one becomes the largest finite double
 * @param x The value @return It, never infinite
 */
double toDouble(long double x) {
    constexpr long double LARGEST = std::numeric_limits<double>::max();
    return static_cast<double>(std::clamp(x, -LARGEST, LARGEST));
}

/**
 * @brief Stops a trial point at the limits of its parameters
 * @param point The point @param limits The limits
 */
void stopAtLimits(std::vector<double> &point, std::vector<Genome::Bounds<double>> const &limits) {
    for(std::size_t j = 0; j < point.size(); ++j) {
        point[j] = std::clamp(point[j], limits[j].lower, limits[j].upper);
    }
}
} /* namespace */

/******************************************************************************/
/**
 * The auxiliary-store keys under which each starting point keeps its conjugate-gradient memory on the
 * OA scratch of its CENTRAL individual (the individual at population position == starting
 * point). This per-starting-point scratch rides on the individual as plain POD blocks. Two double
 * blocks hold g_{k-1} / d_{k-1} (n_fp_parms entries each), a third one the step length alpha_{k-1} taken along d_{k-1}; it is 0 where
 * there is no step to go on from (at the start of a run and after a search that accepted none), and
 * the negative first_step of a search that failed from the steepest descent and that first length on, so
 * that it is not repeated. The values are distinct from the adaption AuxKeys 1-7 and the swarm velocity key 8.
 */
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_PREV_GRADIENT = 9;
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_PREV_DIRECTION = 10;
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_PREV_LENGTH = 11;
// L-BFGS quasi-Newton state (only installed in LBFGS mode): the last m (s, y) curvature pairs, the
// previous parameter vector, and the live pair count.
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_LBFGS_S = 12; // m*n doubles (s = x_k - x_{k-1})
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_LBFGS_Y = 13; // m*n doubles (y = g_k - g_{k-1})
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_LBFGS_PREV_X = 14; // n doubles (x_{k-1})
constexpr Gem::Geneva::Genome::AuxKey AUX_KEY_CGD_LBFGS_COUNT =
    15; // 1 (number of stored pairs, 0..m)

// The limits of a step of the line search: the change of the parameter that changes most, as a
// fraction of its value range. After a step of the whole range a bounded parameter is at its bound
// in any case. A parameter without bounds is limited only so that its value cannot overflow.
constexpr double SMALLEST_STEP = 1.e-12;
constexpr double LARGEST_STEP = 1.;
constexpr double LARGEST_STEP_UNBOUNDED = 1.e15;

// What is kept as the gradient of a held parameter. That of a free one is finite
constexpr double HELD_GRADIENT = std::numeric_limits<double>::infinity();

/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: the base's, no starting points, a finite step or a step
 * size outside ]0, 1000] and no L-BFGS history.
 */
void GConjugateGradientDescentSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    submission.check();
    checkThat(
        n_starting_points > 0,
        "n_starting_points is ",
        n_starting_points,
        "; it must be at least 1"
    );
    // Both are specified in per mill of the allowed or preferred value range
    checkThat(
        finite_step > 0. && finite_step <= 1000.,
        "finite_step is ",
        finite_step,
        "; it must lie in ]0, 1000]"
    );
    checkThat(
        first_step > 0. && first_step <= 1000.,
        "first_step is ",
        first_step,
        "; it must lie in ]0, 1000]"
    );
    checkThat(lbfgs_memory > 0, "lbfgs_memory is ", lbfgs_memory, "; it must be at least 1");
}

/******************************************************************************/
/**
 * @brief Registers the settings in the configuration file (GOptimizationAlgorithmT), and the keys
 * error_estimation and error_definition, which belong to the algorithm "errors": a file that holds one
 * is refused (or, with unknown keys allowed, warned about) with where they belong.
 *
 * @param gpb The GParserBuilder object to which the configuration options are added
 */
void GConjugateGradientDescent::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    GOptimizationAlgorithmT<GConjugateGradientDescent>::addConfigurationOptions_(gpb);
    for(const char *const key : {"error_estimation", "error_definition"}) {
        gpb.registerRetiredKey(
            key,
            std::format(
                "The parameter-error estimate is the algorithm \"{}\" now: run it after this "
                "one (e.g. -a cgd,{}) and set its keys \"mode\" and \"error_definition\" in "
                "{}.json.",
                GErrorEstimation::oa_mnemonic,
                GErrorEstimation::oa_mnemonic,
                GErrorEstimation::class_name
            )
        );
    }
}

/******************************************************************************/
/**
 * The actual business logic to be performed during each iteration.
 *
 * The conjugate-gradient step uses
 * the difference quotients evaluated in the *previous* iteration (they are
 * still stored on the individuals), then the children are rebuilt around the
 * stepped parents and every individual that changed is evaluated (a starting point the line search
 * could not move keeps its result, and its children keep theirs).
 *
 * An iteration that breaks off leaves its trials in the population, among the evaluated individuals
 * the run then ends with.
 *
 * @return The best fitness (raw and transformed) evaluated in this iteration: of the starting points,
 * their difference-quotient children and the trials of the line searches
 */
Fitness GConjugateGradientDescent::cycleLogic_() {
    trials_.clear();
    trials_.setMaxSize(settings_.n_record_best_individuals);
    ended_at_first_step_ = 0.;
    try {
        if(afterFirstIteration()) {
            // Perform a conjugate-gradient step for every starting point. This
            // only makes sense once the difference quotients have been evaluated.
            ended_at_first_step_ = this->updateParentIndividuals() ? 0. : settings_.first_step;
        }

        // Rebuild the difference-quotient children around the (stepped) parents
        this->updateChildParameters();

        // Trigger value calculation for all individuals (parents + children)
        evaluatePopulation_();
    }
    catch(...) {
        for(auto const &trial : trials_) {
            this->push_back(trial.clone());
        }
        throw;
    }

    Fitness const best = bestFitness(population());
    if(trials_.empty()) {
        return best;
    }
    Fitness const best_trial = trials_.best().fitness();
    return isStrictlyBetter(
               best_trial.transformed,
               best.transformed,
               population().front()->settings().max_mode
           )
             ? best_trial
             : best;
}

/******************************************************************************/
/**
 * @brief Evaluates trial points of a line search as copies of a starting point and keeps the best of
 * them for the archives (trials_).
 *
 * The copies are made here and not by evaluateProbes_(), because those that were evaluated are kept
 * also when the submission breaks off at another one.
 *
 * @param starting_point The starting point
 * @param points The trial points, in the normalized internal coordinate
 * @return One min-only transformed fitness per point, in the order of the points
 */
std::vector<double> GConjugateGradientDescent::evaluateTrials_(
    std::size_t starting_point,
    std::vector<std::vector<double>> const &points
) {
    std::vector<std::unique_ptr<Genome::GGenome>> copies;
    copies.reserve(points.size());
    for(auto const &point : points) {
        copies.push_back(population().at(starting_point)->clone());
        copies.back()->setInternalFpValues(point, ActivityMode::ADAPTED);
    }
    // One by one: the queue skips a copy without a result, and there may be nothing but those. It
    // takes only as many as an archive has places.
    const auto keep = [&] {
        for(auto &copy : copies) {
            prepareForHandOver(*copy);
            trials_.add(std::move(copy));
        }
    };
    try {
        this->workOn(copies, 0, copies.size());
    }
    catch(...) {
        keep();
        throw;
    }
    std::vector<double> values;
    values.reserve(copies.size());
    for(auto const &copy : copies) {
        values.push_back(minOnlyTransformedFitness(*copy));
    }
    keep();
    return values;
}

/******************************************************************************/
/**
 * @brief Offers the population and the trials of the line searches of this iteration to the global
 * archive. The accepted trial and the starting point that moved to it are one entry, if the function
 * gives both the same value.
 *
 * @param best_individuals The global archive
 */
void GConjugateGradientDescent::updateGlobalBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    GOptimizationAlgorithmBase::updateGlobalBestsPQ_(best_individuals);
    best_individuals.addClone(trials_.begin(), trials_.end(), /*replace=*/false);
}

/******************************************************************************/
/**
 * @brief Fills the archive of the iteration with the population and the trials of the line searches
 * @param best_individuals The archive of the iteration
 */
void GConjugateGradientDescent::updateIterationBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    GOptimizationAlgorithmBase::updateIterationBestsPQ_(best_individuals);
    best_individuals.addClone(trials_.begin(), trials_.end(), /*replace=*/false);
}

/******************************************************************************/
/**
 * @brief Rebuilds the difference-quotient children of every starting point. For starting point i and
 * direction j the child(ren) at
 *
 *   settings_.n_starting_points + i * children_per_sp + j * n_probes + probe   (children_per_sp = n_fp * n_probes)
 *
 * are copies of parent i with the j-th active parameter stepped by +h (probe 0, forward) and, for the
 * central-difference gradient, also -h (probe 1, backward), or by what probeStep_() makes of it near a
 * bound. n_probes is 1 (forward) or 2 (central).
 *
 * After the first iteration of a run, a starting point that is not due for evaluation did not move
 * since its children were built and evaluated around it: they are still its difference quotients, so
 * they are kept with their results and not evaluated again. In the first iteration the children are
 * copies of their parent (also when the parent arrives evaluated) and are always built.
 */
void GConjugateGradientDescent::updateChildParameters() {
    // One probe per direction (forward) by default, two (forward + backward) for central differences.
    const std::size_t n_probes = settings_.central_differences ? 2 : 1;
    for(std::size_t i = 0; i < settings_.n_starting_points; i++) {
        if(this->afterFirstIteration() && not population().at(i)->is_due_for_processing()) {
            continue; // unmoved: its children are its evaluated difference quotients
        }
        // The children keep their own scratch: the memory of the descent stays with the starting point.
        // The source is a copy without it, so that it is not copied once per child, which would be
        // quadratic in the number of parameters and take most of the time and memory of an iteration
        auto const source = population().at(i)->clone();
        source->scratch().clearScratch();
        auto parm_vec = population().at(i)->internalFpValues(ActivityMode::ADAPTED);
        auto const limits = internalFpLimits(*population().at(i), ActivityMode::ADAPTED);

        for(std::size_t j = 0; j < n_fp_parms_; j++) {
            const double orig_parm_val = parm_vec[j];
            for(std::size_t probe = 0; probe < n_probes; probe++) {
                const std::size_t child_pos = probePosition_(i, j) + probe;

                // Load the current "parent" into the "child"
                fillSlotKeepingScratch_(population().at(child_pos), *source);

                parm_vec[j] = std::clamp(
                    orig_parm_val + probeStep_(orig_parm_val, limits[j], probe),
                    limits[j].lower,
                    limits[j].upper
                );
                population().at(child_pos)->setInternalFpValues(parm_vec, ActivityMode::ADAPTED);
            }
            // Restore the original value for the next direction
            parm_vec[j] = orig_parm_val;
        }
    }
}

/******************************************************************************/
/**
 * @brief The step of a probe of a difference quotient, which never leaves the limits of its parameter.
 *
 * Forward differences have one probe: +h, or -h where +h would leave the range, or the way to the
 * farther limit where the range is too narrow for both. Central differences have two, +h and -h, each
 * of which ends at the limit it would pass.
 *
 * @param x The value of the parameter @param limits Its limits
 * @param probe 0: the forward probe, 1: the backward probe of a central difference
 * @return The step, 0 for a central probe at the limit
 */
double GConjugateGradientDescent::probeStep_(
    double x,
    Genome::Bounds<double> const &limits,
    std::size_t probe
) const {
    const double h = finiteStep();
    const double up = x + h <= limits.upper ? h : limits.upper - x;
    const double down = x - h >= limits.lower ? -h : limits.lower - x;
    if(settings_.central_differences) {
        return probe == 0 ? up : down;
    }
    return up >= -down ? up : down;
}

/******************************************************************************/
/**
 * @brief The population position of a forward probe: the children of the starting points follow the
 * starting points, n_fp * n_probes per starting point, n_probes (1: forward, 2: central) per direction.
 *
 * @param starting_point The starting point
 * @param direction The parameter whose difference quotient the probe measures
 * @return The position of the forward probe; the backward probe of a central difference follows it
 */
std::size_t
GConjugateGradientDescent::probePosition_(std::size_t starting_point, std::size_t direction) const {
    const std::size_t n_probes = settings_.central_differences ? 2 : 1;
    return settings_.n_starting_points + (starting_point * n_fp_parms_ * n_probes) +
           (direction * n_probes);
}

/******************************************************************************/
/**
 * @brief Performs a non-linear conjugate-gradient step for every starting point.
 *
 * For each starting point the (proxy) gradient component in direction j is the
 * forward difference
 *
 *   g_j = (f(x + h_j e_j) - f(x)) / h_j
 *
 * (a normalised O(h) finite-difference gradient; the central-difference variant uses
 * (f(x+h_j e_j) - f(x-h_j e_j)) / (2 h_j) when settings_.central_differences is set). The Polak-Ribière+
 * coefficient and the new conjugate search direction are
 *
 *   beta = max(0, g . (g - g_prev) / (g_prev . g_prev))
 *   d    = -g + beta * d_prev          (with d = -g on the first step or on a restart)
 *
 * and the parameter vector is moved along d by the step length a line search finds (GLineSearch, with
 * the lengths of lineSearchOptions_()); a starting point for which no trial step is accepted stays
 * in place and begins anew with steepest descent in the next iteration. If that search was the
 * steepest descent at the first length already, the next one would evaluate the same points: the
 * starting point is then not searched again. Nothing can change that, since its values change by a step
 * alone, and what is held follows from them; only a run resumed with another first_step tries once
 * more. A non-positive or
 * numerically unstable denominator triggers an
 * automatic restart (beta = 0), which keeps the method globally convergent.
 *
 * @return Whether a line search evaluated a trial, for any starting point
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel implementing the documented 6-step nonlinear-CG/line-search algorithm per starting point; the steps share loop-carried gradient/direction/scratch state and splitting them would scatter one tightly coupled numeric procedure
bool GConjugateGradientDescent::updateParentIndividuals() {
    bool tried = false;
    // A conjugate direction loses accuracy after about n steps, so restart to steepest descent every
    // n_fp_parms iterations (the classical periodic restart) to keep the nonlinear CG globally
    // convergent. L-BFGS builds no conjugate directions and keeps its history.
    const bool periodic_restart =
        (n_fp_parms_ > 0) && (this->attemptIteration_() % n_fp_parms_ == 0);

    for(std::size_t i = 0; i < settings_.n_starting_points; i++) {
        auto const parm_vec = population().at(i)->internalFpValues(ActivityMode::ADAPTED);

        checkThat(
            not population().at(i)->is_due_for_processing() && not population().at(i)->has_errors(),
            "individual ",
            i,
            " is unprocessed or has errors"
        );

        const double parent_fitness = minOnlyTransformedFitness((*population().at(i)));

        // The conjugate-gradient memory for this starting point lives on its central individual's slot
        // scratch (position i).
        auto &cg_scratch = population().at(i)->scratch();
        this->ensureGradientScratch_(cg_scratch);
        std::span<double> const prev_gradient =
            cg_scratch.metaRecords<double>(AUX_KEY_CGD_PREV_GRADIENT);
        std::span<double> const prev_direction =
            cg_scratch.metaRecords<double>(AUX_KEY_CGD_PREV_DIRECTION);
        auto &prev_length = cg_scratch.metaScalar<double>(AUX_KEY_CGD_PREV_LENGTH);
        if(prev_length == -settings_.first_step) {
            continue; // the same search has failed here
        }

        // 1) Normalised finite-difference (proxy) gradient of this starting point, 0 for the
        //    parameters that are held in this iteration.
        auto const limits = internalFpLimits(*population().at(i), ActivityMode::ADAPTED);
        std::vector<double> gradient = this->computeProxyGradient_(i, parent_fitness);
        const std::vector<bool> held = holdParameters_(cg_scratch, parm_vec, limits, gradient);

        // 2) Build the search direction: the L-BFGS quasi-Newton direction, or the plain
        //    steepest-descent / conjugate-gradient-family direction.
        const bool history_valid = prev_length > 0.;
        std::vector<double> direction =
            (settings_.direction_rule == DirectionRule::LBFGS)
                ? this->lbfgsDirection_(cg_scratch, parm_vec, gradient, history_valid)
                : this->conjugateDirection_(
                      gradient,
                      prev_gradient,
                      prev_direction,
                      history_valid,
                      periodic_restart
                  );

        // 3) The directional derivative grad f . d must be negative for a descent direction. A stale
        //    conjugate direction occasionally fails this; fall back to steepest descent so the line
        //    search has an acceptable direction. A component that leads out of the range of its
        //    parameter moves nothing and does not count.
        for(std::size_t j = 0; j < n_fp_parms_; j++) {
            if(leadsOut(parm_vec[j], limits[j], direction[j])) {
                direction[j] = 0.;
            }
        }
        auto g_dot_d = toDouble(dot(gradient, direction));
        if(not(g_dot_d < 0.) or
           not std::ranges::all_of(direction, [](double d) { return std::isfinite(d); })) {
            g_dot_d = 0.;
            for(std::size_t j = 0; j < n_fp_parms_; j++) {
                direction[j] = -gradient[j];
                g_dot_d += gradient[j] * direction[j]; // == -||g||^2 <= 0
            }
            g_dot_d = toDouble(g_dot_d);
        }

        // 4) Line search along the direction. It takes the lowest of its trials and -- by the Armijo
        //    sufficient-decrease test -- never moves a starting point uphill. The probes are
        //    evaluated through the same consumer the algorithm uses (so they run on the device when
        //    the batch consumer is active). A trial stops at the bounds of its parameters.
        GLineSearchResult lr = GLineSearch::search(
            [&](std::vector<std::vector<double>> points) {
                for(auto &point : points) {
                    stopAtLimits(point, limits);
                }
                return this->evaluateTrials_(i, points);
            },
            parm_vec,
            direction,
            parent_fitness,
            g_dot_d,
            this->lineSearchOptions_(cg_scratch, direction, g_dot_d, limits)
        );
        tried = tried or lr.n_evaluations > 0;

        // 5) Apply the accepted step (the assignment marks the starting point due for evaluation).
        //    A starting point for which no step satisfied Armijo is left in place: it has
        //    effectively converged (zero gradient) or sits where the current direction cannot
        //    improve it. It keeps its result and is not evaluated again, nor are its children.
        if(lr.success) {
            stopAtLimits(lr.x_new, limits);
            population().at(i)->setInternalFpValues(lr.x_new, ActivityMode::ADAPTED);
        }

        // 6) Remember gradient, direction and length for the next step (on the slot's scratch). A
        //    length of 0 (no step) makes the next iteration begin anew. A search without a history
        //    was that new beginning: where it fails, it is not repeated.
        for(std::size_t j = 0; j < n_fp_parms_; j++) {
            prev_gradient[j] = held[j] ? HELD_GRADIENT : gradient[j];
        }
        std::ranges::copy(direction, prev_direction.begin());
        prev_length = lr.success or history_valid ? lr.alpha : -settings_.first_step;
    }
    return tried;
}

/******************************************************************************/
/** @brief The default constructor: registers the halt criteria of the algorithm */
GConjugateGradientDescent::GConjugateGradientDescent() {
    this->registerOwnHaltCriterion_(std::make_shared<GNoDescent>());
}

/******************************************************************************/
/**
 * @brief Reached after an iteration in which no starting point had anything left to try: no direction
 * to descend in, or only the search that has failed there already.
 *
 * Such an iteration evaluates nothing, so the next one would start from the same values and do the same:
 * also a parameter held at its bound is released only by a new value. No limit on evaluations would end
 * the run either. While one starting point still searches, the run goes on for all. A line search that
 * tried steps and accepted none is no end at first: the next one begins anew, with the steepest descent at
 * the first length. If that one fails as well, the starting point is done.
 *
 * An objective whose value changes from call to call could accept a step when the same points are evaluated
 * again. The run ends for it as well: such a step would follow the noise, not a descent.
 *
 * @param cgd The algorithm @return The halt; not set while a starting point can go on
 */
std::optional<Halt> GConjugateGradientDescent::GNoDescent::checkAlgorithm_(
    GConjugateGradientDescent const &cgd,
    HaltContext const & /*now*/
) {
    if(cgd.ended_at_first_step_ != cgd.settings().first_step) {
        return std::nullopt;
    }
    return this->endWithAction(
        "no starting point of the conjugate gradient descent can go on: at each, every "
        "parameter\nhas a slope of 0, a slope that leads out of its range, or no valid "
        "difference quotient,\nor no step along the steepest descent gives a lower value"
    );
}

/******************************************************************************/
/**
 * @brief Decides which parameters are held in this iteration, after the method of the projected gradient
 * (D. P. Bertsekas, "Projected Newton methods for optimization problems with simple constraints",
 * SIAM J. Control and Optimization 20, 1982, eq. 17-19).
 *
 * A parameter is held when it is at a bound and the descent would lead out of the range, or when it
 * has no difference quotient. The others then move as if it were a constant; otherwise it would
 * dictate the direction and the length of every step without moving itself. The decision is made anew
 * in every iteration, so that a parameter leaves its bound as soon as the gradient says so.
 *
 * What is kept of the step before is only of use among the same free parameters: when the set of held
 * ones changed, the descent begins anew, as after a search without a step. A held parameter is kept
 * with the gradient HELD_GRADIENT. Its direction, 0, does not tell it from a free one: the direction is 0
 * also where a free parameter is at its bound and the descent of all together would lead it out.
 *
 * @param cg_scratch The memory of the step before. Its gradient becomes 0 for the held parameters, its
 * length 0 if the set changed @param x The starting point @param limits The limits of its parameters
 * @param gradient The gradient, NaN where there is no quotient; becomes 0 for the held parameters
 * @return Whether each parameter is held
 */
std::vector<bool> GConjugateGradientDescent::holdParameters_(
    Genome::GAuxiliaryStore &cg_scratch,
    const std::vector<double> &x,
    std::vector<Genome::Bounds<double>> const &limits,
    std::vector<double> &gradient
) {
    std::span<double> const prev_gradient =
        cg_scratch.metaRecords<double>(AUX_KEY_CGD_PREV_GRADIENT);
    std::vector<bool> held(x.size(), false);
    for(std::size_t j = 0; j < x.size(); j++) {
        held[j] = std::isnan(gradient[j]) or leadsOut(x[j], limits[j], -gradient[j]);
        const bool was_held = prev_gradient[j] == HELD_GRADIENT;
        if(held[j] != was_held) {
            cg_scratch.metaScalar<double>(AUX_KEY_CGD_PREV_LENGTH) = 0.;
        }
        if(was_held) {
            prev_gradient[j] = 0.;
        }
        if(held[j]) {
            gradient[j] = 0.;
        }
    }
    return held;
}

/******************************************************************************/
/**
 * @brief The options of a line search. The first length to try is
 *
 *  - 1 for an L-BFGS direction built from at least one curvature pair, which has the length of a step,
 *  - otherwise, after a step of length alpha_{k-1}, the length that promises the same first-order
 *    change as that step, alpha_{k-1} (g_{k-1} . d_{k-1}) / (g_k . d_k),
 *  - without a step before, the length that changes the parameter that changes most by
 *    settings_.first_step per mill of its value range
 *
 * (the first two: Nocedal and Wright, "Numerical Optimization", 2nd ed., section 3.5, "Initial step
 * length"). The limits of the length are likewise stated as the size of the step, so that the path of
 * a descent does not depend on the scale of the function value.
 *
 * @param cg_scratch The central slot's scratch store, with the gradient, direction and length of the
 * step before
 * @param direction The search direction @param g_dot_d The directional derivative along it (< 0)
 * @param limits The limits of the parameters @return The options
 */
GLineSearchOptions GConjugateGradientDescent::lineSearchOptions_(
    Genome::GAuxiliaryStore const &cg_scratch,
    const std::vector<double> &direction,
    double g_dot_d,
    std::vector<Genome::Bounds<double>> const &limits
) const {
    double largest = 0.; // the largest component of the direction
    double largest_step = LARGEST_STEP;
    for(std::size_t j = 0; j < direction.size(); j++) {
        largest = std::max(largest, std::abs(direction[j]));
        if(direction[j] != 0. and std::isinf(limits[j].upper)) {
            largest_step = LARGEST_STEP_UNBOUNDED;
        }
    }
    GLineSearchOptions opts;
    opts.alpha_min = SMALLEST_STEP / largest;
    opts.alpha_max = largest_step / largest;

    const auto prev_length = cg_scratch.metaScalar<double>(AUX_KEY_CGD_PREV_LENGTH);
    if(settings_.direction_rule == DirectionRule::LBFGS and
       cg_scratch.metaScalar<std::uint32_t>(AUX_KEY_CGD_LBFGS_COUNT) > 0) {
        opts.alpha_init = 1.;
    }
    else {
        const long double prev_slope =
            dot(cg_scratch.metaRecords<double>(AUX_KEY_CGD_PREV_GRADIENT),
                cg_scratch.metaRecords<double>(AUX_KEY_CGD_PREV_DIRECTION));
        const long double same_change = prev_length * prev_slope / g_dot_d;
        opts.alpha_init =
            static_cast<double>(std::min(same_change, static_cast<long double>(opts.alpha_max)));
    }
    // No step before, or a step before that says nothing about this one
    if(not(opts.alpha_init >= opts.alpha_min)) {
        opts.alpha_init = settings_.first_step / 1000. / largest;
    }
    return opts;
}

/******************************************************************************/
/**
 * @brief Installs the conjugate-gradient / L-BFGS scratch blocks on a central slot's store where they
 * are missing or have another size than the settings ask for. A new run has them from resetCGState(),
 * but the scratch is cleared when a run ends, so a run resumed from a checkpoint written after the end
 * of a run arrives without them, and one resumed with another lbfgs_memory has blocks for another number
 * of pairs. Such a starting point restarts with steepest descent.
 *
 * @param cg_scratch The central slot's scratch store the blocks are installed on
 */
void GConjugateGradientDescent::ensureGradientScratch_(Genome::GAuxiliaryStore &cg_scratch) const {
    if(not cg_scratch.hasAux(AUX_KEY_CGD_PREV_LENGTH) or
       (settings_.direction_rule == DirectionRule::LBFGS and
        (not cg_scratch.hasAux(AUX_KEY_CGD_LBFGS_COUNT) or
         cg_scratch.metaRecords<double>(AUX_KEY_CGD_LBFGS_S).size() !=
             settings_.lbfgs_memory * n_fp_parms_))) {
        installGradientScratch_(cg_scratch);
    }
}

/******************************************************************************/
/**
 * @brief Installs the conjugate-gradient / L-BFGS scratch blocks of one starting point on its central
 * slot's store, zeroed: the previous gradient, direction and step length (0: no step before, so
 * the first step falls back to steepest descent), and in L-BFGS mode the last m (s, y) curvature
 * pairs, the previous parameter vector and the live pair count (0: an empty history).
 *
 * @param cg_scratch The central slot's scratch store the blocks are installed on
 */
void GConjugateGradientDescent::installGradientScratch_(Genome::GAuxiliaryStore &cg_scratch) const {
    using Genome::AuxScope;
    cg_scratch
        .installAuxBlock<double>(AUX_KEY_CGD_PREV_GRADIENT, n_fp_parms_, AuxScope::PER_INDIVIDUAL);
    cg_scratch
        .installAuxBlock<double>(AUX_KEY_CGD_PREV_DIRECTION, n_fp_parms_, AuxScope::PER_INDIVIDUAL);
    cg_scratch.installAuxBlock<double>(AUX_KEY_CGD_PREV_LENGTH, 1, AuxScope::PER_INDIVIDUAL);
    if(settings_.direction_rule == DirectionRule::LBFGS) {
        const std::size_t history_size = settings_.lbfgs_memory * n_fp_parms_;
        cg_scratch
            .installAuxBlock<double>(AUX_KEY_CGD_LBFGS_S, history_size, AuxScope::PER_INDIVIDUAL);
        cg_scratch
            .installAuxBlock<double>(AUX_KEY_CGD_LBFGS_Y, history_size, AuxScope::PER_INDIVIDUAL);
        cg_scratch.installAuxBlock<double>(
            AUX_KEY_CGD_LBFGS_PREV_X,
            n_fp_parms_,
            AuxScope::PER_INDIVIDUAL
        );
        cg_scratch
            .installAuxBlock<std::uint32_t>(AUX_KEY_CGD_LBFGS_COUNT, 1, AuxScope::PER_INDIVIDUAL);
    }
}

/******************************************************************************/
/**
 * @brief Computes the normalised finite-difference (proxy) gradient of one starting point.
 *
 * FORWARD: g_j = (f(x+h_j e_j) - f(x)) / h_j (O(h), one probe). CENTRAL:
 * g_j = (f(x+h_j e_j) - f(x-h_j e_j)) / (2 h_j) (O(h^2), two probes). Both are proper gradients
 * (normalised by the step), so the line search's Armijo test and the conjugate-gradient beta are
 * correctly scaled either way.
 *
 * Near a bound the probes are those of probeStep_(), and the quotient is taken over the distance
 * between them. A value that is not finite, or the worst case an individual without a valid value has,
 * makes no quotient: with central differences the starting point then stands in for that probe,
 * unless the descent leads to its side; otherwise the component is NaN.
 *
 * @param starting_point The index of the starting point whose gradient is computed
 * @param parent_fitness The (minimization-oriented) fitness of that starting point
 * @return The proxy gradient, one component per floating-point parameter, NaN where there is none
 */
// clang-format off
//! [algo-gd-proxy-gradient]
std::vector<double> GConjugateGradientDescent::computeProxyGradient_(
    std::size_t starting_point,
    double parent_fitness
) const {
    // The worst case is the largest double, so that this also covers the infinite values
    const auto valid = [](double f) { return std::abs(f) < std::numeric_limits<double>::max(); };
    std::vector<double> gradient(n_fp_parms_, std::numeric_limits<double>::quiet_NaN());
    const auto &parent = *population().at(starting_point);
    const auto x = parent.internalFpValues(ActivityMode::ADAPTED);
    const auto limits = internalFpLimits(parent, ActivityMode::ADAPTED);
    for(std::size_t j = 0; j < n_fp_parms_; j++) {
        // The value at a probe and its step from x; x itself replaces an invalid central one
        const auto probe = [&](std::size_t p) {
            const double f = minOnlyTransformedFitness(
                *population().at(probePosition_(starting_point, j) + p)
            );
            return valid(f) or not settings_.central_differences
                     ? std::pair{f, probeStep_(x[j], limits[j], p)}
                     : std::pair{parent_fitness, 0.};
        };
        const auto [f_fwd, step_fwd] = probe(0);
        const auto [f_bwd, step_bwd] =
            settings_.central_differences ? probe(1) : std::pair{parent_fitness, 0.};
        const double step = step_fwd - step_bwd; // h, or 2h for central differences
        if(valid(parent_fitness) and valid(f_fwd) and step != 0.) {
            const double quotient = (f_fwd - f_bwd) / step;
            // A central probe that could make no step says that there is no way on its side
            const bool blocked =
                settings_.central_differences and
                ((quotient < 0. and step_fwd == 0.) or (quotient > 0. and step_bwd == 0.));
            gradient[j] = std::isfinite(quotient) and not blocked ? quotient : gradient[j];
        }
    }
    return gradient;
}
//! [algo-gd-proxy-gradient]
// clang-format on

/******************************************************************************/
/**
 * @brief Builds the L-BFGS quasi-Newton direction -H_k g_k, updating the curvature history.
 *
 * L-BFGS (Nocedal & Wright, "Numerical Optimization", 2nd ed., Algorithm 7.4/7.5). The last
 * m (s, y) pairs implicitly define an inverse-Hessian approximation H_k; the direction is
 * -H_k g_k, recovered by the two-loop recursion without ever forming H_k. The history needs no
 * periodic restart: it holds at most m pairs, each of positive curvature.
 *
 * @param cg_scratch The central slot's scratch store holding the (s, y) history
 * @param parm_vec The starting point's current parameter vector
 * @param gradient The current proxy gradient
 * @param history_valid Whether the stored previous gradient/parameters are valid
 * @return The search direction
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel implementing the textbook L-BFGS two-loop recursion (Nocedal & Wright, Algorithm 7.4/7.5); the curvature update and the two loops operate on the same ring-buffer history and splitting them would scatter one numeric algorithm
std::vector<double> GConjugateGradientDescent::lbfgsDirection_(
    Genome::GAuxiliaryStore &cg_scratch,
    const std::vector<double> &parm_vec,
    const std::vector<double> &gradient,
    bool history_valid
) const {
    std::span<double> const s_hist = cg_scratch.metaRecords<double>(AUX_KEY_CGD_LBFGS_S);
    std::span<double> const y_hist = cg_scratch.metaRecords<double>(AUX_KEY_CGD_LBFGS_Y);
    std::span<double> const prev_x = cg_scratch.metaRecords<double>(AUX_KEY_CGD_LBFGS_PREV_X);
    std::span<double> const prev_gradient =
        cg_scratch.metaRecords<double>(AUX_KEY_CGD_PREV_GRADIENT);
    auto &count = cg_scratch.metaScalar<std::uint32_t>(AUX_KEY_CGD_LBFGS_COUNT);
    const std::size_t n = n_fp_parms_;

    // 2a) Curvature update from the previous step (skipped on the first iteration and
    //     after a search without a step, where there is no pair to build). s = x_k - x_{k-1},
    //     y = g_k - g_{k-1}; accept the pair only when s.y > 0 (the curvature condition that keeps
    //     H_k positive definite), otherwise drop it. Newest pair is stored at slot count-1.
    if(history_valid) {
        long double s_dot_y = 0.L;
        for(std::size_t j = 0; j < n; j++) {
            s_dot_y += static_cast<long double>(parm_vec[j] - prev_x[j]) *
                       static_cast<long double>(gradient[j] - prev_gradient[j]);
        }
        if(s_dot_y > std::numeric_limits<long double>::min()) {
            // The curvature history is a fixed-capacity ring laid out in a flat GAuxiliaryStore
            // block, kept bespoke: no common/ facility fits (GSPMCStagingRingT is a lock-free RNG
            // staging ring, unrelated), and the two-loop recursion below wants the pairs in
            // oldest-to-newest order in contiguous memory.
            // Eviction is therefore a shift rather than a modular head index: O(m*n) instead of
            // O(1) per accepted pair. Deliberate -- m is the L-BFGS memory (single digits) and the
            // shift happens at most once per iteration, against a two-loop recursion that is
            // already O(m*n), so a head index would buy nothing and would spread modular
            // arithmetic across both loops and the gamma scaling.
            if(count ==
               settings_.lbfgs_memory) { // ring is full: drop the oldest pair (shift down by one)
                // NOLINTBEGIN(modernize-use-ranges): libstdc++ has no std::ranges::shift_left
                std::shift_left(s_hist.begin(), s_hist.end(), static_cast<std::ptrdiff_t>(n));
                std::shift_left(y_hist.begin(), y_hist.end(), static_cast<std::ptrdiff_t>(n));
                // NOLINTEND(modernize-use-ranges)
                count = static_cast<std::uint32_t>(settings_.lbfgs_memory - 1);
            }
            const std::size_t slot = count * n;
            for(std::size_t j = 0; j < n; j++) {
                s_hist[slot + j] = parm_vec[j] - prev_x[j];
                y_hist[slot + j] = gradient[j] - prev_gradient[j];
            }
            count++;
        }
    }
    else {
        count = 0; // a (re)start clears the curvature history
    }

    // 2b) Two-loop recursion. With no pairs yet this yields plain steepest descent.
    std::vector<double> q(gradient.begin(), gradient.end());
    std::vector<double> rho(count, 0.);
    std::vector<double> alpha(count, 0.);
    // The k-th stored pair (oldest first)
    const auto s_k = [&](std::size_t k) {
        return std::span<const double>(s_hist).subspan(k * n, n);
    };
    const auto y_k = [&](std::size_t k) {
        return std::span<const double>(y_hist).subspan(k * n, n);
    };
    for(std::size_t k = count; k-- > 0;) {
        const std::size_t slot = k * n;
        const long double y_dot_s = dot(y_k(k), s_k(k));
        const long double s_dot_q = dot(s_k(k), q);
        rho[k] = (y_dot_s > std::numeric_limits<long double>::min()) ? toDouble(1.L / y_dot_s) : 0.;
        alpha[k] = toDouble(rho[k] * s_dot_q);
        for(std::size_t j = 0; j < n; j++) {
            q[j] -= alpha[k] * y_hist[slot + j];
        }
    }
    // Initial inverse-Hessian scaling gamma = (s_newest . y_newest) / (y_newest . y_newest);
    // 1 when no pair is available, which makes the direction plain steepest descent.
    double gamma = 1.;
    if(count > 0) {
        const long double s_dot_y = dot(s_k(count - 1), y_k(count - 1));
        const long double y_dot_y = dot(y_k(count - 1), y_k(count - 1));
        if(y_dot_y > std::numeric_limits<long double>::min()) {
            gamma = toDouble(s_dot_y / y_dot_y);
        }
    }
    std::vector<double> r(n, 0.);
    for(std::size_t j = 0; j < n; j++) {
        r[j] = gamma * q[j];
    }
    for(std::size_t k = 0; k < count; k++) {
        const std::size_t slot = k * n;
        const auto beta_k = toDouble(rho[k] * dot(y_k(k), r));
        for(std::size_t j = 0; j < n; j++) {
            r[j] += (alpha[k] - beta_k) * s_hist[slot + j];
        }
    }
    std::vector<double> direction(n, 0.);
    for(std::size_t j = 0; j < n; j++) {
        direction[j] = -r[j]; // -H_k g_k
    }
    // Remember x_k for the next curvature pair (prev_gradient is stored in step 6 as for CG).
    std::ranges::copy(parm_vec, prev_x.begin());
    return direction;
}

/******************************************************************************/
/**
 * @brief Builds the steepest-descent / conjugate-gradient-family search direction.
 *
 * @param gradient The current proxy gradient
 * @param prev_gradient The previous iteration's gradient (scratch-backed)
 * @param prev_direction The previous iteration's search direction (scratch-backed)
 * @param history_valid Whether the previous gradient/direction are valid
 * @param periodic_restart Whether this iteration performs the classical periodic restart
 * @return The search direction
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel computing the conjugate-gradient beta (Powell restart guard, per-variant FR/HS/DY/PR+ formula switch, numerical-stability clamp); the dot-product accumulation, variant switch and stability guard are tightly coupled around one beta value
std::vector<double> GConjugateGradientDescent::conjugateDirection_(
    const std::vector<double> &gradient,
    std::span<const double> prev_gradient,
    std::span<const double> prev_direction,
    bool history_valid,
    bool periodic_restart
) const {
    double beta = 0.;
    const bool want_conjugate = (settings_.direction_rule != DirectionRule::STEEPEST_DESCENT) &&
                                history_valid && not periodic_restart;
    if(want_conjugate) {
        long double g_dot_g = 0.L;         // g_k . g_k
        long double g_dot_gprev = 0.L;     // g_k . g_{k-1}
        long double gprev_dot_gprev = 0.L; // g_{k-1} . g_{k-1}
        long double g_dot_y = 0.L; // g_k . (g_k - g_{k-1})   (Polak-Ribiere / Hestenes-Stiefel num)
        long double d_dot_y = 0.L; // d_{k-1} . (g_k - g_{k-1}) (Hestenes-Stiefel / Dai-Yuan den)
        for(std::size_t j = 0; j < n_fp_parms_; j++) {
            const long double g = gradient[j];
            const long double gp = prev_gradient[j];
            const long double y = g - gp;
            g_dot_g += g * g;
            g_dot_gprev += g * gp;
            gprev_dot_gprev += gp * gp;
            g_dot_y += g * y;
            d_dot_y += static_cast<long double>(prev_direction[j]) * y;
        }

        // Powell restart (Powell, "Restart procedures for the conjugate gradient method", Math.
        // Prog. 12, 1977): restart to steepest descent when successive gradients are insufficiently
        // orthogonal, i.e. |g_k . g_{k-1}| / ||g_k||^2 >= 0.1.
        const bool powell_restart = (g_dot_g > 0.L) && (std::abs(g_dot_gprev) / g_dot_g >= 0.1L);

        // Per-formula numerator / denominator (the conjugate-gradient family differs only here):
        //   PR+ : g.(g-g_prev) / g_prev.g_prev    FR : g.g / g_prev.g_prev
        //   HS+ : g.(g-g_prev) / d_prev.(g-g_prev) DY : g.g / d_prev.(g-g_prev)
        long double num = 0.L;
        long double den = 0.L;
        switch(settings_.direction_rule) {
        case DirectionRule::CONJUGATE_FR:
            num = g_dot_g;
            den = gprev_dot_gprev;
            break;
        case DirectionRule::CONJUGATE_HS:
            num = g_dot_y;
            den = d_dot_y;
            break;
        case DirectionRule::CONJUGATE_DY:
            num = g_dot_g;
            den = d_dot_y;
            break;
        case DirectionRule::CONJUGATE_PR_PLUS:
        default:
            num = g_dot_y;
            den = gprev_dot_gprev;
            break;
        }

        // Numerical-stability guard: the denominator vanishes near convergence (and d.(g-g_prev) can
        // change sign), so divide only when |den| is above the representable floor and large enough
        // relative to the numerator that |beta| stays below a finite cap. The "+" clamp (beta >= 0,
        // i.e. an automatic restart when beta would be negative) keeps every variant globally
        // convergent and matches PR+/HS+.
        constexpr long double BETA_MAX = 1.0e4L;
        if(not powell_restart && std::abs(den) > std::numeric_limits<long double>::min() &&
           std::abs(den) * BETA_MAX > std::abs(num)) {
            const long double beta_cg = num / den;
            beta = (beta_cg > 0.L) ? toDouble(beta_cg) : 0.;
        }
    }

    std::vector<double> direction(n_fp_parms_, 0.);
    for(std::size_t j = 0; j < n_fp_parms_; j++) {
        direction[j] = -gradient[j] + (beta * prev_direction[j]); // beta is 0 without a history
    }
    return direction;
}

/******************************************************************************/
/**
 * @brief Triggers fitness calculation of all individuals through the process consumer.
 */
void GConjugateGradientDescent::evaluatePopulation_() {
    // A conjugate-gradient method needs a complete set of evaluated solutions: a solution without a
    // result ends the algorithm early otherwise (needsEveryValue_()).
    this->workOnPopulation(0, population().size());
}

/******************************************************************************/
/**
 * @brief Does some preparatory work before every start of a run
 *
 * Checks the population -- laid out by
 * initRunState_() or held by the checkpoint of a resumed run -- and records the per-individual population
 * positions.
 */
void GConjugateGradientDescent::init() {
    // To be performed before any other action
    GOptimizationAlgorithmBase::init();

    trials_.clear(); // of an earlier run of this object

    checkThat(
        this->size() == this->configuredPopulationSize(),
        "The population held does not fit the population of the starting points: expected ",
        this->configuredPopulationSize(),
        " individuals, found ",
        this->size()
    );
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: the starting points (the supplied individuals, filled up with
 * randomized clones of the first), the difference-quotient children of each and their conjugate-gradient
 * memory.
 */
void GConjugateGradientDescent::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();
    ended_at_first_step_ = 0.;

    const std::size_t children_per_sp =
        this->configuredPopulationSize() / settings_.n_starting_points - 1;

    // Create the requested number of (randomized) starting points
    this->resizePopulation_(settings_.n_starting_points, SlotFill::RANDOM);

    // Add the difference-quotient children for every starting point
    for(std::size_t i = 0; i < settings_.n_starting_points; i++) {
        for(std::size_t k = 0; k < children_per_sp; k++) {
            this->push_back(population().at(i)->clone());
        }
    }

    resetCGState();
}

/******************************************************************************/
/**
 * @brief (Re-)initialises the per-starting-point conjugate-gradient memory. Called from initRunState_()
 * once n_fp_parms_ is known (it is set in adjustPopulation_, which runs before it). A resumed run
 * goes on with the memory its checkpoint holds in the central slots.
 */
void GConjugateGradientDescent::resetCGState() {
    // The memory of each starting point lives on the OA scratch of its central individual slot
    // (position == starting point).
    for(std::size_t i = 0; i < settings_.n_starting_points; ++i) {
        installGradientScratch_(population().at(i)->scratch());
    }
}

/******************************************************************************/
/**
 * The evaluations the next iteration may request (the look-ahead of the limit on evaluations), an
 * upper bound: the whole population (the starting points and their difference-quotient children)
 * and, after the first iteration, one line search per starting point. A line search begins
 * no round of at most probes_per_round probes once it has spent max_probes, so its last one may exceed
 * that budget by probes_per_round - 1 (GLineSearch::search()).
 *
 * @return An upper bound of the evaluations of the next iteration
 */
std::optional<std::uint64_t> GConjugateGradientDescent::nextIterationEvaluations_() const {
    std::uint64_t bound = this->size();
    if(this->afterFirstIteration()) {
        GLineSearchOptions const opts; // with the numbers of probes of every search
        std::size_t const per_search =
            opts.max_probes + std::max<std::size_t>(1, opts.probes_per_round) - 1;
        bound += static_cast<std::uint64_t>(settings_.n_starting_points * per_search);
    }
    return bound;
}

/******************************************************************************/
/**
 * @brief Determines the sizes of the population and does some error checks. The population is
 * settings_.n_starting_points * (n_fp_parms_ * n_probes + 1) individuals, where n_probes is 1 (forward
 * difference) or 2 (central difference): each starting point plus its perturbed difference-quotient
 * children. initRunState_() lays it out for a new run; a resumed run keeps the population of its
 * checkpoint.
 */
void GConjugateGradientDescent::adjustPopulation_() {
    // Non-empty population + at least one active FP parameter; logs a note for int/bool riders
    // (the shared precondition of the floating-point-only algorithms).
    n_fp_parms_ = this->requireFloatingPointGenome_("Conjugate gradient descent");

    GEM_DEBUG_CHECK(
        std::ranges::all_of(
            population(),
            [this](auto const &p) {
                return p->countFpParameters(ActivityMode::ADAPTED) == n_fp_parms_;
            }
        ),
        "an individual has another number of floating point parameters than the first one"
    );

    // Each starting point needs one perturbed child per probe per direction: 1 (forward difference) or
    // 2 (central difference, forward + backward) probes. Population = starting points + their children.
    const std::size_t children_per_sp = n_fp_parms_ * (settings_.central_differences ? 2 : 1);
    GOptimizationAlgorithmBase::setConfiguredPopulationSize(
        settings_.n_starting_points * (children_per_sp + 1)
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
