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

#include "geneva/oa/GHesseError.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {

using Matrix = std::vector<std::vector<double>>;

/// The eigenvalues of a Hessian below this fraction of the largest count as zero (a flat direction)
constexpr double FLAT_FRACTION = 1e-8;
/// A profile is re-minimised until its predicted further decrease is below this fraction of UP
constexpr double PROFILE_TOLERANCE = 1e-7;
/**
 * A point of a profile where no step along the Newton direction decreases the objective any more is a
 * minimum if the predicted decrease is below this fraction of UP: then the finite differences of the
 * gradient, not the point, limit the descent, and the profile is at most this far above its minimum
 * (a MINOS bound moves by less than a ten-thousandth of an error)
 */
constexpr double PROFILE_ACCEPTANCE = 1e-4;
/// The steps of the profile's gradient, as a fraction of the steps of the curvature
constexpr double GRADIENT_STEP_FRACTION = 0.1;
/// The Newton iterations of one point of a profile at most
constexpr std::size_t MAX_PROFILE_ITERATIONS = 50;
/// The expansions of a MINOS bracket at most, each by EXPANSION
constexpr std::size_t MAX_EXPANSIONS = 25;
constexpr double EXPANSION = 1.6;
/// The bisections of a MINOS bound at most
constexpr std::size_t MAX_BISECTIONS = 60;

/**
 * @brief Returns x with x[idx] += delta (a single-coordinate perturbation).
 *
 * @param x The base parameter vector (taken by value and modified in place)
 * @param idx The index of the coordinate to perturb
 * @param delta The signed amount added to the selected coordinate
 * @return A copy of x with the single coordinate idx shifted by delta
 */
std::vector<double> perturb1(std::vector<double> x, std::size_t idx, double delta) {
    x[idx] += delta;
    return x;
}

/**
 * @brief Returns x with x[i] += di and x[j] += dj (a two-coordinate perturbation).
 *
 * @param x The base parameter vector (taken by value and modified in place)
 * @param i The index of the first coordinate to perturb
 * @param di The signed amount added to coordinate i
 * @param j The index of the second coordinate to perturb
 * @param dj The signed amount added to coordinate j
 * @return A copy of x with coordinates i and j shifted by di and dj respectively
 */
std::vector<double>
perturb2(std::vector<double> x, std::size_t i, double di, std::size_t j, double dj) {
    x[i] += di;
    x[j] += dj;
    return x;
}

/**
 * @brief The range of each parameter: the options' ends, or none (an infinite one)
 */
struct Ranges {
    std::vector<double> lower; ///< The lower ends
    std::vector<double> upper; ///< The upper ends

    /**
     * @brief Whether x lies in the range of parameter j
     * @param j The parameter @param x The value @return Whether it does
     */
    [[nodiscard]] bool contains(std::size_t j, double x) const {
        return x >= lower[j] && x <= upper[j];
    }
    /**
     * @brief x clamped into the range of parameter j
     * @param j The parameter @param x The value @return The value in the range
     */
    [[nodiscard]] double clamp(std::size_t j, double x) const {
        return std::clamp(x, lower[j], upper[j]);
    }
};

/**
 * @brief The ranges of the options for n parameters (none where the options give none)
 * @param opts The options @param n The number of parameters
 * @return The ranges, or nothing if the options give ranges of another length
 */
std::optional<Ranges> rangesOf(GHesseErrorOptions const &opts, std::size_t n) {
    constexpr double INF = std::numeric_limits<double>::infinity();
    Ranges r{.lower = opts.lower, .upper = opts.upper};
    if(r.lower.empty()) {
        r.lower.assign(n, -INF);
    }
    if(r.upper.empty()) {
        r.upper.assign(n, INF);
    }
    if(r.lower.size() != n || r.upper.size() != n) {
        return std::nullopt;
    }
    return r;
}

/**
 * @brief How a parameter's second difference is taken: central (sign 0) or one-sided towards sign
 * (+1 or -1) with points at h and 2h, with the step h
 */
struct Stencil {
    int sign = 0;  ///< 0: central; else the side of a one-sided difference
    double h = 0.; ///< The step
};

/**
 * @brief The stencil of parameter j at x for a wished step: central if x +- h lies in the range, else
 * one-sided towards the side with room for 2h, else one-sided with the step shrunk to half the room
 * of the larger side
 * @param r The ranges @param j The parameter @param x The value @param h The wished step
 * @return The stencil (step 0 if the range has no room at all)
 */
