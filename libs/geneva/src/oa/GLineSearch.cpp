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

#include "geneva/oa/GLineSearch.hpp"

#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <utility>

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {

/**
 * @brief Computes the trial point x0 + alpha*dir.
 *
 * @param x0 The base point (origin of the line search)
 * @param dir The search direction; must have the same dimension as x0
 * @param alpha The step length scaling the direction
 * @return A new parameter vector equal to x0 + alpha*dir
 */
std::vector<double>
stepPoint(std::vector<double> const &x0, std::vector<double> const &dir, double alpha) {
    std::vector<double> point(x0.size());
    for(std::size_t i = 0; i < x0.size(); ++i) {
        point[i] = x0[i] + (alpha * dir[i]);
    }
    return point;
}

/**
 * @brief Appends a geometric series of trial step lengths to a round, up to the size of a round. The
 * series ends below the smallest length and with the largest one of the options
 * @param round The lengths of the round @param first The first length of the series
 * @param ratio The factor from one length to the next @param opts The options
 */
void appendSeries(
    std::vector<double> &round,
    double first,
    double ratio,
    GLineSearchOptions const &opts
) {
    double alpha = std::min(first, opts.alpha_max);
    while(round.size() < std::max<std::size_t>(1, opts.probes_per_round) and
          alpha >= opts.alpha_min and (round.empty() or alpha != round.back())) {
        round.push_back(alpha);
        alpha = std::min(alpha * ratio, opts.alpha_max);
    }
}

/**
 * @brief The lengths of the first round: one above the expected one, where there is room for it, the
 * expected one, and shorter ones
 * @param opts The options @return The lengths
 */
std::vector<double> firstRound(GLineSearchOptions const &opts) {
    const double expected = std::min(opts.alpha_init, opts.alpha_max);
    std::vector<double> round;
    if(opts.probes_per_round > 1 and expected < opts.alpha_max) {
        round.push_back(std::min(expected / opts.backtrack, opts.alpha_max));
    }
    appendSeries(round, expected, opts.backtrack, opts);
    return round;
}

/**
 * @brief The lengths of the next round: shorter ones while no trial passed, longer ones while the
 * longest trial is the best
 * @param result The best trial so far @param tried 0 and the lengths evaluated so far
 * @param opts The options @return The lengths, none if the best trial lies between two others
 */
std::vector<double> nextRound(
    GLineSearchResult const &result,
    std::vector<double> const &tried,
    GLineSearchOptions const &opts
) {
    std::vector<double> round;
    const auto [shortest, longest] = std::ranges::minmax(tried | std::views::drop(1));
    if(not result.success) {
        appendSeries(round, shortest * opts.backtrack, opts.backtrack, opts);
    }
    else if(result.alpha == longest and longest < opts.alpha_max) {
        appendSeries(round, longest / opts.backtrack, 1. / opts.backtrack, opts);
    }
    return round;
}

/**
 * @brief The minimum of the parabola through the value and the slope at x0 and the value at the best
 * trial (Nocedal and Wright, eq. 3.58), which improves on the coarse series of lengths
 * @param result The best trial, which passed @param tried 0 and the lengths evaluated so far
 * @param f0 The value at x0 @param g0_dot_dir The slope at x0 @param opts The options
 * @return The length, none if it does not lie between the neighbours of the best trial
 */
std::vector<double> lastRound(
    GLineSearchResult const &result,
    std::vector<double> tried,
    double f0,
    double g0_dot_dir,
    GLineSearchOptions const &opts
) {
    std::ranges::sort(tried);
    const auto best = std::ranges::find(tried, result.alpha);
    const double upper = std::next(best) == tried.end() ? opts.alpha_max : *std::next(best);
    const double change = g0_dot_dir * result.alpha; // what the slope alone would give
    const double vertex = -change * result.alpha / (2. * (result.f_new - f0 - change));
    if(vertex > *std::prev(best) and vertex < upper and vertex != result.alpha) {
        return {vertex};
    }
    return {};
}

} /* anonymous namespace */

/******************************************************************************/
/**
 * @brief Searches a step length along a direction in rounds of trials, each evaluated as one batch;
 * the class description says which lengths a round holds. Of all trials that satisfy the Armijo
 * condition the one with the lowest value is taken.
 *
 * @param eval_fn Callback that evaluates a batch of candidate points and returns one fitness per point,
 *                in the same order (the single courtier round per probe group)
 * @param x0 The current (base) point from which the search starts
 * @param dir The search direction (must be a descent direction, i.e. @p g0_dot_dir < 0).
 * @param f0 The objective value at x0 (used as the reference for the Armijo test)
 * @param g0_dot_dir The directional derivative at x0 along dir; must be strictly negative for a descent
 *                   direction, otherwise the search reports failure immediately
 * @param opts The line-search tuning options (expected, smallest and largest step length, ratio of
 *             neighbouring lengths, probe budget, probes per round, Armijo constant c1)
 * @return The chosen step, the new point and its value, the number of evaluations, and whether the
 *   Armijo condition was met. On failure (non-descent direction or budget exhausted) the
 *   result carries x0 / f0 with success == false, so the caller can restart to steepest
 *   descent or stop.
 */
GLineSearchResult GLineSearch::search(
    eval_fn_t const &eval_fn,
    std::vector<double> const &x0,
    std::vector<double> const &dir,
    double f0,
    double g0_dot_dir,
    GLineSearchOptions const &opts
) {
    GLineSearchResult result;
    result.x_new = x0;
    result.f_new = f0;

    // A descent direction has a strictly negative directional derivative. If it is not negative (a bad
    // search direction, e.g. a stale conjugate direction), the Armijo test can never accept a positive
    // step, so we report failure at once and let the caller restart to steepest descent.
    if(not(g0_dot_dir < 0.)) {
        return result; // success == false
    }

    std::vector<double> tried{0.}; // the lengths evaluated so far, and x0 itself
    // ONE batched evaluation -- the single courtier round of a group of trials
    const auto evaluate = [&](std::vector<double> const &lengths) {
        if(lengths.empty()) {
            return;
        }
        std::vector<std::vector<double>> points;
        points.reserve(lengths.size());
        for(const double alpha : lengths) {
            points.push_back(stepPoint(x0, dir, alpha));
        }
        const std::vector<double> values = eval_fn(points);
        if(values.size() != points.size()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "The evaluation function returned " << values.size() << " values for "
                << points.size() << " points." << '\n'
            );
        }
        result.n_evaluations += points.size();
        for(std::size_t j = 0; j < lengths.size(); ++j) {
            tried.push_back(lengths[j]);
            // Before the first success f_new is f0: a trial must be lower than the start also where
            // rounding makes the Armijo limit equal to f0
            if(values[j] <= f0 + (opts.c1 * lengths[j] * g0_dot_dir) and values[j] < result.f_new) {
                result.alpha = lengths[j];
                result.x_new = std::move(points[j]);
                result.f_new = values[j];
                result.success = true;
            }
        }
    };

    std::vector<double> round = firstRound(opts);
    while(not round.empty() and result.n_evaluations < opts.max_probes) {
        evaluate(round);
        round = nextRound(result, tried, opts);
    }
    if(result.success and result.n_evaluations < opts.max_probes) {
        evaluate(lastRound(result, tried, f0, g0_dot_dir, opts));
    }
    return result;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
