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
#include <functional>
#include <string>
#include <string_view>
#include <utility>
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
     * non-parabolic / correlated minima. Implies the full Hessian, whose Newton steps
     * re-minimise the profile. Opt-in and expensive.
     */
    bool minos = false;
    /**
     * @brief The rise of the objective, as a fraction of UP, that the step of each
     * parameter is adapted to: the second difference f(x+h) + f(x-h) - 2 f(x) is measured
     * with a step h for which the rise lies within a factor 4 of this target (at most
     * MAX_STEP_ROUNDS rounds, from the step handed to estimate())
     */
    double step_target = 0.01;
    /**
     * @brief The range of each parameter, in the coordinates of the points (empty: none).
     * No point the estimate evaluates leaves it: a parameter whose probe would is measured
     * one-sided and marked (at_bound), a MINOS bound that reaches it is reported as such.
     */
    std::vector<double> lower;
    /** @brief The upper ends of the ranges, as lower (empty: none) */
    std::vector<double> upper;
    /**
     * @brief When true, the quadratic model is checked: at both ends of each principal axis of the
     * error ellipsoid, where the model predicts f_min + UP, the objective is evaluated (at most 2n
     * evaluations; see GHesseErrorResult::ellipse_axes)
     */
    bool ellipse_check = false;
    /** @brief The largest |rise / UP - 1| at an end of an axis for which the model holds */
    double ellipse_tolerance = 0.1;
    /**
     * @brief The pairs of parameters (indices of the points) whose profile contours are computed;
     * implies the full Hessian, as minos does (see GHesseErrorResult::contours)
     */
    std::vector<std::pair<std::size_t, std::size_t>> contour_pairs;
    /** @brief The levels of the contours, as multiples of UP */
    std::vector<double> contour_levels{1.};
    /** @brief The points of each contour (rays from the minimum) */
    std::size_t contour_points = 36;
};
//! [hesse-options]

/******************************************************************************/
/**
 * @brief How the search for the crossing of a profile with its level ended: one side of a MINOS
 * interval (level f_min + UP), or one point of a contour (GHesseErrorResult::contours)
 */
enum class MinosStatus : std::uint8_t {
    NOT_COMPUTED = 0, ///< not asked for, or no covariance to start from
    CROSSED = 1,      ///< the profile crosses its level: the bound (the point) is valid
    AT_LIMIT = 2, ///< a range ends before the crossing: the bound (the point) is at the range's end
    /**
     * the profile does not reach its level within the search, or the objective has no value (an
     * invalid candidate, the worst case, an infinity or NaN) before it does
     */
    NOT_BRACKETED = 3,
    NOT_CONVERGED = 4 ///< a point of the profile could not be re-minimised to its tolerance
};

/** @brief The names of the MINOS states, as a result file holds them */
constexpr auto gem_enum_names(MinosStatus) {
    return std::to_array<std::pair<MinosStatus, std::string_view>>(
        {{MinosStatus::NOT_COMPUTED, "NOT_COMPUTED"},
         {MinosStatus::CROSSED, "CROSSED"},
         {MinosStatus::AT_LIMIT, "AT_LIMIT"},
         {MinosStatus::NOT_BRACKETED, "NOT_BRACKETED"},
         {MinosStatus::NOT_CONVERGED, "NOT_CONVERGED"}}
    );
}

/******************************************************************************/
/**
 * @brief How one end of an axis of the ellipse check ended
 */
enum class EllipseEndStatus : std::uint8_t {
    NOT_COMPUTED = 0, ///< not asked for, or the axis has no length (no positive curvature)
    MEASURED = 1,     ///< the objective was evaluated there
    OUT_OF_RANGE = 2  ///< the end lies outside the range of a parameter: not evaluated
};

/** @brief The names of the states of an end of an axis, as a result file holds them */
constexpr auto gem_enum_names(EllipseEndStatus) {
    return std::to_array<std::pair<EllipseEndStatus, std::string_view>>(
        {{EllipseEndStatus::NOT_COMPUTED, "NOT_COMPUTED"},
         {EllipseEndStatus::MEASURED, "MEASURED"},
         {EllipseEndStatus::OUT_OF_RANGE, "OUT_OF_RANGE"}}
    );
}

/**
 * @brief One axis of the ellipse check: the step from the minimum to its end on the + side (the
 * - end is the opposite step), and at both ends the rise of the objective over f_min in units of UP,
 * which the quadratic model predicts to be 1
 */