Stencil stencilOf(Ranges const &r, std::size_t j, double x, double h) {
    if(r.contains(j, x + h) && r.contains(j, x - h)) {
        return {.sign = 0, .h = h};
    }
    const double room_up = r.upper[j] - x;
    const double room_down = x - r.lower[j];
    const int sign = room_up >= room_down ? 1 : -1;
    const double room = std::max(room_up, room_down);
    return {.sign = sign, .h = std::min(h, room / 2.)};
}

/**
 * @brief Inverts a symmetric matrix by Gauss-Jordan elimination with partial pivoting. Original,
 * self-contained implementation -- no external linear-algebra code.
 *
 * @param m The square matrix to invert (n x n)
 * @param inv Output parameter receiving the inverse; left untouched if m is singular
 * @return true if the inverse was computed, false if m is singular / too ill-conditioned to invert
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: Gauss-Jordan elimination with partial pivoting on the augmented [m | I] system; the pivot/normalise/eliminate steps share the in-place augmented matrix and splitting would scatter one textbook algorithm
bool invertMatrix(Matrix const &m, Matrix &inv) {
    const std::size_t n = m.size();
    // Work on an augmented [m | I] system.
    Matrix a(n, std::vector<double>(2 * n, 0.));
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = 0; j < n; ++j) {
            a[i][j] = m[i][j];
        }
        a[i][n + i] = 1.;
    }

    for(std::size_t col = 0; col < n; ++col) {
        // Partial pivot: pick the row with the largest magnitude in this column.
        std::size_t pivot = col;
        double best = std::fabs(a[col][col]);
        for(std::size_t r = col + 1; r < n; ++r) {
            if(std::fabs(a[r][col]) > best) {
                best = std::fabs(a[r][col]);
                pivot = r;
            }
        }
        if(best < 1.e-300) {
            return false; // singular
        }
        if(pivot != col) {
            std::swap(a[pivot], a[col]);
        }

        // Normalise the pivot row.
        const double pivot_val = a[col][col];
        for(std::size_t j = 0; j < 2 * n; ++j) {
            a[col][j] /= pivot_val;
        }

        // Eliminate this column from every other row.
        for(std::size_t r = 0; r < n; ++r) {
            if(r == col) {
                continue;
            }
            const double factor = a[r][col];
            if(factor != 0.) {
                for(std::size_t j = 0; j < 2 * n; ++j) {
                    a[r][j] -= factor * a[col][j];
                }
            }
        }
    }

    inv.assign(n, std::vector<double>(n, 0.));
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = 0; j < n; ++j) {
            inv[i][j] = a[i][n + j];
        }
    }
    return true;
}

/**
 * @brief The eigenvalues of a symmetric matrix by the cyclic Jacobi method (rotations that zero
 * the off-diagonal entries one by one until they vanish). Original, self-contained implementation.
 *
 * @param m The symmetric matrix (taken by value: it is rotated in place)
 * @return The eigenvalues, ascending
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: the sweeps of the Jacobi rotations share the rotated matrix
std::vector<double> eigenvalues(Matrix m) {
    const std::size_t n = m.size();
    for(std::size_t sweep = 0; sweep < 100; ++sweep) {
        double off = 0.;
        double total = 0.;
        for(std::size_t i = 0; i < n; ++i) {
            for(std::size_t j = 0; j < n; ++j) {
                total += m[i][j] * m[i][j];
                if(i != j) {
                    off += m[i][j] * m[i][j];
                }
            }
        }
        if(off <= 1e-30 * total) {
            break;
        }
        for(std::size_t p = 0; p < n; ++p) {
            for(std::size_t q = p + 1; q < n; ++q) {
                if(m[p][q] == 0.) {
                    continue;
                }
                // The rotation that zeroes m[p][q]: tan(2 phi) = 2 m_pq / (m_qq - m_pp)
                const double theta = (m[q][q] - m[p][p]) / (2. * m[p][q]);
                const double t =
                    std::copysign(1., theta) / (std::abs(theta) + std::sqrt((theta * theta) + 1.));
                const double c = 1. / std::sqrt((t * t) + 1.);
                const double s = t * c;
                for(std::size_t k = 0; k < n; ++k) {
                    const double mkp = m[k][p];
                    const double mkq = m[k][q];
                    m[k][p] = (c * mkp) - (s * mkq);
                    m[k][q] = (s * mkp) + (c * mkq);
                }
                for(std::size_t k = 0; k < n; ++k) {
                    const double mpk = m[p][k];
                    const double mqk = m[q][k];
                    m[p][k] = (c * mpk) - (s * mqk);
                    m[q][k] = (s * mpk) + (c * mqk);
                }
            }
        }
    }
    std::vector<double> lambda(n);
    for(std::size_t i = 0; i < n; ++i) {
        lambda[i] = m[i][i];
    }
    std::ranges::sort(lambda);
    return lambda;
}

/**
 * @brief What every profile of one estimate shares: the objective, the point, the ranges, the steps of
 * the gradient's differences, the positive definite Hessian, the covariance 2 UP H^-1, and the
 * tolerance of a minimum (PROFILE_TOLERANCE UP plus the rounding of |f_min|)
 */
