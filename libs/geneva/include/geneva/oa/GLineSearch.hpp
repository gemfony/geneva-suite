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
#include <functional>
#include <limits>
#include <vector>

// Boost headers go here

// Geneva headers go here

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * Options of the line search: the trial step lengths it evaluates, which it accepts and when it ends.
 */
//! [algo-gd-linesearch-options]
struct GLineSearchOptions {
    /** @brief Armijo sufficient-decrease constant c1, 0 < c1 < 1 (typically 1e-4). */
    double c1 = 1.e-4;
    /** @brief The expected step length: the first round tries it, a longer one and shorter ones. */
    double alpha_init = 1.;
    /** @brief The ratio of a trial step length to the next longer one, 0 < backtrack < 1. */
    double backtrack = 0.25;
    /** @brief k: the number of trial step lengths evaluated in one batch (>= 1). */
    std::size_t probes_per_round = 4;
    /** @brief No round begins once this many trials were evaluated. */
    std::size_t max_probes = 40;
    /** @brief The smallest step length still worth trying. */
    double alpha_min = 1.e-12;
    /** @brief The largest step length that is tried. */
    double alpha_max = std::numeric_limits<double>::infinity();
};
//! [algo-gd-linesearch-options]

/******************************************************************************/
/**
 * The outcome of a line search along a direction.
 */
struct GLineSearchResult {
    /** @brief The accepted step length (0 if none was accepted). */
    double alpha = 0.;
    /** @brief x0 + alpha * dir (equal to x0 on failure). */
    std::vector<double> x_new;
    /** @brief The objective value at x_new. */
    double f_new = 0.;
    /** @brief The number of objective evaluations consumed. */
    std::size_t n_evaluations = 0;
    /** @brief Whether an Armijo-acceptable step was found within budget. */
    bool success = false;
};

/******************************************************************************/
/**
 * A reusable line search for descent methods, whose acceptance needs no derivative at the trial
 * points. Given a base point x0, a search direction dir and the directional derivative
 *
 *     g0_dot_dir = grad f(x0) . dir   (which MUST be negative for a descent direction),
 *
 * it finds a step length alpha that sufficiently decreases phi(alpha) = f(x0 + alpha*dir) under the
 * Armijo sufficient-decrease condition (Armijo, "Minimization of functions having Lipschitz continuous
 * first partial derivatives", Pacific J. Math. 16, 1966):
 *
 *     f(x0 + alpha*dir) <= f(x0) + c1 * alpha * g0_dot_dir.
 *
 * and it must be lower than f(x0) itself, which the condition no longer ensures where the decrease it
 * asks for is lost in the rounding of f(x0).
 *
 * The search evaluates its trials in rounds of up to `probes_per_round` step lengths, one batch per
 * round, and takes the trial with the LOWEST value among all that satisfy Armijo:
 *
 *  - The first round holds a geometric series of lengths around the expected one, `alpha_init`: one
 *    longer, `alpha_init` itself, and shorter ones, each `backtrack` times the one before.
 *  - If no trial passes, the next round goes on with shorter lengths (backtracking); if the longest
 *    trial is the best one, it goes on with longer lengths, up to `alpha_max`.
 *  - Then a last round evaluates one length more: the minimum of the parabola through the value and
 *    the slope at x0 and the value at the best trial, if it lies between the neighbours of that trial
 *    (Nocedal and Wright, "Numerical Optimization", 2nd ed., eq. 3.58). It is taken if it is lower.
 *
 * Conjugate directions need such a step close to the minimum along the line: they presume that the
 * gradient at the new point is orthogonal to the direction just searched.
 *
 * The objective is supplied as eval_fn(points) -> values, evaluating a batch of points in a single
 * call, so that it can be wired to the process consumer of an optimization algorithm and runs on
 * whatever consumer the algorithm uses (serial, multi-threaded, GPU or networked).
 *
 * The class is a transient numeric helper: it holds no optimization state and is NOT a registered
 * optimization algorithm. It is intended for reuse by any descent-style algorithm (conjugate gradient
 * descent today; others later). The mathematics is standard, published and unencumbered, and the
 * implementation is original to Geneva.
 */
class GLineSearch {
public:
    /** @brief Evaluates a batch of points and returns one (min-only) objective value per point. */
    using eval_fn_t = std::function<std::vector<double>(const std::vector<std::vector<double>> &)>;

    /***************************************************************************/
    /**
     * @brief Searches a step length along @p dir starting at @p x0.
     */
    static GLineSearchResult search(
        eval_fn_t const &eval_fn,
        std::vector<double> const &x0,
        std::vector<double> const &dir,
        double f0,
        double g0_dot_dir,
        GLineSearchOptions const &opts = GLineSearchOptions{}
    );
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