struct EllipseAxis {
    std::vector<double> displacement; ///< From the minimum to the + end
    double rise_low = 0.;             ///< (f - f_min) / UP at the - end (when MEASURED)
    double rise_high = 0.;            ///< (f - f_min) / UP at the + end (when MEASURED)
    EllipseEndStatus status_low = EllipseEndStatus::NOT_COMPUTED;  ///< How the - end ended
    EllipseEndStatus status_high = EllipseEndStatus::NOT_COMPUTED; ///< How the + end ended

    /** @brief Two axes with equal fields are equal @return Whether they are */
    bool operator==(const EllipseAxis &) const = default;
};

/**
 * @brief Writes an axis to an archive, or reads it from one (found by argument-dependent lookup)
 * @param ar The archive. @param a The axis
 */
template <typename archive_type>
void gem_archive_serialize(archive_type &ar, EllipseAxis &a) {
    ar &Gem::Weft::makeNvp("displacement", a.displacement);
    ar &Gem::Weft::makeNvp("rise_low", a.rise_low);
    ar &Gem::Weft::makeNvp("rise_high", a.rise_high);
    ar &Gem::Weft::makeNvp("status_low", a.status_low);
    ar &Gem::Weft::makeNvp("status_high", a.status_high);
}

/**
 * @brief The profile contour of two parameters at one level: the points where the objective,
 * minimized over all other parameters, reaches f_min + level UP, ordered by their angle around the
 * minimum and closed (the last point is the first one again)
 */
struct ParameterContour {
    std::size_t first = 0;             ///< The index of the parameter of the first coordinate
    std::size_t second = 0;            ///< The index of the parameter of the second coordinate
    double level = 1.;                 ///< The level, a multiple of UP
    std::vector<double> first_values;  ///< The first coordinate of each point (NaN: not found)
    std::vector<double> second_values; ///< The second coordinate of each point (NaN: not found)
    /** @brief How each point ended (AT_LIMIT: the contour is cut at a range's end there) */
    std::vector<MinosStatus> status;
    /**
     * @brief For each point found: the indices of the parameters beside the pair that are at an end of
     * their range there. The contour is that of the objective within the ranges, no ellipse
     */
    std::vector<std::vector<std::size_t>> others_at_bound;

    /** @brief Two contours with equal fields are equal @return Whether they are */
    bool operator==(const ParameterContour &) const = default;
};

/**
 * @brief Writes a contour to an archive, or reads it from one (found by argument-dependent lookup)
 * @param ar The archive. @param c The contour
 */