struct ProfileContext {
    GHesseError::eval_fn_t const &eval_fn; ///< The objective
    std::vector<double> const &x_min;      ///< The point of the estimate
    Ranges const &ranges;                  ///< The ranges
    std::vector<double> const &steps;      ///< The steps of the gradient's differences
    Matrix const &hessian;                 ///< The Hessian
    Matrix const &covariance;              ///< Its inverse times 2 UP
    double tolerance = 0.;                 ///< The predicted decrease that counts as a minimum
    double acceptance = 0.; ///< The one below which a point where no step descends counts as one
};

/**
 * @brief The inverse of a matrix restricted to some rows and columns
 * @param m The matrix @param keep The rows and columns kept
 * @return The inverse (a positive definite matrix has positive definite principal sub-matrices)
 */
Matrix restrictedInverse(Matrix const &m, std::vector<std::size_t> const &keep) {
    Matrix sub(keep.size(), std::vector<double>(keep.size(), 0.));
    for(std::size_t a = 0; a < keep.size(); ++a) {
        for(std::size_t b = 0; b < keep.size(); ++b) {
            sub[a][b] = m[keep[a]][keep[b]];
        }
    }
    Matrix inv;
    static_cast<void>(invertMatrix(sub, inv));
    return inv;
}

/**
 * @brief The profile of the objective along one parameter j: its minimum over the other parameters
 * with x_j held at a value, found by Newton steps with the measured Hessian restricted to the other
 * parameters and a backtracking search along them, each started from the point of the profile
 * computed before (moved along the covariance's regression line, exact for a parabola). A point counts
 * as found when the decrease the Newton step predicts is below the tolerance of the context; one that
 * is not found within MAX_PROFILE_ITERATIONS is reported as such, never as a minimum.
 */
class GProfile {
public:
    /**
     * @brief The profile of parameter @p j
     * @param context What the profiles of the estimate share @param j The parameter held
     */
    GProfile(ProfileContext const &context, std::size_t j)
      : c_(context)
      , j_(j)
      , last_(context.x_min) {
        for(std::size_t k = 0; k < context.x_min.size(); ++k) {
            if(k != j) {
                free_.push_back(k);
            }
        }
        h_free_inv_ = restrictedInverse(context.hessian, free_);
    }

    /**
     * @brief The profile at x_j = @p t
     * @param t The value of parameter j @return The minimum over the others, or nothing if it was
     * not found
     */
    std::optional<double> operator()(double t) {
        std::vector<double> x = last_;
        for(const std::size_t k : free_) {
            x[k] = c_.ranges.clamp(
                k,
                x[k] + (c_.covariance[k][j_] / c_.covariance[j_][j_] * (t - last_[j_]))
            );
        }
        x[j_] = t;
        double f = c_.eval_fn({x})[0];
        if(free_.empty()) {
            return f;
        }
        for(std::size_t it = 0; it < MAX_PROFILE_ITERATIONS; ++it) {
            const std::optional<bool> converged = newtonStep_(x, f);
            if(not converged) {
                return std::nullopt; // no decrease along a descent direction: not found
            }
            if(*converged) {
                last_ = std::move(x);
                return f;
            }
        }
        return std::nullopt;
    }

private:
    /**
     * @brief One Newton step over the free parameters from x, with a backtracking search along it
     * whose trial steps are evaluated as one batch
     * @param x The point, moved by the step @param f The objective there, updated
     * @return true if x is a minimum (nothing moved: the predicted decrease is below the tolerance,
     * or no trial step descends and it is below the acceptance), false if it moved, nothing if no trial step
     * decreased the objective
     */
    std::optional<bool> newtonStep_(std::vector<double> &x, double &f) const {
        const std::vector<double> g = gradient_(x, f);
        std::vector<double> d(free_.size(), 0.);
        double g_dot_d = 0.;
        for(std::size_t a = 0; a < free_.size(); ++a) {
            for(std::size_t b = 0; b < free_.size(); ++b) {
                d[a] -= h_free_inv_[a][b] * g[b];
            }
            g_dot_d += g[a] * d[a];
        }
        const double predicted = -0.5 * g_dot_d;
        if(predicted < c_.tolerance) {
            return true;
        }
        constexpr std::array<double, 4> ALPHAS{1., 0.5, 0.25, 0.125};
        std::vector<std::vector<double>> trials;
        for(const double alpha : ALPHAS) {
            std::vector<double> y = x;
            for(std::size_t a = 0; a < free_.size(); ++a) {
                y[free_[a]] = c_.ranges.clamp(free_[a], x[free_[a]] + (alpha * d[a]));
            }
            trials.push_back(std::move(y));
        }
        const std::vector<double> values = c_.eval_fn(trials);
        for(std::size_t k = 0; k < ALPHAS.size(); ++k) {
            // Armijo: a decrease of at least a small part of the one the gradient promises
            if(values[k] <= f + (1e-4 * ALPHAS[k] * g_dot_d)) {
                x = trials[k];
                f = values[k];
                return false;
            }
        }
        if(predicted < c_.acceptance) {
            return true;
        }
        return std::nullopt;
    }

