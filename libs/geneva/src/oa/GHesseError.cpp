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
#include <functional>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GEigenSystem.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"

#include "GLeadsOut.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {

using Matrix = std::vector<std::vector<double>>;

/// The eigenvalues of a Hessian below this fraction count as zero, a flat direction (judgeHessian())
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

/// What the objective is taken to be at a point where it has no valid value
constexpr double NO_VALUE = std::numeric_limits<double>::max();

/**
 * @brief Whether a value of the objective is one: the worst case, an infinity and NaN say that the
 * objective has no value at the point (an invalid candidate), and no difference is formed with them
 * @param f The value @return Whether it is a value
 */
bool isValue(double f) {
    return std::abs(f) < NO_VALUE; // false for NaN
}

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
     * @brief Whether every coordinate of p lies in its range
     * @param p The point @return Whether it does
     */
    [[nodiscard]] bool containsPoint(std::vector<double> const &p) const {
        for(std::size_t k = 0; k < p.size(); ++k) {
            if(not contains(k, p[k])) {
                return false;
            }
        }
        return true;
    }
    /**
     * @brief x clamped into the range of parameter j
     * @param j The parameter @param x The value @return The value in the range
     */
    [[nodiscard]] double clamp(std::size_t j, double x) const {
        return std::clamp(x, lower[j], upper[j]);
    }
    /**
     * @brief Whether x is an end of the range of parameter j
     * @param j The parameter @param x The value @return Whether it is
     */
    [[nodiscard]] bool isEnd(std::size_t j, double x) const {
        return x == lower[j] || x == upper[j];
    }
    /** @brief The range of parameter j as bounds @param j The parameter @return The bounds */
    [[nodiscard]] Genome::Bounds<double> of(std::size_t j) const {
        return {.lower = lower[j], .upper = upper[j]};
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
 * @brief The two probes of a parameter's second difference: x + h and x - h, or for a one-sided one x + h
 * and x + 2h towards its side. A far probe at the end of the range is that end: h is half the way to it,
 * and x + 2h may round to the number behind it
 * @param r The ranges @param j The parameter @param x The point @param st The stencil
 * @return The probes, in this order
 */
std::array<std::vector<double>, 2>
probesOf(Ranges const &r, std::size_t j, std::vector<double> const &x, Stencil const &st) {
    if(st.sign == 0) {
        return {perturb1(x, j, st.h), perturb1(x, j, -st.h)};
    }
    std::vector<double> far = x;
    far[j] = r.clamp(j, x[j] + (2. * st.sign * st.h));
    return {perturb1(x, j, st.sign * st.h), std::move(far)};
}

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
 * @brief The context of the profiles of one estimate (the arguments are kept by reference)
 * @param eval_fn The objective @param x_min The point of the estimate @param ranges The ranges
 * @param steps The steps of the curvature @param hessian The Hessian @param covariance Its inverse
 * times 2 UP @param up UP @param f_min The objective at x_min
 * @return The context, with the tolerances of a profile's minimum
 */
ProfileContext profileContext(
    GHesseError::eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    Ranges const &ranges,
    std::vector<double> const &steps,
    Matrix const &hessian,
    Matrix const &covariance,
    double up,
    double f_min
) {
    return ProfileContext{
        .eval_fn = eval_fn,
        .x_min = x_min,
        .ranges = ranges,
        .steps = steps,
        .hessian = hessian,
        .covariance = covariance,
        .tolerance =
            (PROFILE_TOLERANCE * up) + (GHesseError::ROUNDING_FACTOR *
                                        std::numeric_limits<double>::epsilon() * std::abs(f_min)),
        .acceptance = PROFILE_ACCEPTANCE * up
    };
}

/**
 * @brief The inverse of a matrix restricted to some rows and columns
 * @param m The matrix @param keep The rows and columns kept
 * @return The inverse (a positive definite matrix has positive definite principal sub-matrices), empty
 * if its numbers are too small to invert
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
 * @brief The profile of the objective over some held parameters: its minimum over the other (free)
 * parameters within their ranges, with the held ones at given values, found by Newton steps with the
 * measured Hessian restricted to the free parameters and a backtracking search along them, each started
 * from the point of the profile computed before (moved along the covariance's regression of the free
 * parameters on the held ones, V_fh V_hh^-1, exact for a parabola). A point counts as found when the
 * decrease the Newton step predicts is below the tolerance of the context; one that is not found within
 * MAX_PROFILE_ITERATIONS is reported as such, never as a minimum. MINOS holds one parameter, a contour
 * two.
 *
 * A free parameter at an end of its range whose descent leads out rests there for the step, and the step is
 * the Newton step of the others alone (the projected Newton method: D. P. Bertsekas, "Projected Newton
 * methods for optimization problems with simple constraints", SIAM J. Control and Optimization 20, 1982,
 * eq. 17-19). Which ones rest is decided anew in every step, so that a parameter leaves its bound again.
 */
class GProfile {
public:
    /**
     * @brief The profile over the parameters @p held
     * @param context What the profiles of the estimate share @param held The parameters held
     */
    GProfile(ProfileContext const &context, std::vector<std::size_t> held)
      : c_(context)
      , held_(std::move(held))
      , last_(context.x_min) {
        for(std::size_t k = 0; k < context.x_min.size(); ++k) {
            if(std::ranges::find(held_, k) == held_.end()) {
                free_.push_back(k);
            }
        }
        h_free_inv_ = restrictedInverse(context.hessian, free_);
        const Matrix v_held_inv = restrictedInverse(context.covariance, held_);
        // Without a free parameter the profile is the objective itself and needs neither
        invertible_ = free_.empty() or
                      (h_free_inv_.size() == free_.size() and v_held_inv.size() == held_.size());
        if(not invertible_) {
            return;
        }
        regression_.assign(free_.size(), std::vector<double>(held_.size(), 0.));
        for(std::size_t a = 0; a < free_.size(); ++a) {
            for(std::size_t b = 0; b < held_.size(); ++b) {
                for(std::size_t c = 0; c < held_.size(); ++c) {
                    regression_[a][b] += context.covariance[free_[a]][held_[c]] * v_held_inv[c][b];
                }
            }
        }
    }

    /**
     * @brief The profile with the held parameters at @p t
     * @param t The values of the held parameters, in their order @return The minimum over the
     * others, or nothing if it was not found
     */
    std::optional<double> operator()(std::vector<double> const &t) {
        if(not invertible_) {
            return std::nullopt; // no step to the minimum can be computed
        }
        std::vector<double> x = last_;
        const std::vector<double> shifts = shifts_(t);
        for(std::size_t a = 0; a < free_.size(); ++a) {
            if(not std::isfinite(shifts[a])) {
                return std::nullopt; // the numbers are too large to compute the point
            }
            x[free_[a]] = c_.ranges.clamp(free_[a], x[free_[a]] + shifts[a]);
        }
        for(std::size_t b = 0; b < held_.size(); ++b) {
            x[held_[b]] = t[b];
        }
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

    /**
     * @brief The free parameters that are at an end of their range at the point of the profile found last
     * @return Their indices
     */
    [[nodiscard]] std::vector<std::size_t> othersAtBound() const {
        std::vector<std::size_t> others;
        std::ranges::copy_if(free_, std::back_inserter(others), [this](std::size_t k) {
            return c_.ranges.isEnd(k, last_[k]);
        });
        return others;
    }

private:
    /**
     * @brief How far the free parameters move from the last point found when the held ones go to t:
     * along the regression, or, where some are at an end of their range, those stay and the others follow
     * the parabola without them
     * @param t The values of the held parameters @return The shift of each free parameter
     */
    [[nodiscard]] std::vector<double> shifts_(std::vector<double> const &t) const {
        std::vector<bool> rests(free_.size());
        for(std::size_t a = 0; a < free_.size(); ++a) {
            rests[a] = c_.ranges.isEnd(free_[a], last_[free_[a]]);
        }
        const bool none_rests = std::ranges::none_of(rests, std::identity{});
        std::vector<double> sums(free_.size(), 0.);
        for(std::size_t a = 0; a < free_.size(); ++a) {
            for(std::size_t b = 0; b < held_.size(); ++b) {
                sums[a] += (none_rests ? regression_[a][b] : c_.hessian[free_[a]][held_[b]]) *
                           (t[b] - last_[held_[b]]);
            }
        }
        return none_rests ? sums : newtonDirection_(sums, rests);
    }

    /**
     * @brief The Newton step to the minimum of the parabola over the free parameters that do not rest
     * @param g The slopes of the free parameters @param rests Which of them rest
     * @return The step, 0 for a resting one; NaN if the numbers are too small to invert the matrix
     */
    [[nodiscard]] std::vector<double>
    newtonDirection_(std::vector<double> const &g, std::vector<bool> const &rests) const {
        std::vector<std::size_t> moving; // positions in free_
        std::vector<std::size_t> kept;   // the parameters there
        for(std::size_t a = 0; a < free_.size(); ++a) {
            if(not rests[a]) {
                moving.push_back(a);
                kept.push_back(free_[a]);
            }
        }
        // The inverse of the block of the moving ones, which is no block of the inverse
        const Matrix inv =
            kept.size() == free_.size() ? h_free_inv_ : restrictedInverse(c_.hessian, kept);
        std::vector<double> d(free_.size(), 0.);
        for(std::size_t a = 0; a < moving.size(); ++a) {
            for(std::size_t b = 0; b < moving.size(); ++b) {
                d[moving[a]] -= inv.empty() ? std::numeric_limits<double>::quiet_NaN()
                                            : inv[a][b] * g[moving[b]];
            }
        }
        return d;
    }

    /**
     * @brief The projected Newton step at x. A parameter at an end of its range rests if its descent
     * leads out, and also if only its part of the step of all does: the step of the others is then
     * computed without it. What is left is a descent: a part that leads out against its own slope adds to
     * the slope along the step, so the others' share of it is negative.
     * @param x The point @param g The slopes of the free parameters @return The step, 0 for a resting one
     */
    [[nodiscard]] std::vector<double>
    direction_(std::vector<double> const &x, std::vector<double> const &g) const {
        std::vector<bool> rests(free_.size());
        for(std::size_t a = 0; a < free_.size(); ++a) {
            rests[a] = leadsOut(x[free_[a]], c_.ranges.of(free_[a]), -g[a]);
        }
        while(true) { // at most once per parameter
            std::vector<double> d = newtonDirection_(g, rests);
            bool inside = true;
            for(std::size_t a = 0; a < free_.size(); ++a) {
                if(leadsOut(x[free_[a]], c_.ranges.of(free_[a]), d[a])) {
                    rests[a] = true;
                    inside = false;
                }
            }
            if(inside) {
                return d;
            }
        }
    }

    /**
     * @brief The trial points of a step: the whole step, a half, a quarter and an eighth, each stopped
     * at the ends of the ranges. Where the step meets the first end before all of them, the point there as
     * well: up to it the step is a straight line, along which the objective falls, while the trials
     * behind it are bent.
     * @param x The point @param d The step
     * @return The fractions of the step, from the longest, and their points
     */
    [[nodiscard]] std::pair<std::vector<double>, std::vector<std::vector<double>>>
    trials_(std::vector<double> const &x, std::vector<double> const &d) const {
        std::vector<double> alphas{1., 0.5, 0.25, 0.125};
        double to_end = alphas.back();
        std::size_t first = free_.size(); // the parameter that meets its end first
        for(std::size_t a = 0; a < free_.size(); ++a) {
            if(d[a] == 0.) {
                continue;
            }
            const auto [lower, upper] = c_.ranges.of(free_[a]);
            const double alpha = ((d[a] > 0. ? upper : lower) - x[free_[a]]) / d[a];
            if(alpha < to_end) {
                to_end = alpha;
                first = a;
            }
        }
        if(first < free_.size()) {
            alphas.push_back(to_end);
        }
        std::vector<std::vector<double>> points;
        for(const double alpha : alphas) {
            std::vector<double> y = x;
            for(std::size_t a = 0; a < free_.size(); ++a) {
                y[free_[a]] = c_.ranges.clamp(free_[a], x[free_[a]] + (alpha * d[a]));
            }
            points.push_back(std::move(y));
        }
        if(first < free_.size()) { // the end itself, whatever the rounding
            const auto [lower, upper] = c_.ranges.of(free_[first]);
            points.back()[free_[first]] = d[first] > 0. ? upper : lower;
        }
        return {std::move(alphas), std::move(points)};
    }

    /**
     * @brief One projected Newton step over the free parameters from x, with a backtracking search along
     * it whose trial steps are evaluated as one batch
     * @param x The point, moved by the step @param f The objective there, updated
     * @return true if x is a minimum (nothing moved: the predicted decrease is below the tolerance,
     * or no trial step descends and it is below the acceptance), false if it moved, nothing if no trial step
     * decreased the objective
     */
    std::optional<bool> newtonStep_(std::vector<double> &x, double &f) const {
        const std::vector<double> g = gradient_(x, f);
        const std::vector<double> d = direction_(x, g);
        const double g_dot_d = std::inner_product(g.begin(), g.end(), d.begin(), 0.);
        if(not std::isfinite(g_dot_d)) {
            return std::nullopt; // a probe without a value, or numbers too large for the step
        }
        const double predicted = -0.5 * g_dot_d;
        if(predicted < c_.tolerance) {
            return true;
        }
        const auto [alphas, trials] = trials_(x, d);
        const std::vector<double> values = c_.eval_fn(trials);
        for(std::size_t k = 0; k < alphas.size(); ++k) {
            // Armijo: a decrease of at least a small part of the one the gradient promises
            if(values[k] <= f + (1e-4 * alphas[k] * g_dot_d)) {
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
     * probe would leave the range. A one-sided difference over h is off by H_kk h / 2, which would
     * decide wrongly whether the parameter rests and, among correlated parameters, keep the predicted
     * decrease above every tolerance; the measured curvature takes it off.
     * @param x The point @param f The objective there
     * @return The gradient, NaN where the objective has a value at one of the two points only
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
            const bool has_value = isValue(values[2 * a]);
            if(has_value != isValue(values[(2 * a) + 1])) {
                g[a] = std::numeric_limits<double>::quiet_NaN();
            }
            if(not has_value || std::isnan(g[a])) {
                continue; // no slope between two points without a value
            }
            const double curvature = c_.hessian[free_[a]][free_[a]];
            g[a] = st.sign == 0
                     ? (values[2 * a] - values[(2 * a) + 1]) / (2. * st.h)
                     : st.sign * (((values[2 * a] - f) / st.h) - (0.5 * curvature * st.h));
        }
        return g;
    }

    ProfileContext const &c_;       ///< What the profiles of the estimate share
    std::vector<std::size_t> held_; ///< The parameters held
    std::vector<std::size_t> free_; ///< The other parameters
    Matrix h_free_inv_;             ///< The inverse of the Hessian over them
    Matrix regression_;             ///< V_fh V_hh^-1: how the free ones follow the held ones
    std::vector<double> last_;      ///< The last point found
    bool invertible_ = true;        ///< Whether the inverses the profile needs could be computed
};

/**
 * @brief The end of profileCrossing(): bisects the bracket of a crossing
 * @param profile The profile as a function of t @param x0 Where the line starts @param sigma The first
 * step @param target The level @param a A point below the level @param b A point at or beyond it
 * @param g_b The profile at b
 * @return CROSSED and the distance from x0; NOT_BRACKETED if the objective has no value at the upper end
 * of the bracket (what is no value counts as beyond the level, so that a crossing before it is found)
 */
template <typename profile_type>
std::pair<MinosStatus, double> bisectCrossing(
    const profile_type &profile,
    double x0,
    double sigma,
    double target,
    double a,
    double b,
    double g_b
) {
    // Beside a large x0 a small error needs its own scale; finer than the digits of x0 nothing is found
    const double accuracy = std::max(
        std::min(1e-10 * (std::abs(x0) + sigma), 1e-6 * sigma),
        4. * std::numeric_limits<double>::epsilon() * std::abs(x0)
    );
    for(std::size_t it = 0; it < MAX_BISECTIONS; ++it) {
        const double mid = std::midpoint(a, b);
        const std::optional<double> gm = profile(mid);
        if(not gm) {
            return {MinosStatus::NOT_CONVERGED, 0.};
        }
        if(*gm >= target) {
            b = mid;
            g_b = *gm;
        }
        else {
            a = mid;
        }
        if(std::abs(b - a) <= accuracy) {
            break;
        }
    }
    if(not isValue(g_b)) {
        return {MinosStatus::NOT_BRACKETED, 0.};
    }
    return {MinosStatus::CROSSED, std::abs(std::midpoint(a, b) - x0)};
}

/**
 * @brief The crossing of a profile with a level along a line, t from x0 towards limit: bracketed
 * starting at x0 +- sigma, expanding by EXPANSION, and stopping at the end of the range; then bisected.
 * One side of a MINOS interval (t: the value of the parameter, sigma: its error) or one ray of a
 * contour (t: the radius in units of the HESSE ellipse).
 * @param profile The profile as a function of t @param x0 Where the line starts (the minimum)
 * @param sigma The first step @param limit The end of the range on this side
 * @param target The level
 * @return The state of the search and the distance from x0 (to the crossing, or to the limit)
 */
template <typename profile_type>
std::pair<MinosStatus, double>
profileCrossing(const profile_type &profile, double x0, double sigma, double limit, double target) {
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
            return bisectCrossing(profile, x0, sigma, target, a, b, *gb);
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
}

/**
 * @brief The objective as the phases see it: every point is checked to lie in the ranges, counted, and
 * compared with the best value so far, so that the best point evaluated shows whether the point of the
 * estimate is the minimum. What is no value (isValue()) is handed on as NO_VALUE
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
        for(double &value : values) {
            value = isValue(value) ? value : NO_VALUE;
        }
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
 * @brief What the rounding of the objective may move the sum of a few of its values by
 * @param f_min The value at the point @param f The other values of the sum
 * @return The rounding: ROUNDING_FACTOR machine epsilons of the largest of them
 */
double roundingOf(double f_min, std::span<const double> f) {
    double largest = std::abs(f_min);
    for(const double value : f) {
        largest = std::max(largest, std::abs(value));
    }
    return GHesseError::ROUNDING_FACTOR * std::numeric_limits<double>::epsilon() * largest;
}

/** @brief The measurement of one diagonal curvature while its step is adapted */
struct StepState {
    double step = 0.;          ///< The step of the next measurement
    double curvature = 0.;     ///< The last second difference above the rounding (0: none)
    Stencil measured_with;     ///< The side and the step of that measurement (step 0: none)
    bool met_no_value = false; ///< Whether the objective had no value at a probe of some step
    bool settled = false;      ///< Whether no further measurement is made
};

/**
 * @brief Takes a second difference and decides whether it stands, or with which step the next one is
 * made (GHesseError::computeDiagonalHessian()). A difference within the rounding is no measurement;
 * the last measurement stands where no better one follows. A fall far smaller than the target may be
 * noise of the objective, as a rise may, so that it settles nothing either.
 * @param s The state @param st How the difference was taken
 * @param curvature The second difference; nothing if the objective has no value at a probe
 * @param target The rise of the objective aimed at @param rounding The rounding of the objective
 */
void adaptStep(
    StepState &s,
    Stencil const &st,
    std::optional<double> curvature,
    double target,
    double rounding
) {
    const double h = st.h;
    if(not curvature) {
        s.met_no_value = true;
        s.settled = s.measured_with.h > 0.; // what was measured stands
        s.step = h / 10.;
        return;
    }
    const double rise = 0.5 * *curvature * h * h;
    if(std::abs(rise) <= rounding) {
        // A larger step, below one that met no value
        s.step = h * (s.met_no_value ? std::sqrt(10.) : 10.);
        return;
    }
    s.curvature = *curvature;
    s.measured_with = st;
    s.settled = std::abs(rise) >= target / 4. && rise <= 4. * target;
    if(not s.settled) {
        s.step = h * std::clamp(std::sqrt(target / std::abs(rise)), 0.1, 10.);
    }
}

/**
 * @brief The steps of a pair of parameters whose mixed second difference is taken: central if neither
 * was measured one-sided, else towards the sides
 */
struct MixedStencil {
    std::size_t i = 0;    ///< The first parameter
    std::size_t j = 0;    ///< The second parameter
    bool central = false; ///< Whether the difference is central
    double di = 0.;       ///< The step of the first one, with its sign
    double dj = 0.;       ///< The step of the second one, with its sign

    /** @brief Appends the four points of the difference around x @param x The point @param to The points */
    void appendPoints(std::vector<double> const &x, std::vector<std::vector<double>> &to) const {
        to.push_back(perturb2(x, i, di, j, dj));
        if(central) {
            to.push_back(perturb2(x, i, di, j, -dj));
            to.push_back(perturb2(x, i, -di, j, dj));
            to.push_back(perturb2(x, i, -di, j, -dj));
        }
        else {
            to.push_back(perturb1(x, i, di));
            to.push_back(perturb1(x, j, dj));
            to.push_back(x);
        }
    }

    /**
     * @brief The mixed curvature from the values at the four points
     * @param f The values @param f_min The value at x
     * @return The curvature; nothing if the objective has no value at one of the points
     */
    [[nodiscard]] std::optional<double> curvature(std::span<const double> f, double f_min) const {
        const double v = central ? (f[0] - f[1] - f[2] + f[3]) / (4. * di * dj)
                                 : (f[0] - f[1] - f[2] + f_min) / (di * dj);
        if(not std::ranges::all_of(f, isValue) || not std::isfinite(v)) {
            return std::nullopt;
        }
        return v;
    }

    /**
     * @brief Whether a mixed curvature would show in the values: whether the rise at a corner that the
     * curvatures of the two parameters allow it at most, sqrt(H_ii H_jj) |di dj| in a positive definite
     * Hessian, lies above the rounding. At the steps of the diagonal it does, being twice the geometric
     * mean of their two rises; it no longer may at smaller ones. This is the limit of the diagonal, no
     * other one: the rounding of the mixed curvature, rounding / (4 di dj) (one-sided / (di dj)), is then
     * at most a quarter of sqrt(H_ii H_jj) (one-sided the whole of it), and that rounding is itself an
     * ample limit (ROUNDING_FACTOR). Whether the difference itself lies above the rounding does not
     * matter: that of independent parameters is 0.
     * @param hi The curvature of the first parameter @param hj Of the second one
     * @param rounding The rounding of the objective
     * @return Whether it shows (always for a parameter without a positive curvature: there is no
     * covariance whatever the difference is)
     */
    [[nodiscard]] bool shows(double hi, double hj, double rounding) const {
        return hi <= 0. || hj <= 0. ||
               std::sqrt(hi) * std::abs(di) * std::sqrt(hj) * std::abs(dj) > rounding;
    }
};

/**
 * @brief Names the parameters without curvature, for result.problem
 * @param curvatures The diagonal curvatures
 * @return "; no curvature along the parameter(s) 0, 2", or nothing if every one has some
 */
std::string flatParameters(std::vector<double> const &curvatures) {
    std::string names;
    for(std::size_t j = 0; j < curvatures.size(); ++j) {
        if(curvatures[j] == 0.) {
            names += (names.empty() ? "" : ", ") + std::to_string(j);
        }
    }
    return names.empty() ? names : "; no curvature along the parameter(s) " + names;
}

/** @brief The diagonal of a square matrix @param m The matrix @return Its diagonal */
std::vector<double> diagonalOf(Matrix const &m) {
    std::vector<double> d(m.size());
    for(std::size_t j = 0; j < m.size(); ++j) {
        d[j] = m[j][j];
    }
    return d;
}

/**
 * @brief Names the parameters without curvature in result.problem where only the diagonal was computed
 * and nothing else says that they have no error
 * @param result The estimate @param curvatures The diagonal curvatures
 */
void reportFlatParameters(GHesseErrorResult &result, std::vector<double> const &curvatures) {
    const std::string flat = flatParameters(curvatures);
    if(result.valid && result.problem.empty() && not flat.empty()) {
        result.problem = "the objective does not determine every parameter" + flat;
    }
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
        result.problem = "no parameter has a positive curvature" + flatParameters(hessian_diag);
    }
}

/**
 * @brief The Hessian scaled to a unit diagonal, H_ij / sqrt(H_ii H_jj): what is left is the correlation of
 * the parameters, without their units or how well each is determined
 * @param hessian The Hessian @return The scaled matrix; nothing if a diagonal entry is not positive (the
 * Hessian is not positive definite then)
 */
std::optional<Matrix> scaledToUnitDiagonal(Matrix const &hessian) {
    const std::size_t n = hessian.size();
    std::vector<double> root(n, 0.);
    for(std::size_t i = 0; i < n; ++i) {
        if(not(hessian[i][i] > 0.)) {
            return std::nullopt;
        }
        root[i] = std::sqrt(hessian[i][i]);
    }
    Matrix scaled = hessian;
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = 0; j < n; ++j) {
            scaled[i][j] = i == j ? 1. : (hessian[i][j] / root[i]) / root[j];
        }
    }
    return scaled;
}