template <typename archive_type>
void gem_archive_serialize(archive_type &ar, ParameterContour &c) {
    ar &Gem::Weft::makeNvp("first", c.first);
    ar &Gem::Weft::makeNvp("second", c.second);
    ar &Gem::Weft::makeNvp("level", c.level);
    ar &Gem::Weft::makeNvp("first_values", c.first_values);
    ar &Gem::Weft::makeNvp("second_values", c.second_values);
    ar &Gem::Weft::makeNvp("status", c.status);
    ar &Gem::Weft::makeNvp("others_at_bound", c.others_at_bound);
}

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
    /**
     * @brief The objective at that point; in the result of a maximization the largest value found, and
     * with minimum_not_reached not yet the best one
     */
    double f_min = 0.;
    /**
     * @brief Per-parameter one-sigma errors. With full_covariance these are the profiled errors
     * sqrt(UP * 2 * (H^-1)_jj); otherwise the parameter-fixed parabolic errors sqrt(2 * UP / H_jj),
     * which ignore correlations. An entry is 0 for a parameter with non-positive curvature, or
     * whose curvature could not be measured (problem names it).
     */
    std::vector<double> parameter_errors;
    /** @brief The covariance matrix V = 2 * UP * H^-1 (only filled when full_covariance succeeded). */
    std::vector<std::vector<double>> covariance;
    /** @brief Whether covariance/profiled errors were produced (vs. the diagonal estimate only). */
    bool covariance_valid = false;
    /**
     * @brief With a full Hessian (condition_from_eigenvalues): the ratio of its largest to its
     * smallest eigenvalue, 0 if it is not positive definite. Otherwise the ratio of the largest to the
     * smallest positive diagonal entry, a proxy that does not see correlations. A large value flags a
     * flat direction.
     */
    double condition_number = 0.;
    /** @brief Whether condition_number comes from the eigenvalues of the full Hessian */
    bool condition_from_eigenvalues = false;
    /**
     * @brief Why the covariance (or the whole estimate) is not valid, in words: a Hessian that is
     * not positive definite (a saddle) or singular (a flat direction), or a parameter or a pair whose
     * curvature could not be measured since the objective has no valid value beside the point; empty if
     * nothing is wrong. A parameter without any curvature is named
     */
    std::string problem;
    /**
     * @brief Per parameter: with the step its curvature was measured with a probe of a central second
     * difference would have left the range, so the difference was taken one-sided. Its minimum may lie
     * at or beyond the bound, where an error is no confidence interval. A parameter without a
     * measurement, one the objective does not depend on for example, is not marked.
     */
    std::vector<bool> at_bound;
    /**
     * @brief MINOS asymmetric errors. Only meaningful when minos_valid is true: minos_error_low[j]
     * / minos_error_high[j] are then the POSITIVE distances from x_min[j] to where the profiled
     * objective rises by UP on the low / high side (both approach the symmetric parameter_errors[j]
     * for a parabolic, uncorrelated minimum). When minos_valid is false these are not a reliable
     * confidence interval and should be ignored (an entry is left 0 for any side/parameter that
     * could not be bracketed).
     */
    std::vector<double> minos_error_low;
    std::vector<double> minos_error_high;
    /** @brief Per parameter: how the low side of its MINOS interval ended */
    std::vector<MinosStatus> minos_low_status;
    /** @brief Per parameter: how the high side of its MINOS interval ended */
    std::vector<MinosStatus> minos_high_status;
    /**
     * @brief Per parameter: the indices of the other parameters that are at an end of their range where the
     * low side of its MINOS interval ended. The side is valid: it is the profile within the ranges,
     * which rises faster than one without them, so that the symmetric error of the parameter
     * (parameter_errors), which knows no ranges, does not describe it
     */
    std::vector<std::vector<std::size_t>> minos_low_others_at_bound;
    /** @brief Per parameter: the same for the high side of its MINOS interval */
    std::vector<std::vector<std::size_t>> minos_high_others_at_bound;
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
    /**
     * @brief Whether the objective is maximized: f_min and better_value are then the user's
     * (maximized) values, the estimate was made on their negation (set by GErrorEstimation)
     */
    bool maximized = false;
    /**
     * @brief With ellipse_check: the axes of the error ellipsoid, from the longest -- the
     * eigenvectors of the Hessian with a valid covariance, else the parameter axes with the
     * parameter-fixed errors (empty: not checked)
     */
    std::vector<EllipseAxis> ellipse_axes;
    /** @brief Whether the axes are those of the covariance (else the parameter axes) */
    bool ellipse_from_covariance = false;
    /** @brief The largest |rise - 1| over the measured ends of the axes */
    double ellipse_max_deviation = 0.;
    /**
     * @brief Whether the quadratic model holds: at least one end measured, and every measured end
     * within the tolerance. When false, the errors are not to be trusted: MINOS and the contours
     * measure the objective itself
     */
    bool ellipse_holds = false;
    /** @brief The profile contours, per pair in the order given, per level within a pair */
    std::vector<ParameterContour> contours;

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
    ar &Gem::Weft::makeNvp("minos_error_low", r.minos_error_low);
    ar &Gem::Weft::makeNvp("minos_error_high", r.minos_error_high);
    ar &Gem::Weft::makeNvp("minos_valid", r.minos_valid);
    ar &Gem::Weft::makeNvp("n_evaluations", r.n_evaluations);
    ar &Gem::Weft::makeNvp("minimum_not_reached", r.minimum_not_reached);
    ar &Gem::Weft::makeNvp("better_point", r.better_point);
    ar &Gem::Weft::makeNvp("better_value", r.better_value);
    ar &Gem::Weft::makeNvp("condition_from_eigenvalues", r.condition_from_eigenvalues);
    ar &Gem::Weft::makeNvp("problem", r.problem);
    ar &Gem::Weft::makeNvp("at_bound", r.at_bound);
    ar &Gem::Weft::makeNvp("minos_low_status", r.minos_low_status);
    ar &Gem::Weft::makeNvp("minos_high_status", r.minos_high_status);
    ar &Gem::Weft::makeNvp("minos_low_others_at_bound", r.minos_low_others_at_bound);
    ar &Gem::Weft::makeNvp("minos_high_others_at_bound", r.minos_high_others_at_bound);
    ar &Gem::Weft::makeNvp("maximized", r.maximized);
    ar &Gem::Weft::makeNvp("ellipse_axes", r.ellipse_axes);
    ar &Gem::Weft::makeNvp("ellipse_from_covariance", r.ellipse_from_covariance);
    ar &Gem::Weft::makeNvp("ellipse_max_deviation", r.ellipse_max_deviation);
    ar &Gem::Weft::makeNvp("ellipse_holds", r.ellipse_holds);
    ar &Gem::Weft::makeNvp("contours", r.contours);
}

