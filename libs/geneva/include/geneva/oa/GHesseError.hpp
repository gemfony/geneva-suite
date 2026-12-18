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
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "weft/GArchive.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * Options for the convergence error estimate.
 */
//! [hesse-options]
struct GHesseErrorOptions {
    /**
     * @brief The error definition UP: the increase of the objective that defines one
     * standard deviation. 1.0 for a chi^2-like objective, 0.5 for a
     * negative-log-likelihood (the MINUIT convention).
     */
    double up = 1.;
    /**
     * @brief When true and the dimension is at most max_full_dim, the full Hessian is
     * built and inverted to a covariance matrix, giving correlation-aware (profiled)
     * parameter errors. Otherwise only the cheap diagonal (parameter-fixed) estimate
     * is computed.
     */
    bool full_covariance = false;
    /**
     * @brief The dimension above which a full Hessian is never attempted (it costs
     * O(n^2) evaluations), regardless of full_covariance.
     */
    std::size_t max_full_dim = 64;
    /**
     * @brief When true (and dimension <= max_full_dim), compute MINUIT-style MINOS
     * asymmetric errors: per parameter, the points where the PROFILE of the objective
     * (re-minimised over all other parameters) rises by UP above the minimum. Captures
     * non-parabolic / correlated minima. Opt-in and expensive -- each bound costs
     * repeated re-minimisations.
     */
    bool minos = false;
};
//! [hesse-options]

/******************************************************************************/
/**
 * The result of a convergence error estimate at a minimum, in the coordinates of the points the
 * estimate was given (the algorithm GErrorEstimation hands it on in the user's units).
 */
struct GHesseErrorResult {
    /** @brief Whether a usable estimate was produced (a positive-curvature minimum). */
    bool valid = false;
    /** @brief The error definition UP used. */
    double up = 1.;
    /** @brief The point the estimate was made at (the minimum handed to estimate()). */
    std::vector<double> parameters;
    /** @brief The objective at that point. */
    double f_min = 0.;
    /**
     * @brief Per-parameter one-sigma errors. With full_covariance these are the profiled errors
     * sqrt(UP * 2 * (H^-1)_jj); otherwise the parameter-fixed parabolic errors sqrt(2 * UP / H_jj),
     * which ignore correlations. An entry is 0 for a parameter with non-positive curvature.
     */
    std::vector<double> parameter_errors;
    /** @brief The covariance matrix V = 2 * UP * H^-1 (only filled when full_covariance succeeded). */
    std::vector<std::vector<double>> covariance;
    /** @brief Whether covariance/profiled errors were produced (vs. the diagonal estimate only). */
    bool covariance_valid = false;
    /**
     * @brief A conditioning proxy: the ratio of the largest to the smallest diagonal Hessian entry.
     * A large value flags an ill-conditioned (flat-direction) minimum.
     */
    double condition_number = 0.;
    /**
     * @brief MINOS asymmetric errors. Only meaningful when minos_valid is true: minos_low[j] /
     * minos_high[j] are then the POSITIVE distances from x_min[j] to where the profiled objective rises
     * by UP on the low / high side (both approach the symmetric parameter_errors[j] for a parabolic,
     * uncorrelated minimum). When minos_valid is false these are not a reliable confidence interval and
     * should be ignored (an entry is left 0 for any side/parameter that could not be bracketed).
     */
    std::vector<double> minos_low;
    std::vector<double> minos_high;
    /**
     * @brief Whether usable MINOS asymmetric errors were produced -- true only if EVERY parameter was
     * attempted (positive curvature) AND every attempted bound bracketed the UP crossing on both sides.
     * A single flat/unbracketable direction sets this false; the symmetric parameter_errors then remain
     * the usable fallback.
     */
    bool minos_valid = false;
    /** @brief The number of objective evaluations consumed. */
    std::size_t n_evaluations = 0;
    /**
     * @brief Whether a point the estimate evaluated (a curvature probe or a point of a MINOS profile)
     * is better than the point of the estimate by more than MINIMUM_TOLERANCE: the point is then not
     * the minimum, and the errors are those of the curvature there, not at the minimum
     */
    bool minimum_not_reached = false;
    /** @brief With minimum_not_reached: the best point evaluated (empty otherwise) */
    std::vector<double> better_point;
    /** @brief With minimum_not_reached: the objective there (f_min otherwise) */
    double better_value = 0.;

    /** @brief Two results with equal fields are equal @return Whether they are */
    bool operator==(const GHesseErrorResult &) const = default;
};

/**
 * @brief Writes a result to an archive, or reads it from one (found by argument-dependent lookup)
 * @param ar The archive. @param r The result
 */