/**
 * @brief Judges a full Hessian by the eigenvalues of its form with a unit diagonal
 * (scaledToUnitDiagonal(); of the Hessian itself where it cannot be scaled), so that a parameter
 * determined much better than another is no flat direction: a negative one beyond FLAT_FRACTION of the
 * diagonal (of the largest eigenvalue) is a saddle, one within it a flat direction (result.problem says
 * which, the condition number is 0); otherwise the condition number is the ratio of the largest to the
 * smallest eigenvalue of the Hessian itself
 * @param result The result @param hessian The Hessian @return Whether it is positive definite
 */
bool judgeHessian(GHesseErrorResult &result, Matrix const &hessian) {
    const std::optional<Matrix> scaled = scaledToUnitDiagonal(hessian);
    const std::vector<double> lambda = Gem::Common::eigenSystem(scaled.value_or(hessian)).values;
    const double flat =
        FLAT_FRACTION * (scaled ? 1. : std::max(std::abs(lambda.front()), std::abs(lambda.back())));
    const std::string_view of = scaled ? "eigenvalues, scaled to a unit diagonal," : "eigenvalues";
    result.condition_from_eigenvalues = true;
    result.condition_number = 0.;
    if(lambda.front() < -flat) {
        result.problem = std::format(
            "the Hessian is not positive definite ({} from {:.4g} to {:.4g}): the point is a "
            "saddle, or "
            "a maximum along some direction",
            of,
            lambda.front(),
            lambda.back()
        );
        return false;
    }
    if(lambda.front() <= flat) {
        result.problem = std::format(
            "the Hessian is singular ({} from {:.4g} to {:.4g}): a flat direction, a combination "
            "of "
            "parameters the objective does not determine{}",
            of,
            lambda.front(),
            lambda.back(),
            flatParameters(diagonalOf(hessian))
        );
        return false;
    }
    const std::vector<double> own = Gem::Common::eigenSystem(hessian).values;
    // Beyond the digits of a double the ratio is not known better than this
    const double smallest =
        std::max(own.front(), std::numeric_limits<double>::epsilon() * own.back());
    result.condition_number = own.back() / smallest;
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

/**
 * @brief The axes of the ellipse check, without their ends measured: with a valid covariance the
 * eigenvectors v of the Hessian scaled to sqrt(2 UP / lambda), otherwise the parameter axes scaled to
 * the parameter-fixed errors; from the longest
 * @param result The result, whose axes are set @param hessian The Hessian @param up UP
 */
void fillEllipseAxes(GHesseErrorResult &result, Matrix const &hessian, double up) {
    const std::size_t n = result.parameter_errors.size();
    result.ellipse_from_covariance = result.covariance_valid;
    result.ellipse_axes.assign(n, EllipseAxis{});
    if(result.covariance_valid) {
        const Gem::Common::EigenSystem eigen = Gem::Common::eigenSystem(hessian);
        for(std::size_t a = 0; a < n; ++a) {
            const double length = std::sqrt(2. * up / eigen.values[a]);
            for(const double v : eigen.vectors[a]) {
                result.ellipse_axes[a].displacement.push_back(length * v);
            }
        }
        return;
    }
    std::vector<std::size_t> order(n);
    std::ranges::iota(order, std::size_t{0});
    std::ranges::stable_sort(order, [&result](std::size_t a, std::size_t b) {
        return result.parameter_errors[a] > result.parameter_errors[b];
    });
    for(std::size_t a = 0; a < n; ++a) {
        result.ellipse_axes[a].displacement.assign(n, 0.);
        result.ellipse_axes[a].displacement[order[a]] = result.parameter_errors[order[a]];
    }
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

    if(not isValue(f_min)) {
        result.parameter_errors.assign(n, 0.);
        result.problem = "the objective has no valid value at the point";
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

    // --- full Hessian -> covariance (FULL, MINOS or contours, small dimension only) ----------------
    const bool full = (opts.full_covariance || opts.minos || not opts.contour_pairs.empty()) &&
                      n <= opts.max_full_dim;
    Matrix hessian;
    if(full && result.valid && result.problem.empty()) {
        hessian = computeCovariance(result, tracked, x_min, f_min, local, steps, hessian_diag);
    }

    if(not full) {
        reportFlatParameters(result, hessian_diag);
    }

    // --- the check of the quadratic model along the axes of the error ellipsoid ----------------------
    if(opts.ellipse_check && result.valid) {
        checkEllipse(result, tracked, x_min, f_min, local, hessian);
    }

    // --- MINOS asymmetric errors (profiled, low dimension only) -------------------------------------
    result.minos_low_status.assign(n, MinosStatus::NOT_COMPUTED);
    result.minos_high_status.assign(n, MinosStatus::NOT_COMPUTED);
    if(opts.minos && full && result.covariance_valid) {
        computeMinos(result, tracked, x_min, f_min, local, steps, hessian);
    }

    // --- profile contours of pairs of parameters (low dimension only) -------------------------------
    if(full && result.covariance_valid) {
        computeContours(result, tracked, x_min, f_min, local, steps, hessian);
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
 * way), at most MAX_STEP_ROUNDS times. A negative curvature ends the adaption of its parameter as soon as
 * f falls by a quarter of the target or more; a smaller fall enlarges the step as a rise of that size does.
 * A step without a measurement (GHesseError says what one is) is made larger where the difference lies
 * within the rounding and smaller where the objective has no value; a parameter that stays without one
 * has no curvature, and is named in result.problem if the objective had no value beside the point.
 *
 * @param steps In: the first steps; out: the steps measured with (without a measurement: the last ones)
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

    hessian_diag.assign(n, 0.);
    result.at_bound.assign(n, false);
    std::vector<StepState> states(n);
    for(std::size_t j = 0; j < n; ++j) {
        states[j].step = steps[j];
    }
    std::vector<Stencil> stencils(n);
    for(std::size_t round = 0; round < MAX_STEP_ROUNDS; ++round) {
        std::vector<std::vector<double>> points;
        std::vector<std::size_t> measured;
        for(std::size_t j = 0; j < n; ++j) {
            if(states[j].settled) {
                continue;
            }
            stencils[j] = stencilOf(ranges, j, x_min[j], states[j].step);
            const Stencil &st = stencils[j];
            if(st.h <= 0.) {
                states[j].settled = true; // no room: no curvature
                continue;
            }
            measured.push_back(j);
            points.append_range(probesOf(ranges, j, x_min, st));
        }
        if(measured.empty()) {
            break;
        }
        const std::vector<double> values = eval_fn(points);
        for(std::size_t a = 0; a < measured.size(); ++a) {
            const std::size_t j = measured[a];
            const Stencil &st = stencils[j];
            const std::span<const double> f = std::span(values).subspan(2 * a, 2);
            const double curv = st.sign == 0 ? (f[0] - (2. * f_min) + f[1]) / (st.h * st.h)
                                             : (f[1] - (2. * f[0]) + f_min) / (st.h * st.h);
            const bool has_value = std::ranges::all_of(f, isValue) && std::isfinite(curv);
            adaptStep(
                states[j],
                st,
                has_value ? std::optional(curv) : std::nullopt,
                target,
                roundingOf(f_min, f)
            );
        }
    }

    std::string names;
    for(std::size_t j = 0; j < n; ++j) {
        // The side goes with the step: a later round without a measurement may have had another one
        const bool measured = states[j].measured_with.h > 0.;
        const Stencil &st = measured ? states[j].measured_with : stencils[j];
        steps[j] = st.h;
        result.at_bound[j] = measured && st.sign != 0;
        hessian_diag[j] = states[j].curvature;
        if(not measured && states[j].met_no_value) {
            names += (names.empty() ? "" : ", ") + std::to_string(j);
        }
    }
    fillParameterFixedErrors(result, hessian_diag, opts.up);
    if(not names.empty()) {
        result.problem = std::format(
            "no curvature could be measured for the parameter(s) {}: beside the point the "
            "objective "
            "has no valid value (an invalid candidate, the worst case, an infinity or NaN), and at "
            "smaller steps either none or a difference that is lost in its rounding",
            names
        );
    }
}

/******************************************************************************/
/**
 * @brief estimate() phase 2: the full Hessian, its eigenvalues and, if it is positive definite, the
 * covariance V = 2 UP H^-1 and the profiled errors sqrt(V_jj).
 *
 * The mixed second differences are central, H_ij = (f(x+hi+hj) - f(x+hi-hj) - f(x-hi+hj) + f(x-hi-hj))
 * / (4 hi hj), or, for a parameter measured one-sided, taken towards its side s:
 * (f(x+s_i hi+s_j hj) - f(x+s_i hi) - f(x+s_j hj) + f(x)) / (s_i hi s_j hj), all in one batch, with the
 * steps the diagonal was measured with. A pair that meets a point where the objective has no value is
 * measured again with both steps ten times smaller, until it is measured, its difference would be lost
 * in the rounding (MixedStencil::shows()), or the evaluations the diagonal left of its MAX_STEP_ROUNDS
 * are used up. A pair without a measurement is named in result.problem, and there is no covariance. The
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
    // Also for a parameter without a measurement, whose last step may have room on one side only
    const auto side = [&](std::size_t k) { return stencilOf(ranges, k, x_min[k], steps[k]).sign; };

    std::vector<MixedStencil> pairs;
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = i + 1; j < n; ++j) {
            if(steps[i] == 0. || steps[j] == 0.) {
                continue; // a parameter without room is flat: there is no covariance
            }
            const int si = side(i);
            const int sj = side(j);
            pairs.push_back(
                {.i = i,
                 .j = j,
                 .central = si == 0 && sj == 0,
                 .di = (si == 0 ? 1. : si) * steps[i],
                 .dj = (sj == 0 ? 1. : sj) * steps[j]}
            );
        }
    }

    Matrix hessian(n, std::vector<double>(n, 0.));
    for(std::size_t j = 0; j < n; ++j) {
        hessian[j][j] = hessian_diag[j];
    }
    // What the diagonal and one round of pairs take at most (the count the algorithm announces)
    const std::size_t max_evaluations = (2 * n * MAX_STEP_ROUNDS) + (4 * pairs.size());
    std::vector<MixedStencil> unmeasured;
    while(not pairs.empty()) {
        std::vector<std::vector<double>> points;
        for(MixedStencil const &pair : pairs) {
            pair.appendPoints(x_min, points);
        }
        const std::vector<double> values = eval_fn(points);
        std::vector<MixedStencil> again;
        for(std::size_t k = 0; k < pairs.size(); ++k) {
            MixedStencil pair = pairs[k];
            const std::span<const double> f = std::span(values).subspan(4 * k, 4);
            const std::optional<double> v = pair.curvature(f, f_min);
            if(not v) {
                pair.di /= 10.;
                pair.dj /= 10.;
                again.push_back(pair);
            }
            else if(pair.shows(hessian_diag[pair.i], hessian_diag[pair.j], roundingOf(f_min, f))) {
                hessian[pair.i][pair.j] = *v;
                hessian[pair.j][pair.i] = *v;
            }
            else {
                unmeasured.push_back(pair); // still smaller steps show less
            }
        }
        pairs = std::move(again);
        if(result.n_evaluations + (4 * pairs.size()) > max_evaluations) {
            break;
        }
    }
    unmeasured.append_range(pairs);
    if(not unmeasured.empty()) {
        std::string names;
        for(MixedStencil const &pair : unmeasured) {
            names += std::format("{}({}, {})", names.empty() ? "" : ", ", pair.i, pair.j);
        }
        result.problem = std::format(
            "no mixed curvature could be measured for the parameter pair(s) {}: beside the point "
            "the "
            "objective has no valid value (an invalid candidate, the worst case, an infinity or "
            "NaN), "
            "and at smaller steps either none or a difference that is lost in its rounding",
            names
        );
        return hessian;
    }

    if(judgeHessian(result, hessian)) {
        fillCovariance(result, hessian, opts.up);
    }
    return hessian;
}

/******************************************************************************/
/**
 * @brief estimate() phase 4: the MINOS bounds. For each parameter j and each side, the distance from
 * x_min[j] to where the profile of the objective (minimised over all other parameters within their
 * ranges, GProfile) reaches f_min + UP, bracketed from the profiled error outwards and bisected (profileCrossing()). A side
 * whose range ends first is AT_LIMIT with the distance to the limit; one whose profile could not be
 * re-minimised is NOT_CONVERGED; neither is a valid bound. minos_valid only if every side CROSSED. The
 * other parameters that are at an end of their range there are recorded for each side.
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
    const ProfileContext context =
        profileContext(eval_fn, x_min, ranges, steps, hessian, result.covariance, opts.up, f_min);

    result.minos_error_low.assign(n, 0.);
    result.minos_error_high.assign(n, 0.);
    result.minos_low_others_at_bound.assign(n, {});
    result.minos_high_others_at_bound.assign(n, {});
    bool all_crossed = true;
    for(std::size_t j = 0; j < n; ++j) {
        const double sigma = result.parameter_errors[j];
        for(const bool high : {false, true}) {
            GProfile profile(context, {j});
            const auto [status, distance] = profileCrossing(
                [&profile](double t) { return profile({t}); },
                x_min[j],
                sigma,
                high ? ranges.upper[j] : ranges.lower[j],
                target
            );
            (high ? result.minos_high_status : result.minos_low_status)[j] = status;
            (high ? result.minos_error_high : result.minos_error_low)[j] = distance;
            if(status == MinosStatus::CROSSED || status == MinosStatus::AT_LIMIT) {
                (high ? result.minos_high_others_at_bound : result.minos_low_others_at_bound)[j] =
                    profile.othersAtBound();
            }
            all_crossed = all_crossed && status == MinosStatus::CROSSED;
        }
    }
    result.minos_valid = all_crossed;
}

/******************************************************************************/
/**
 * @brief estimate() phase 3: the check of the quadratic model F ~ f_min + 1/2 dx^T H dx along the axes
 * of the error ellipsoid, where it predicts f_min + UP.
 *
 * With a valid covariance the axes are the eigenvectors v of the Hessian, each end at
 * x_min +- sqrt(2 UP / lambda) v; otherwise the parameter axes, each end at x_min +- the
 * parameter-fixed error (a parameter without positive curvature has no axis, its ends are
 * NOT_COMPUTED). The axes are ordered from the longest. Every end within the ranges is evaluated, in
 * one batch, and its rise (f - f_min) / UP recorded; an end outside a range is not evaluated
 * (OUT_OF_RANGE). The largest |rise - 1| over the measured ends decides whether the model holds within
 * opts.ellipse_tolerance.
 *
 * @param hessian The full Hessian (used only with a valid covariance)
 */
void GHesseError::checkEllipse(
    GHesseErrorResult &result,
    eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    double f_min,
    GHesseErrorOptions const &opts,
    Matrix const &hessian
) {
    const std::size_t n = x_min.size();
    const Ranges ranges{.lower = opts.lower, .upper = opts.upper};
    fillEllipseAxes(result, hessian, opts.up);

    // The ends of each axis with a length, those in the ranges evaluated as one batch
    std::vector<std::vector<double>> points;
    std::vector<std::pair<std::size_t, bool>> ends; // (axis, + end) of each point
    for(std::size_t a = 0; a < n; ++a) {
        EllipseAxis &axis = result.ellipse_axes[a];
        if(std::ranges::all_of(axis.displacement, [](double d) { return d == 0.; })) {
            continue;
        }
        for(const bool high : {false, true}) {
            std::vector<double> p = x_min;
            for(std::size_t k = 0; k < n; ++k) {
                p[k] += (high ? 1. : -1.) * axis.displacement[k];
            }
            if(ranges.containsPoint(p)) {
                points.push_back(std::move(p));
                ends.emplace_back(a, high);
            }
            else {
                (high ? axis.status_high : axis.status_low) = EllipseEndStatus::OUT_OF_RANGE;
            }
        }
    }
    const std::vector<double> values = points.empty() ? std::vector<double>{} : eval_fn(points);
    result.ellipse_max_deviation = 0.;
    for(std::size_t k = 0; k < ends.size(); ++k) {
        const auto [a, high] = ends[k];
        EllipseAxis &axis = result.ellipse_axes[a];
        const double rise = (values[k] - f_min) / opts.up;
        (high ? axis.rise_high : axis.rise_low) = rise;
        (high ? axis.status_high : axis.status_low) = EllipseEndStatus::MEASURED;
        const double deviation = std::abs(rise - 1.);
        result.ellipse_max_deviation = std::isfinite(deviation)
                                         ? std::max(result.ellipse_max_deviation, deviation)
                                         : std::numeric_limits<double>::infinity();
    }
    result.ellipse_holds =
        not ends.empty() && result.ellipse_max_deviation <= opts.ellipse_tolerance;
}

/******************************************************************************/
/**
 * @brief estimate() phase 5: the profile contours of the pairs of opts.contour_pairs at each level
 * of opts.contour_levels.
 *
 * A contour of (i, j) at level k: opts.contour_points rays from x_min in the plane of i and j, in the
 * directions d = L (cos phi, sin phi) for phi = 2 pi m / N, where L is the Cholesky factor of the 2x2
 * block of the covariance of i and j (radius 1 is the HESSE ellipse of the pair, the profile of a
 * parabola reaches level k at radius sqrt(k)). Along each ray the profile -- the objective minimized
 * over all other parameters within their ranges (GProfile, with i and j held) -- is followed to where it reaches
 * f_min + k UP (profileCrossing(), from radius sqrt(k)). A ray that reaches the end of the range of i or
 * j first ends there (AT_LIMIT: the contour is cut at that end, never continued outside it); a point
 * not found is NaN with its state. The points are ordered by phi and closed by the first one.
 *
 * @param hessian The full Hessian (positive definite: the covariance is valid)
 */
// NOLINTNEXTLINE(readability-function-size) -- one loop over pairs, levels and rays, sharing the profile context
void GHesseError::computeContours(
    GHesseErrorResult &result,
    eval_fn_t const &eval_fn,
    std::vector<double> const &x_min,
    double f_min,
    GHesseErrorOptions const &opts,
    std::vector<double> const &steps,
    Matrix const &hessian
) {
    const Ranges ranges{.lower = opts.lower, .upper = opts.upper};
    const ProfileContext context =
        profileContext(eval_fn, x_min, ranges, steps, hessian, result.covariance, opts.up, f_min);
    const Matrix &v = result.covariance;
    constexpr double NOT_FOUND = std::numeric_limits<double>::quiet_NaN();

    for(const auto &[i, j] : opts.contour_pairs) {
        Gem::Common::checkThat(
            i < x_min.size() && j < x_min.size() && i != j,
            "GHesseError: a contour needs two different parameters of the ",
            x_min.size(),
            "; given ",
            i,
            " and ",
            j
        );
        // The Cholesky factor of the covariance of the pair, V_pair = L L^T
        const double l00 = std::sqrt(v[i][i]);
        const double l10 = v[i][j] / l00;
        const double l11 = std::sqrt(std::max(v[j][j] - (l10 * l10), 0.));
        for(const double level : opts.contour_levels) {
            ParameterContour contour;
            contour.first = i;
            contour.second = j;
            contour.level = level;
            for(std::size_t m = 0; m < opts.contour_points; ++m) {
                const double phi = 2. * std::numbers::pi * static_cast<double>(m) /
                                   static_cast<double>(opts.contour_points);
                const double di = l00 * std::cos(phi);
                const double dj = (l10 * std::cos(phi)) + (l11 * std::sin(phi));
                // The radius at which the ray leaves the range of i or j
                double limit = std::numeric_limits<double>::infinity();
                for(const auto &[k, d] : {std::pair{i, di}, std::pair{j, dj}}) {
                    if(d > 0.) {
                        limit = std::min(limit, (ranges.upper[k] - x_min[k]) / d);
                    }
                    else if(d < 0.) {
                        limit = std::min(limit, (ranges.lower[k] - x_min[k]) / d);
                    }
                }
                GProfile profile(context, {i, j});
                const auto [status, r] = profileCrossing(
                    [&](double radius) {
                        // The end of a range is reached by the radius limit up to rounding
                        return profile(
                            {ranges.clamp(i, x_min[i] + (radius * di)),
                             ranges.clamp(j, x_min[j] + (radius * dj))}
                        );
                    },
                    0.,
                    std::sqrt(level),
                    limit,
                    f_min + (level * opts.up)
                );
                const bool found =
                    status == MinosStatus::CROSSED || status == MinosStatus::AT_LIMIT;
                contour.first_values.push_back(
                    found ? ranges.clamp(i, x_min[i] + (r * di)) : NOT_FOUND
                );
                contour.second_values.push_back(
                    found ? ranges.clamp(j, x_min[j] + (r * dj)) : NOT_FOUND
                );
                contour.status.push_back(status);
                contour.others_at_bound.push_back(
                    found ? profile.othersAtBound() : std::vector<std::size_t>{}
                );
            }
            if(not contour.status.empty()) {
                contour.first_values.push_back(contour.first_values.front());
                contour.second_values.push_back(contour.second_values.front());
                contour.status.push_back(contour.status.front());
                contour.others_at_bound.push_back(contour.others_at_bound.front());
            }
            result.contours.push_back(std::move(contour));
        }
    }
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