/******************************************************************************/
/**
 * A reusable, MINUIT-inspired convergence error estimator. Given an objective, a minimum x*, and a
 * per-parameter finite step, it estimates parameter errors from the curvature of the objective:
 *
 *   - the diagonal of the Hessian H_jj = (f(x + h_j e_j) - 2 f(x) + f(x - h_j e_j)) / h_j^2 gives the
 *     cheap, always-affordable parameter-fixed (parabolic) error sigma_j = sqrt(2 * UP / H_jj);
 *   - optionally, for small dimension, the full finite-difference Hessian is inverted to the covariance
 *     matrix V = 2 * UP * H^-1, whose diagonal gives correlation-aware (profiled) errors;
 *   - optionally, the MINOS bounds, the check of the quadratic model at the ends of the axes of the
 *     error ellipsoid, and the profile contours of pairs of parameters (MINUIT's MNCONTOUR), all of
 *     which evaluate the objective itself away from the minimum.
 *
 * One rule holds for every curvature: a difference of values of the objective is a measurement if the
 * objective has a value at each of its points and a curvature shows above their rounding
 * (ROUNDING_FACTOR machine epsilons of the largest of them). Steps that give no measurement are changed,
 * the last measurement stands, and a parameter or pair without one is named, never taken for one with
 * the curvature 0. On the diagonal the rise itself has to lie above the rounding; in a pair the largest
 * rise the two curvatures allow has to, since the mixed curvature of independent parameters is 0.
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
     * that the point is not the minimum: this fraction of UP, plus the rounding of the objective
     * (ROUNDING_FACTOR machine epsilons of |f_min|). A profile that falls by d below the point is an
     * offset of about sqrt(d / UP) errors, a probe at a step of a tenth of an error that falls by d an
     * offset of about 5 d / UP errors: 1e-3 UP flags a point a few hundredths of an error off.
     */
    static constexpr double MINIMUM_TOLERANCE = 1e-3;
    /**
     * @brief The machine epsilons of a value that the rounding of the objective may move it by. The
     * rounding of its last operation alone is half of one, so that a difference just above this limit
     * is known to a few percent.
     */
    static constexpr double ROUNDING_FACTOR = 64.;
    /// The rounds of the step adaption of the diagonal at most (GHesseErrorOptions::step_target)
    static constexpr std::size_t MAX_STEP_ROUNDS = 6;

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
     * @brief estimate() phase 1 (always): the diagonal Hessian with adapted steps, the
     * parameter-fixed errors, the curvature validity and the diagonal condition number
     */
    static void computeDiagonalHessian(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        GHesseErrorOptions const &opts,
        std::vector<double> &steps,
        std::vector<double> &hessian_diag
    );
    /**
     * @brief estimate() phase 2 (opt-in, low dimension): the full Hessian, its eigenvalues, and for a
     * positive definite one the covariance and the profiled errors
     * @return The full Hessian
     */
    static std::vector<std::vector<double>> computeCovariance(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        GHesseErrorOptions const &opts,
        std::vector<double> const &steps,
        std::vector<double> const &hessian_diag
    );
    /**
     * @brief estimate() phase 3 (opt-in): the check of the quadratic model at the ends of the axes of
     * the error ellipsoid
     */
    static void checkEllipse(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        GHesseErrorOptions const &opts,
        std::vector<std::vector<double>> const &hessian
    );
    /** @brief estimate() phase 4 (opt-in, low dimension): the MINOS bounds */
    static void computeMinos(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        GHesseErrorOptions const &opts,
        std::vector<double> const &steps,
        std::vector<std::vector<double>> const &hessian
    );
    /** @brief estimate() phase 5 (opt-in, low dimension): the profile contours */
    static void computeContours(
        GHesseErrorResult &result,
        eval_fn_t const &eval_fn,
        std::vector<double> const &x_min,
        double f_min,
        GHesseErrorOptions const &opts,
        std::vector<double> const &steps,
        std::vector<std::vector<double>> const &hessian
    );
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