    /**
     * @brief The gradient over the free parameters at x: central differences, one-sided where a
     * probe would leave the range
     * @param x The point @param f The objective there @return The gradient
     */
    [[nodiscard]] std::vector<double> gradient_(std::vector<double> const &x, double f) const {
        std::vector<std::vector<double>> points;
        std::vector<Stencil> stencils;
        for(const std::size_t k : free_) {
            const Stencil st = stencilOf(c_.ranges, k, x[k], GRADIENT_STEP_FRACTION * c_.steps[k]);
            stencils.push_back(st);
            if(st.sign == 0) {
                points.push_back(perturb1(x, k, st.h));
                points.push_back(perturb1(x, k, -st.h));
            }
            else {
                points.push_back(perturb1(x, k, st.sign * st.h));
                points.push_back(x); // a placeholder: f is known
            }
        }
        const std::vector<double> values = c_.eval_fn(points);
        std::vector<double> g(free_.size(), 0.);
        for(std::size_t a = 0; a < free_.size(); ++a) {
            const Stencil &st = stencils[a];
            if(st.h <= 0.) {
                continue;
            }
            g[a] = st.sign == 0 ? (values[2 * a] - values[(2 * a) + 1]) / (2. * st.h)
                                : st.sign * (values[2 * a] - f) / st.h;
        }
        return g;
    }

    ProfileContext const &c_;       ///< What the profiles of the estimate share
    std::size_t j_;                 ///< The parameter held
    std::vector<std::size_t> free_; ///< The other parameters
    Matrix h_free_inv_;             ///< The inverse of the Hessian over them
    std::vector<double> last_;      ///< The last point found
};

/**
 * @brief One side of the MINOS interval of parameter j: brackets the crossing of the profile with
 * target, starting at the symmetric error, expanding by EXPANSION, and stopping at the end of the
 * range; then bisects.
 * @param profile The profile of parameter j @param x0 The value of j at the point of the estimate
 * @param sigma The symmetric error @param limit The end of the range on this side
 * @param target f_min + UP
 * @return The state of the side and the distance from x0 (to the crossing, or to the limit)
 */
std::pair<MinosStatus, double>
minosSide(GProfile &profile, double x0, double sigma, double limit, double target) {
    const double sign = limit > x0 ? 1. : -1.;
    const auto beyond = [&](double t) { return sign * (t - limit) > 0.; };
    double a = x0;
    double b = x0 + (sign * sigma);
    if(beyond(b)) {
        b = limit;
    }
    for(std::size_t expand = 0;; ++expand) {
        const std::optional<double> gb = profile(b);
        if(not gb) {
            return {MinosStatus::NOT_CONVERGED, 0.};
        }
        if(*gb >= target) {
            break;
        }
        if(b == limit) {
            return {MinosStatus::AT_LIMIT, std::abs(limit - x0)};
        }
        if(expand == MAX_EXPANSIONS) {
            return {MinosStatus::NOT_BRACKETED, 0.};
        }
        a = b;
        b = x0 + ((b - x0) * EXPANSION);
        if(beyond(b)) {
            b = limit;
        }
    }
    for(std::size_t it = 0; it < MAX_BISECTIONS; ++it) {
        const double mid = std::midpoint(a, b);
        const std::optional<double> gm = profile(mid);
        if(not gm) {
            return {MinosStatus::NOT_CONVERGED, 0.};
        }
        (*gm >= target ? b : a) = mid;
        if(std::abs(b - a) <= 1e-10 * (std::abs(x0) + sigma)) {
            break;
        }
    }
    return {MinosStatus::CROSSED, std::abs(std::midpoint(a, b) - x0)};
}