template <typename archive_type>
void gem_archive_serialize(archive_type &ar, GHesseErrorResult &r) {
    ar &Gem::Weft::makeNvp("valid", r.valid);
    ar &Gem::Weft::makeNvp("up", r.up);
    ar &Gem::Weft::makeNvp("parameters", r.parameters);
    ar &Gem::Weft::makeNvp("f_min", r.f_min);
    ar &Gem::Weft::makeNvp("parameter_errors", r.parameter_errors);
    ar &Gem::Weft::makeNvp("covariance", r.covariance);
    ar &Gem::Weft::makeNvp("covariance_valid", r.covariance_valid);
    ar &Gem::Weft::makeNvp("condition_number", r.condition_number);
    ar &Gem::Weft::makeNvp("minos_low", r.minos_low);
    ar &Gem::Weft::makeNvp("minos_high", r.minos_high);
    ar &Gem::Weft::makeNvp("minos_valid", r.minos_valid);
    ar &Gem::Weft::makeNvp("n_evaluations", r.n_evaluations);
    ar &Gem::Weft::makeNvp("minimum_not_reached", r.minimum_not_reached);
    ar &Gem::Weft::makeNvp("better_point", r.better_point);
    ar &Gem::Weft::makeNvp("better_value", r.better_value);
}

/******************************************************************************/
/**
 * A reusable, MINUIT-inspired convergence error estimator. Given an objective, a minimum x*, and a
 * per-parameter finite step, it estimates parameter errors from the curvature of the objective:
 *
 *   - the diagonal of the Hessian H_jj = (f(x + h_j e_j) - 2 f(x) + f(x - h_j e_j)) / h_j^2 gives the
 *     cheap, always-affordable parameter-fixed (parabolic) error sigma_j = sqrt(2 * UP / H_jj);
 *   - optionally, for small dimension, the full finite-difference Hessian is inverted to the covariance
 *     matrix V = 2 * UP * H^-1, whose diagonal gives correlation-aware (profiled) errors.
 *
 * UP is the error definition (the increase of the objective defining one standard deviation: 1 for a
 * chi^2-like objective, 0.5 for a negative log-likelihood), exposed exactly as in MINUIT.
 *
 * This is an original, clean-room implementation of the published HESSE *method* (James & Roos,
 * "Minuit -- a system for function minimization and analysis of the parameter errors and
 * correlations", Comp. Phys. Comm. 10, 1975); it does not use or copy any MINUIT/Minuit2 code. The
 * matrix inverse is a self-contained Gauss-Jordan elimination with partial pivoting.
 *
 * The objective is supplied as a batch eval_fn(points) -> values, so the curvature probes are
 * evaluated through whatever consumer the calling algorithm uses (the estimator is consumer-agnostic).
 * The optimization algorithm GErrorEstimation (mnemonic "errors") runs it at the best individual it is
 * given, for example at the end of a chain of algorithms.
 */
// clang-format off
//! [hesse-estimate#1]
class GHesseError {
public:
    /** @brief Evaluates a batch of points; one (min-only) objective value per point. */
    using eval_fn_t =
        std::function<std::vector<double>(const std::vector<std::vector<double>> &)>;
//! [hesse-estimate#1]
    // clang-format on

    /**
     * @brief How much better than the point of the estimate a point it evaluates must be to show
     * that the point is not the minimum: this fraction of the larger of |f_min| and UP. A drop of d
     * below the minimum's value is an offset of about sqrt(2 d / UP) errors, so 1e-6 UP is a
     * thousandth of an error -- below it the errors do not change; the part of |f_min| keeps the
     * rounding of a large objective from counting.
     */
    static constexpr double MINIMUM_TOLERANCE = 1e-6;

    /***************************************************************************/
    /**
     * @brief Estimates the parameter errors at the minimum @p x_min from the curvature of the objective.
     *
     * Computes the cheap diagonal (parameter-fixed) errors always, and the covariance/profiled errors when
     * the dimension is small enough (see GHesseErrorOptions). All curvature probes are evaluated through
     * @p eval_fn, so the estimate runs on whatever consumer the calling algorithm uses.
     */
    //! [hesse-estimate#2]
    static GHesseErrorResult estimate(
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        std::vector<double> const &step_sizes,
        GHesseErrorOptions const &opts = GHesseErrorOptions{}
    );
    //! [hesse-estimate#2]

private:
    /**
     * @brief estimate() phase 1 (always): the diagonal Hessian, parameter-fixed errors, curvature
     * validity and condition number. Fills @p result and the diagonal curvatures @p hessian_diag.
     */
    static void computeDiagonalHessian(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        std::vector<double> const &step_sizes,
        GHesseErrorOptions const &opts,
        std::vector<double> &hessian_diag
    );
    /**
     * @brief estimate() phase 2 (opt-in, low dimension): the off-diagonal Hessian, its inverse ->
     * covariance, and the profiled (correlation-aware) errors.
     */
    static void computeCovariance(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        std::vector<double> const &step_sizes,
        GHesseErrorOptions const &opts,
        std::vector<double> const &hessian_diag
    );
    /** @brief computeCovariance() step 1: the full symmetric Hessian (diagonal + evaluated off-diagonal). */
    [[nodiscard]] static std::vector<std::vector<double>> buildFullHessian(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        std::vector<double> const &step_sizes,
        std::vector<double> const &hessian_diag
    );
    /** @brief computeCovariance() step 2: covariance = 2*UP*H^-1 and the profiled errors from its diagonal. */
    static void fillCovarianceFromHessian(
        GHesseErrorResult &result,
        std::vector<std::vector<double>> const &hessian,
        GHesseErrorOptions const &opts
    );
    /** @brief estimate() phase 3 (opt-in, low dimension): the MINOS asymmetric profiled bounds. */
    static void computeMinos(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        std::vector<double> const &step_sizes,
        GHesseErrorOptions const &opts
    );
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