/**
 * @brief The objective as the phases see it: every point is checked to lie in the ranges, counted, and
 * compared with the best value so far, so that the best point evaluated shows whether the point of the
 * estimate is the minimum
 * @param eval_fn The objective @param result The result, whose count and best point are updated
 * @param ranges The ranges (they outlive the returned function, as does the result)
 * @return The tracked objective
 */
GHesseError::eval_fn_t trackedObjective(
    GHesseError::eval_fn_t const &eval_fn,
    GHesseErrorResult &result,
    Ranges const &ranges
) {
    return [&eval_fn, &result, &ranges](std::vector<std::vector<double>> const &points) {
        for(auto const &p : points) {
            for(std::size_t k = 0; k < p.size(); ++k) {
                Gem::Common::checkThat(
                    ranges.contains(k, p[k]),
                    "GHesseError: a point leaves the range of parameter ",
                    k
                );
            }
        }
        std::vector<double> values = eval_fn(points);
        result.n_evaluations += points.size();
        for(std::size_t k = 0; k < values.size() && k < points.size(); ++k) {
            if(values[k] < result.better_value) {
                result.better_value = values[k];
                result.better_point = points[k];
            }
        }
        return values;
    };
}

/**
 * @brief The parameter-fixed errors sqrt(2 UP / H_jj) of the positive diagonal curvatures, the
 * validity of the estimate (at least one) and the ratio of the largest to the smallest of them
 * @param result The result to fill @param hessian_diag The diagonal curvatures @param up UP
 */
void fillParameterFixedErrors(
    GHesseErrorResult &result,
    std::vector<double> const &hessian_diag,
    double up
) {
    result.parameter_errors.assign(hessian_diag.size(), 0.);
    double min_curv = 0.;
    double max_curv = 0.;
    bool any_positive = false;
    for(std::size_t j = 0; j < hessian_diag.size(); ++j) {
        const double curv = hessian_diag[j];
        if(curv > 0.) {
            // 1/2 * H_jj * sigma_j^2 = UP -> sigma_j = sqrt(2 UP / H_jj)
            result.parameter_errors[j] = std::sqrt(2. * up / curv);
            min_curv = any_positive ? std::min(min_curv, curv) : curv;
            max_curv = any_positive ? std::max(max_curv, curv) : curv;
            any_positive = true;
        }
    }
    result.valid = any_positive;
    result.condition_number = (min_curv > 0.) ? (max_curv / min_curv) : 0.;
    result.condition_from_eigenvalues = false;
    if(not any_positive) {
        result.problem = "no parameter has a positive curvature";
    }
}

/**
 * @brief Judges a full Hessian by its eigenvalues: a negative one beyond FLAT_FRACTION of the largest
 * is a saddle, one within it a flat direction (result.problem says which, the condition number is 0);
 * otherwise the condition number is the ratio of the largest to the smallest eigenvalue
 * @param result The result @param hessian The Hessian @return Whether it is positive definite
 */
bool judgeHessian(GHesseErrorResult &result, Matrix const &hessian) {
    const std::vector<double> lambda = eigenvalues(hessian);
    const double lambda_max = std::max(std::abs(lambda.front()), std::abs(lambda.back()));
    result.condition_from_eigenvalues = true;
    result.condition_number = 0.;
    if(lambda.front() < -FLAT_FRACTION * lambda_max) {
        result.problem = std::format(
            "the Hessian is not positive definite (eigenvalues from {:.4g} to {:.4g}): the point "
            "is a saddle, or a maximum along some direction",
            lambda.front(),
            lambda.back()
        );
        return false;
    }
    if(lambda.front() <= FLAT_FRACTION * lambda_max) {
        result.problem = std::format(
            "the Hessian is singular (eigenvalues from {:.4g} to {:.4g}): a flat direction, a "
            "combination of parameters the objective does not determine",
            lambda.front(),
            lambda.back()
        );
        return false;
    }
    result.condition_number = lambda.back() / lambda.front();
    return true;
}

/**
 * @brief The covariance V = 2 UP H^-1 of a positive definite Hessian and the profiled errors
 * sqrt(V_jj); the factor 2 follows from the 1/2 in F ~ F_min + 1/2 dx^T H dx (the MINUIT convention)
 * @param result The result @param hessian The Hessian @param up UP
 */
void fillCovariance(GHesseErrorResult &result, Matrix const &hessian, double up) {
    const std::size_t n = hessian.size();
    Matrix inv;
    if(not invertMatrix(hessian, inv)) {
        result.problem = "the Hessian could not be inverted";
        return;
    }
    result.covariance.assign(n, std::vector<double>(n, 0.));
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = 0; j < n; ++j) {
            result.covariance[i][j] = 2. * up * inv[i][j];
        }
    }
    for(std::size_t j = 0; j < n; ++j) {
        result.parameter_errors[j] = std::sqrt(result.covariance[j][j]);
    }
    result.covariance_valid = true;
}

} /* anonymous namespace */

/******************************************************************************/
/**
 * @brief Estimates parameter errors at a located minimum via finite-difference curvature.
 *
 * Always computes the diagonal of the Hessian (parabolic per-parameter errors), with a step adapted
 * per parameter (GHesseErrorOptions::step_target). Optionally forms the full Hessian, checks by its
 * eigenvalues that it is positive definite and inverts it to the covariance (for small dimensions),
 * and optionally computes asymmetric MINOS errors by profiling the objective. No point leaves the
 * ranges of the options. Every point evaluated is compared with @p x_min: one better beyond
 * MINIMUM_TOLERANCE shows that @p x_min is not the minimum (minimum_not_reached).
 *
 * @param eval_fn The batch objective: maps a set of probe points to one (min-only) objective
 *   value each
 * @param x_min The parameter vector at the located minimum
 * @param f_min The objective value at @p x_min (the centre term of the second differences)
 * @param step_sizes The first steps of the second differences, one per dimension of @p x_min
 * @param opts Options controlling UP, full-covariance / MINOS computation, the step adaption, the
 *   ranges and dimension limits
 * @return A GHesseErrorResult holding parameter errors, optional covariance and MINOS bounds,
 *         validity flags and their reasons, the condition number, the total number of evaluations
 *         performed, and whether an evaluated point was better than @p x_min
 */
GHesseErrorResult GHesseError::estimate(
    eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    double f_min,
    std::vector<double> const &step_sizes,
    GHesseErrorOptions const &opts
) {
    GHesseErrorResult result;
    result.up = opts.up;
    result.parameters = x_min;
    result.f_min = f_min;

    const std::size_t n = x_min.size();
    const std::optional<Ranges> ranges = rangesOf(opts, n);
    if(n == 0 || step_sizes.size() != n || not ranges) {
        result.problem = "the point, the steps and the ranges differ in length";
        return result;
    }

    result.better_value = f_min;
    const eval_fn_t tracked = trackedObjective(eval_fn, result, *ranges);

    GHesseErrorOptions local = opts;
    local.lower = ranges->lower;
    local.upper = ranges->upper;

    // --- diagonal of the Hessian with adapted steps (always) ----------------------------------------
    std::vector<double> steps = step_sizes;
    std::vector<double> hessian_diag(n, 0.);
    computeDiagonalHessian(result, tracked, x_min, f_min, local, steps, hessian_diag);

    // --- full Hessian -> covariance (FULL or MINOS, small dimension only) ---------------------------
    const bool full = (opts.full_covariance || opts.minos) && n <= opts.max_full_dim;
    Matrix hessian;
    if(full && result.valid) {
        hessian = computeCovariance(result, tracked, x_min, f_min, local, steps, hessian_diag);
    }

    // --- MINOS asymmetric errors (profiled, low dimension only) -------------------------------------
    result.minos_low_status.assign(n, MinosStatus::NOT_COMPUTED);
    result.minos_high_status.assign(n, MinosStatus::NOT_COMPUTED);
    if(opts.minos && full && result.covariance_valid) {
        computeMinos(result, tracked, x_min, f_min, local, steps, hessian);
    }

    const double tolerance =
        (MINIMUM_TOLERANCE * opts.up) +
        (ROUNDING_FACTOR * std::numeric_limits<double>::epsilon() * std::abs(f_min));
    result.minimum_not_reached = f_min - result.better_value > tolerance;
    if(not result.minimum_not_reached) {
        result.better_point.clear();
        result.better_value = f_min;
    }
    return result;
}

/******************************************************************************/
/**
 * @brief estimate() phase 1 (always): the diagonal of the Hessian, the parameter-fixed errors, the
 * validity flag (at least one positive curvature) and the diagonal condition number.
 *
 * Each parameter's second difference is central, H_jj = (f(x + h e_j) - 2 f(x) + f(x - h e_j)) / h^2,
 * or, where x - h or x + h would leave the range, one-sided, (f(x + 2sh e_j) - 2 f(x + sh e_j) + f(x))
 * / h^2 towards the side s with room (at_bound). The step is adapted in rounds, all parameters of a
 * round evaluated as one batch: a step whose rise f - f_min (half the sum of the two differences) is
 * not within a factor 4 of step_target UP is scaled by sqrt(target / rise) (at most by 10 either
 * way; by 10 up while the rise is lost in the rounding), at most MAX_STEP_ROUNDS times. A negative
 * curvature ends the adaption of its parameter at once.
 *
 * @param steps In: the first steps; out: the steps measured with
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: the rounds of the step adaption share the per-parameter stencils, steps and curvatures
void GHesseError::computeDiagonalHessian(
    GHesseErrorResult &result,
    eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    double f_min,
    GHesseErrorOptions const &opts,
    std::vector<double> &steps,
    std::vector<double> &hessian_diag
) {
    const std::size_t n = x_min.size();
    const Ranges ranges{.lower = opts.lower, .upper = opts.upper};
    const double target = opts.step_target * opts.up;
    const double rounding =
        ROUNDING_FACTOR * std::numeric_limits<double>::epsilon() * std::abs(f_min);

    hessian_diag.assign(n, 0.);
    result.at_bound.assign(n, false);
    std::vector<bool> settled(n, false);
    std::vector<Stencil> stencils(n);
    for(std::size_t round = 0; round < MAX_STEP_ROUNDS; ++round) {
        std::vector<std::vector<double>> points;
        std::vector<std::size_t> measured;
        for(std::size_t j = 0; j < n; ++j) {
            if(settled[j]) {
                continue;
            }
            stencils[j] = stencilOf(ranges, j, x_min[j], steps[j]);
            const Stencil &st = stencils[j];
            if(st.h <= 0.) {
                settled[j] = true; // no room: no curvature
                continue;
            }
            measured.push_back(j);
            if(st.sign == 0) {
                points.push_back(perturb1(x_min, j, st.h));
                points.push_back(perturb1(x_min, j, -st.h));
            }
            else {
                points.push_back(perturb1(x_min, j, st.sign * st.h));
                points.push_back(perturb1(x_min, j, 2. * st.sign * st.h));
            }
        }
        if(measured.empty()) {
            break;
        }
        const std::vector<double> values = eval_fn(points);
        for(std::size_t a = 0; a < measured.size(); ++a) {
            const std::size_t j = measured[a];
            const Stencil &st = stencils[j];
            const double f1 = values[2 * a];
            const double f2 = values[(2 * a) + 1];
            const double curv = st.sign == 0 ? (f1 - (2. * f_min) + f2) / (st.h * st.h)
                                             : (f2 - (2. * f1) + f_min) / (st.h * st.h);
            hessian_diag[j] = std::isfinite(curv) ? curv : 0.;
            steps[j] = st.h;
            result.at_bound[j] = st.sign != 0;
            const double rise = 0.5 * hessian_diag[j] * st.h * st.h;
            const bool last = round + 1 == MAX_STEP_ROUNDS;
            if(last || hessian_diag[j] < 0. || (rise >= target / 4. && rise <= 4. * target)) {
                settled[j] = true;
            }
            else if(rise <= rounding) {
                steps[j] = st.h * 10.;
            }
            else {
                steps[j] = st.h * std::clamp(std::sqrt(target / rise), 0.1, 10.);
            }
        }
    }

    fillParameterFixedErrors(result, hessian_diag, opts.up);
}

/******************************************************************************/
/**
 * @brief estimate() phase 2: the full Hessian, its eigenvalues and, if it is positive definite, the
 * covariance V = 2 UP H^-1 and the profiled errors sqrt(V_jj).
 *
 * The mixed second differences are central, H_ij = (f(x+hi+hj) - f(x+hi-hj) - f(x-hi+hj) + f(x-hi-hj))
 * / (4 hi hj), or, for a parameter measured one-sided, taken towards its side s:
 * (f(x+s_i hi+s_j hj) - f(x+s_i hi) - f(x+s_j hj) + f(x)) / (s_i hi s_j hj), all in one batch. The
 * eigenvalues (Jacobi) decide: a negative one beyond FLAT_FRACTION of the largest is a saddle, one
 * within it a flat direction; either leaves the covariance invalid, the errors parameter-fixed and
 * the reason in result.problem. The condition number is then the ratio of the eigenvalues, or 0.
 *
 * @return The full Hessian
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: the stencils of the mixed differences, their batch and the eigenvalue decision share one Hessian
Matrix GHesseError::computeCovariance(
    GHesseErrorResult &result,
    eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    double f_min,
    GHesseErrorOptions const &opts,
    std::vector<double> const &steps,
    std::vector<double> const &hessian_diag
) {
    const std::size_t n = x_min.size();
    const Ranges ranges{.lower = opts.lower, .upper = opts.upper};
    const auto side = [&](std::size_t k) {
        return result.at_bound[k] ? stencilOf(ranges, k, x_min[k], steps[k]).sign : 0;
    };

    std::vector<std::vector<double>> points;
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = i + 1; j < n; ++j) {
            const double hi = steps[i];
            const double hj = steps[j];
            pairs.emplace_back(i, j);
            const int si = side(i);
            const int sj = side(j);
            if(si == 0 && sj == 0) {
                points.push_back(perturb2(x_min, i, hi, j, hj));
                points.push_back(perturb2(x_min, i, hi, j, -hj));
                points.push_back(perturb2(x_min, i, -hi, j, hj));
                points.push_back(perturb2(x_min, i, -hi, j, -hj));
            }
            else {
                const double di = (si == 0 ? 1. : si) * hi;
                const double dj = (sj == 0 ? 1. : sj) * hj;
                points.push_back(perturb2(x_min, i, di, j, dj));
                points.push_back(perturb1(x_min, i, di));
                points.push_back(perturb1(x_min, j, dj));
                points.push_back(x_min);
            }
        }
    }

    Matrix hessian(n, std::vector<double>(n, 0.));
    for(std::size_t j = 0; j < n; ++j) {
        hessian[j][j] = hessian_diag[j];
    }
    if(not points.empty()) {
        const std::vector<double> values = eval_fn(points);
        for(std::size_t k = 0; k < pairs.size(); ++k) {
            const auto [i, j] = pairs[k];
            const double hi = steps[i];
            const double hj = steps[j];
            const int si = side(i);
            const int sj = side(j);
            const double v =
                (si == 0 && sj == 0)
                    ? (values[4 * k] - values[(4 * k) + 1] - values[(4 * k) + 2] +
                       values[(4 * k) + 3]) /
                          (4. * hi * hj)
                    : (values[4 * k] - values[(4 * k) + 1] - values[(4 * k) + 2] + f_min) /
                          ((si == 0 ? 1. : si) * hi * (sj == 0 ? 1. : sj) * hj);
            hessian[i][j] = std::isfinite(v) ? v : 0.;
            hessian[j][i] = hessian[i][j];
        }
    }

    if(judgeHessian(result, hessian)) {
        fillCovariance(result, hessian, opts.up);
    }
    return hessian;
}

/******************************************************************************/
/**
 * @brief estimate() phase 3: the MINOS bounds. For each parameter j and each side, the distance from
 * x_min[j] to where the profile of the objective (minimised over all other parameters, GProfile)
 * reaches f_min + UP, bracketed from the profiled error outwards and bisected (minosSide()). A side
 * whose range ends first is AT_LIMIT with the distance to the limit; one whose profile could not be
 * re-minimised is NOT_CONVERGED; neither is a valid bound. minos_valid only if every side CROSSED.
 */
void GHesseError::computeMinos(
    GHesseErrorResult &result,
    eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    double f_min,
    GHesseErrorOptions const &opts,
    std::vector<double> const &steps,
    Matrix const &hessian
) {
    const std::size_t n = x_min.size();
    const Ranges ranges{.lower = opts.lower, .upper = opts.upper};
    const double target = f_min + opts.up;
    const ProfileContext context{
        .eval_fn = eval_fn,
        .x_min = x_min,
        .ranges = ranges,
        .steps = steps,
        .hessian = hessian,
        .covariance = result.covariance,
        .tolerance = (PROFILE_TOLERANCE * opts.up) +
                     (ROUNDING_FACTOR * std::numeric_limits<double>::epsilon() * std::abs(f_min)),
        .acceptance = PROFILE_ACCEPTANCE * opts.up
    };

    result.minos_low.assign(n, 0.);
    result.minos_high.assign(n, 0.);
    bool all_crossed = true;
    for(std::size_t j = 0; j < n; ++j) {
        const double sigma = result.parameter_errors[j];
        for(const bool high : {false, true}) {
            GProfile profile(context, j);
            const auto [status, distance] = minosSide(
                profile,
                x_min[j],
                sigma,
                high ? ranges.upper[j] : ranges.lower[j],
                target
            );
            (high ? result.minos_high_status : result.minos_low_status)[j] = status;
            (high ? result.minos_high : result.minos_low)[j] = distance;
            all_crossed = all_crossed && status == MinosStatus::CROSSED;
        }
    }
    result.minos_valid = all_crossed;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
