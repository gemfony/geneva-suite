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

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <numeric>
#include <random>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "geneva/oa/GHesseError.hpp"

#include "GBatchOf.hpp"

using namespace Gem::Geneva::OptimizationAlgorithms;
using Gem::Tests::batchOf;

/******************************************************************************/

TEST_CASE("GHesseError: parameter-fixed errors on a separable quadratic", "[geneva][hesse]") {
    // f(x) = 0.5*(a x0^2 + b x1^2); Hessian = diag(a, b); minimum at the origin.
    const double a = 2.;
    const double b = 8.;
    auto const f = [a, b](std::vector<double> const &x) {
        return 0.5 * (a * x[0] * x[0] + b * x[1] * x[1]);
    };

    const std::vector<double> x_min{0., 0.};
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        x_min,
        f(x_min),
        {1.e-2, 1.e-2}
    );

    REQUIRE(r.valid);
    // sigma_j = sqrt(2 * UP / H_jj), UP defaults to 1.
    CHECK(std::abs(r.parameter_errors[0] - std::sqrt(2. / a)) < 1.e-6);
    CHECK(std::abs(r.parameter_errors[1] - std::sqrt(2. / b)) < 1.e-6);
    // condition number = max/min curvature = b/a.
    CHECK(std::abs(r.condition_number - b / a) < 1.e-6);
    CHECK_FALSE(r.covariance_valid); // diagonal estimate only by default
}

TEST_CASE("GHesseError: full covariance captures correlations", "[geneva][hesse]") {
    // f(x) = 0.5*(x0^2 + x1^2 + x0 x1); Hessian H = [[1, 0.5], [0.5, 1]].
    // H^-1 = (4/3) * [[1, -0.5], [-0.5, 1]]; V = 2 * H^-1 = [[8/3, -4/3], [-4/3, 8/3]].
    auto const f = [](std::vector<double> const &x) {
        return 0.5 * (x[0] * x[0] + x[1] * x[1] + x[0] * x[1]);
    };

    const std::vector<double> x_min{0., 0.};
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        x_min,
        f(x_min),
        {1.e-2, 1.e-2},
        opts
    );

    REQUIRE(r.valid);
    REQUIRE(r.covariance_valid);
    CHECK(std::abs(r.covariance[0][0] - 8. / 3.) < 1.e-4);
    CHECK(std::abs(r.covariance[1][1] - 8. / 3.) < 1.e-4);
    CHECK(std::abs(r.covariance[0][1] - (-4. / 3.)) < 1.e-4);
    // The profiled (correlation-aware) error sqrt(V_jj) exceeds the parameter-fixed sqrt(2/H_jj)=sqrt(2).
    CHECK(std::abs(r.parameter_errors[0] - std::sqrt(8. / 3.)) < 1.e-4);
    CHECK(r.parameter_errors[0] > std::sqrt(2.));
}

TEST_CASE("GHesseError: UP scales the errors", "[geneva][hesse]") {
    // For -logL-like objectives UP = 0.5; the error scales as sqrt(UP).
    auto const f = [](std::vector<double> const &x) { return 0.5 * (x[0] * x[0]); };
    GHesseErrorOptions up_half;
    up_half.up = 0.5;
    const auto r1 = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0.},
        f({0.}),
        {1.e-2}
    );
    const auto r2 = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0.},
        f({0.}),
        {1.e-2},
        up_half
    );
    REQUIRE(r1.valid);
    REQUIRE(r2.valid);
    CHECK(std::abs(r2.parameter_errors[0] / r1.parameter_errors[0] - std::sqrt(0.5)) < 1.e-6);
}

TEST_CASE("GHesseError: flat / non-minimum directions are flagged", "[geneva][hesse]") {
    // A saddle in x1 (negative curvature): no usable error for that parameter.
    auto const f = [](std::vector<double> const &x) { return 0.5 * (x[0] * x[0] - x[1] * x[1]); };
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0., 0.},
        f({0., 0.}),
        {1.e-2, 1.e-2}
    );
    REQUIRE(r.valid); // x0 has positive curvature
    CHECK(r.parameter_errors[0] > 0.);
    CHECK(r.parameter_errors[1] == 0.); // x1 curvature non-positive -> no error
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(MINOS): symmetric bounds on a separable quadratic",
    "[geneva][hesse][minos]"
) {
    // f = 0.5*(a x0^2 + b x1^2). Separable -> the profile along each axis equals the axis itself, so
    // the MINOS bounds equal the symmetric HESSE error sqrt(2*UP/H_jj) on both sides.
    const double a = 2.;
    const double b = 8.;
    auto const f = [a, b](std::vector<double> const &x) {
        return 0.5 * (a * x[0] * x[0] + b * x[1] * x[1]);
    };

    GHesseErrorOptions opts;
    opts.minos = true;
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0., 0.},
        0.,
        {1.e-2, 1.e-2},
        opts
    );

    REQUIRE(r.valid);
    REQUIRE(r.minos_valid);
    CHECK(std::abs(r.minos_error_low[0] - std::sqrt(2. / a)) < 3.e-2);
    CHECK(std::abs(r.minos_error_high[0] - std::sqrt(2. / a)) < 3.e-2);
    CHECK(std::abs(r.minos_error_low[1] - std::sqrt(2. / b)) < 3.e-2);
    CHECK(std::abs(r.minos_error_high[1] - std::sqrt(2. / b)) < 3.e-2);
    CHECK(
        std::abs(r.minos_error_low[0] - r.minos_error_high[0]) < 1.e-2
    ); // symmetric for a quadratic
}

TEST_CASE(
    "GHesseError(MINOS): profiles correlations (re-minimises the other parameter)",
    "[geneva][hesse][minos]"
) {
    // f = 0.5*(x0^2 + x1^2 + x0 x1). The PROFILED error along x0 (re-minimising x1) is sqrt(V_00) =
    // sqrt(8/3) ~ 1.633, strictly larger than the parameter-fixed sqrt(2). MINOS must recover the
    // profiled bound -- this verifies the inner re-minimiser actually runs.
    auto const f = [](std::vector<double> const &x) {
        return 0.5 * (x[0] * x[0] + x[1] * x[1] + x[0] * x[1]);
    };

    GHesseErrorOptions opts;
    opts.minos = true;
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0., 0.},
        0.,
        {1.e-2, 1.e-2},
        opts
    );

    REQUIRE(r.valid);
    REQUIRE(r.minos_valid);
    const double profiled = std::sqrt(8. / 3.);
    CHECK(std::abs(r.minos_error_high[0] - profiled) < 4.e-2);
    CHECK(std::abs(r.minos_error_low[0] - profiled) < 4.e-2);
    CHECK(r.minos_error_high[0] > std::sqrt(2.)); // strictly above the parameter-fixed error
}

TEST_CASE(
    "GHesseError(MINOS): captures an asymmetric (non-parabolic) minimum",
    "[geneva][hesse][minos]"
) {
    // f(x) = 0.5 x^2 + 0.1 x^3 (single parameter). The cubic makes f rise FASTER for x>0 than for x<0,
    // so the high-side MINOS bound is smaller than the low-side one (symmetric HESSE would miss this).
    auto const f = [](std::vector<double> const &x) {
        return 0.5 * x[0] * x[0] + 0.1 * x[0] * x[0] * x[0];
    };

    GHesseErrorOptions opts;
    opts.minos = true;
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0.},
        0.,
        {1.e-2},
        opts
    );

    REQUIRE(r.valid);
    REQUIRE(r.minos_valid);
    CHECK(r.minos_error_low[0] > r.minos_error_high[0] + 0.2); // clearly asymmetric
    CHECK(std::abs(r.minos_error_high[0] - 1.263) < 2.e-2);
    CHECK(std::abs(r.minos_error_low[0] - 1.757) < 2.e-2);
}

TEST_CASE(
    "GHesseError(MINOS): an unbracketable direction is reported invalid and not fabricated",
    "[geneva][hesse][minos]"
) {
    // f(x) = c x^2 / (1 + x^2) has POSITIVE curvature at
    // the minimum (so a symmetric HESSE error exists and the parameter is attempted) but is bounded above
    // by c. With c < UP (=1) the profiled objective can NEVER rise by UP, so neither MINOS side can bracket
    // the crossing. Such a result is reported INVALID: a best-effort distance marked minos_valid ==
    // true would be a fabricated confidence interval.
    const double c = 0.3;
    auto const f = [c](std::vector<double> const &x) {
        return c * x[0] * x[0] / (1. + x[0] * x[0]);
    };

    GHesseErrorOptions opts;
    opts.minos = true;
    const auto r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
        batchOf(f),
        {0.},
        0.,
        {1.e-2},
        opts
    );

    REQUIRE(r.valid); // positive curvature at the minimum -> a symmetric error exists
    CHECK(r.parameter_errors[0] > 0.);
    CHECK_FALSE(r.minos_valid); // ... but the UP crossing is unbracketable -> MINOS is not usable
    CHECK(
        r.minos_error_low[0] == 0.
    ); // a failed side is left at the 0 sentinel, not a fabricated bound
    CHECK(r.minos_error_high[0] == 0.);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a centre a few errors off is flagged also on a large objective",
    "[geneva][hesse]"
) {
    // -ln L of 1e6 plus a parabola with the error 1 (UP 0.5), the centre 3 errors from the minimum:
    // a probe is better by about 0.3, far above the tolerance, which is a fraction of UP plus the
    // rounding of 1e6 -- not a fraction of |f_min|. A red means that a large objective hides a centre
    // that is not the minimum.
    auto const f = [](std::vector<double> const &x) { return 1e6 + (0.5 * x[0] * x[0]); };
    GHesseErrorOptions opts;
    opts.up = 0.5;
    const auto r = GHesseError::estimate(batchOf(f), {3.}, f({3.}), {1e-2}, opts);
    REQUIRE(r.valid);
    CHECK(r.minimum_not_reached);
    CHECK(r.better_value < r.f_min - 0.1);
    REQUIRE(r.better_point.size() == 1);
    CHECK(r.better_point[0] < 3.);

    // At the minimum nothing is flagged, although the rounding of 1e6 moves every probe
    const auto at_min = GHesseError::estimate(batchOf(f), {0.}, f({0.}), {1e-2}, opts);
    CHECK_FALSE(at_min.minimum_not_reached);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: the step of each parameter is adapted to the objective",
    "[geneva][hesse]"
) {
    // f = sqrt(1 + (x/s)^2) - 1 is a parabola of curvature 1/s^2 near 0 and linear beyond s. With
    // UP 0.5 its error is s. A first step far beyond s (2, as a fixed fraction of a range of 2e4
    // would give, s = 1e-3) and one far below it (4e-4 for s = 1) are both adapted until f rises by
    // about step_target UP, where the second difference is the curvature to about 1 %. A red means
    // that the error depends on the width of the range instead of on the objective.
    for(auto const &[s, first_step] : {std::pair{1e-3, 2.}, std::pair{1., 4e-4}}) {
        CAPTURE(s, first_step);
        auto const f = [s](std::vector<double> const &x) {
            return std::sqrt(1. + ((x[0] / s) * (x[0] / s))) - 1.;
        };
        GHesseErrorOptions opts;
        opts.up = 0.5;
        opts.lower = {-2. * s};
        opts.upper = {2. * s};
        if(s == 1e-3) {
            opts.lower = {-1e4};
            opts.upper = {1e4};
        }
        const auto r = GHesseError::estimate(batchOf(f), {0.}, 0., {first_step}, opts);
        REQUIRE(r.valid);
        CHECK(std::abs(r.parameter_errors[0] / s - 1.) < 0.03);
    }
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a parameter at a bound is measured one-sided and marked; MINOS stops at the "
    "limit",
    "[geneva][hesse]"
) {
    // f = (x + 1)^2 on [0, 5], the centre at the bound 0: no probe leaves the range, the curvature
    // 2 is measured one-sided (error 1 with UP 1, not the tiny error of a probe folded back into the
    // range), and the parameter is marked. f = x^2 on [-0.5, 5]: the low MINOS bound reaches the
    // limit before the crossing at -1 and says so; the high one crosses at 1. A red means a bound
    // turned into a wrong error, or a limit into a crossing.
    auto const shifted = [](std::vector<double> const &x) { return (x[0] + 1.) * (x[0] + 1.); };
    GHesseErrorOptions opts;
    opts.lower = {0.};
    opts.upper = {5.};
    const auto r = GHesseError::estimate(batchOf(shifted), {0.}, 1., {1e-2}, opts);
    REQUIRE(r.valid);
    REQUIRE(r.at_bound.size() == 1);
    CHECK(r.at_bound[0]);
    CHECK(std::abs(r.parameter_errors[0] - 1.) < 1e-6);

    auto const parabola = [](std::vector<double> const &x) { return x[0] * x[0]; };
    GHesseErrorOptions minos;
    minos.minos = true;
    minos.lower = {-0.5};
    minos.upper = {5.};
    const auto m = GHesseError::estimate(batchOf(parabola), {0.}, 0., {1e-2}, minos);
    REQUIRE(m.valid);
    CHECK_FALSE(m.at_bound[0]);
    CHECK(m.minos_low_status[0] == MinosStatus::AT_LIMIT);
    CHECK(std::abs(m.minos_error_low[0] - 0.5) < 1e-12);
    CHECK(m.minos_high_status[0] == MinosStatus::CROSSED);
    CHECK(std::abs(m.minos_error_high[0] - 1.) < 1e-6);
    CHECK_FALSE(m.minos_valid);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(MINOS): profiles of strongly correlated parameters converge",
    "[geneva][hesse][minos]"
) {
    // f = 1/2 x^T C^-1 x with C = [[1, rho], [rho, 1]], rho = 0.999 and UP 0.5: the covariance is C,
    // and the profile of a parabola is a parabola, so every MINOS bound is sqrt(C_jj) = 1. The profile
    // has to re-minimise along a valley 45 times longer than wide. A red means a profile that stops
    // short of its minimum and so a bound that is too short.
    constexpr double RHO = 0.999;
    const double det = 1. - (RHO * RHO);
    auto const f = [det](std::vector<double> const &x) {
        return 0.5 * ((x[0] * x[0]) - (2. * RHO * x[0] * x[1]) + (x[1] * x[1])) / det;
    };
    GHesseErrorOptions opts;
    opts.up = 0.5;
    opts.minos = true;
    const auto r = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-2, 1e-2}, opts);
    REQUIRE(r.covariance_valid);
    CHECK(
        std::abs((r.covariance[0][1] / (r.parameter_errors[0] * r.parameter_errors[1])) - RHO) <
        1e-6
    );
    REQUIRE(r.minos_valid);
    for(std::size_t j = 0; j < 2; ++j) {
        CAPTURE(j);
        CHECK(std::abs(r.minos_error_low[j] - 1.) < 1e-6);
        CHECK(std::abs(r.minos_error_high[j] - 1.) < 1e-6);
    }
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a Hessian that is not positive definite gives no covariance",
    "[geneva][hesse]"
) {
    // 1/2 x^T H x with H^-1 = [[1, 2, 0], [2, 1, 0], [0, 0, 1]]: the inverse has a positive diagonal,
    // but H is indefinite (a saddle). So is [[1, 2], [2, 1]], whose diagonal is positive. Neither may
    // yield a covariance or profiled errors; the reason is stated. A red means a saddle reported
    // with valid-looking errors.
    const auto quadratic = [](const std::vector<std::vector<double>> &h) {
        return [h](std::vector<double> const &x) {
            double s = 0.;
            for(std::size_t i = 0; i < x.size(); ++i) {
                for(std::size_t j = 0; j < x.size(); ++j) {
                    s += 0.5 * x[i] * h[i][j] * x[j];
                }
            }
            return s;
        };
    };
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    // H = inverse of [[1, 2, 0], [2, 1, 0], [0, 0, 1]]
    const auto reviewer = GHesseError::estimate(
        batchOf(quadratic({{-1. / 3., 2. / 3., 0.}, {2. / 3., -1. / 3., 0.}, {0., 0., 1.}})),
        {0., 0., 0.},
        0.,
        {1e-2, 1e-2, 1e-2},
        opts
    );
    CHECK_FALSE(reviewer.covariance_valid);
    CHECK(reviewer.covariance.empty());
    CHECK(reviewer.problem.contains("not positive definite"));
    CHECK(reviewer.parameter_errors[0] == 0.); // negative curvature: no error
    CHECK(std::abs(reviewer.parameter_errors[2] - std::sqrt(2.)) < 1e-6); // parameter-fixed

    const auto saddle = GHesseError::estimate(
        batchOf(quadratic({{1., 2.}, {2., 1.}})),
        {0., 0.},
        0.,
        {1e-2, 1e-2},
        opts
    );
    CHECK_FALSE(saddle.covariance_valid);
    CHECK(saddle.problem.contains("not positive definite"));
    CHECK(saddle.condition_from_eigenvalues);
    CHECK(saddle.condition_number == 0.);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a flat combination of parameters is found by the eigenvalues",
    "[geneva][hesse]"
) {
    // f = (a + b)^2 determines a + b only: the diagonal curvatures are equal (their ratio 1 looks
    // perfectly conditioned) but the Hessian is singular -- no covariance, the reason stated. With
    // 1e-6 (a - b)^2 added the condition number is the ratio of the eigenvalues, 4 / 4e-6. A red means
    // that a degenerate fit is reported as well conditioned.
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    auto const flat = [](std::vector<double> const &x) { return (x[0] + x[1]) * (x[0] + x[1]); };
    const auto r = GHesseError::estimate(batchOf(flat), {0., 0.}, 0., {1e-2, 1e-2}, opts);
    CHECK_FALSE(r.covariance_valid);
    CHECK(r.problem.contains("singular"));
    CHECK(r.condition_number == 0.);

    auto const nearly = [](std::vector<double> const &x) {
        return ((x[0] + x[1]) * (x[0] + x[1])) + (1e-6 * (x[0] - x[1]) * (x[0] - x[1]));
    };
    const auto n = GHesseError::estimate(batchOf(nearly), {0., 0.}, 0., {1e-2, 1e-2}, opts);
    REQUIRE(n.covariance_valid);
    CHECK(n.condition_from_eigenvalues);
    CHECK(std::abs(n.condition_number / 1e6 - 1.) < 1e-2);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(MINOS): profiles of a correlated non-parabolic objective converge",
    "[geneva][hesse][minos]"
) {
    // f(a, b) = 50 (a - b)^2 + 2 (e^a - 1 - a): a and b strongly correlated along a skewed valley.
    // The profile of a re-minimises b to b = a, so it is 2 (e^a - 1 - a) and its crossings of UP 1
    // solve e^a - 1 - a = 1/2 -- found here by bisection. The profile of b is found here by a
    // golden-section minimisation over a at each b, and its crossings by bisection. MINOS must find
    // all four within 1e-5 of the error. A red means a profile whose Newton steps stop at the
    // accuracy of their differences and are taken for unconverged, or for converged too early.
    auto const f = [](std::vector<double> const &x) {
        return (50. * (x[0] - x[1]) * (x[0] - x[1])) + (2. * (std::exp(x[0]) - 1. - x[0]));
    };
    const auto bisect = [](auto g, double inside, double outside) {
        for(std::size_t it = 0; it < 200; ++it) {
            const double mid = 0.5 * (inside + outside);
            (g(mid) < 0. ? inside : outside) = mid;
        }
        return 0.5 * (inside + outside);
    };
    const auto profile_b = [&f](double b) {
        double lo = b - 3.;
        double hi = b + 3.;
        const double r = (std::sqrt(5.) - 1.) / 2.;
        for(std::size_t it = 0; it < 200; ++it) {
            const double m1 = hi - (r * (hi - lo));
            const double m2 = lo + (r * (hi - lo));
            (f({m1, b}) < f({m2, b}) ? hi : lo) = (f({m1, b}) < f({m2, b}) ? m2 : m1);
        }
        return f({0.5 * (lo + hi), b});
    };
    const auto profile_a = [](double a) { return 2. * (std::exp(a) - 1. - a); };
    const std::array<double, 2> ref_a{
        -bisect([&](double a) { return profile_a(a) - 1.; }, 0., -10.),
        bisect([&](double a) { return profile_a(a) - 1.; }, 0., 10.)
    };
    const std::array<double, 2> ref_b{
        -bisect([&](double b) { return profile_b(b) - 1.; }, 0., -10.),
        bisect([&](double b) { return profile_b(b) - 1.; }, 0., 10.)
    };
    REQUIRE(ref_a[0] > ref_a[1] * 1.1); // the reference itself is skewed

    GHesseErrorOptions opts;
    opts.minos = true;
    const auto r = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-2, 1e-2}, opts);
    REQUIRE(r.covariance_valid);
    CHECK(r.minos_low_status[0] == MinosStatus::CROSSED);
    CHECK(r.minos_high_status[0] == MinosStatus::CROSSED);
    CHECK(r.minos_low_status[1] == MinosStatus::CROSSED);
    CHECK(r.minos_high_status[1] == MinosStatus::CROSSED);
    REQUIRE(r.minos_valid);
    CHECK(std::abs(r.minos_error_low[0] - ref_a[0]) < 1e-5 * r.parameter_errors[0]);
    CHECK(std::abs(r.minos_error_high[0] - ref_a[1]) < 1e-5 * r.parameter_errors[0]);
    CHECK(std::abs(r.minos_error_low[1] - ref_b[0]) < 1e-5 * r.parameter_errors[1]);
    CHECK(std::abs(r.minos_error_high[1] - ref_b[1]) < 1e-5 * r.parameter_errors[1]);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(ellipse): a quadratic rises by UP at the ends of every principal axis",
    "[geneva][hesse][ellipse]"
) {
    // f = 1/2 x^T H x with H = [[4, 2], [2, 3]]: the ends of the principal axes lie on x^T H x = 2 UP,
    // where f rises by exactly UP; the axes are the eigenvectors of H, the longer first (the smaller
    // eigenvalue). With UP 0.5 the same holds in units of UP. A red means axes that are not those of
    // the covariance, or a rise not measured relative to UP.
    auto const f = [](std::vector<double> const &x) {
        return 0.5 * ((4. * x[0] * x[0]) + (4. * x[0] * x[1]) + (3. * x[1] * x[1]));
    };
    for(const double up : {1., 0.5}) {
        CAPTURE(up);
        GHesseErrorOptions opts;
        opts.full_covariance = true;
        opts.ellipse_check = true;
        opts.up = up;
        const auto r = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-2, 1e-2}, opts);
        REQUIRE(r.covariance_valid);
        CHECK(r.ellipse_from_covariance);
        REQUIRE(r.ellipse_axes.size() == 2);
        for(const auto &axis : r.ellipse_axes) {
            CHECK(axis.status_low == EllipseEndStatus::MEASURED);
            CHECK(axis.status_high == EllipseEndStatus::MEASURED);
            CHECK(std::abs(axis.rise_low - 1.) < 1e-9);
            CHECK(std::abs(axis.rise_high - 1.) < 1e-9);
            CHECK(std::abs(f(axis.displacement) - up) < 1e-9 * up);
        }
        const auto length = [](const std::vector<double> &d) { return std::hypot(d[0], d[1]); };
        CHECK(length(r.ellipse_axes[0].displacement) > length(r.ellipse_axes[1].displacement));
        // The axes are orthogonal: eigenvectors of a symmetric matrix
        const auto &d0 = r.ellipse_axes[0].displacement;
        const auto &d1 = r.ellipse_axes[1].displacement;
        CHECK(std::abs((d0[0] * d1[0]) + (d0[1] * d1[1])) < 1e-9);
        CHECK(r.ellipse_max_deviation < 1e-9);
        CHECK(r.ellipse_holds);
    }
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(ellipse): a quartic fails the check on the parameter axes without a covariance",
    "[geneva][hesse][ellipse]"
) {
    // f = x0^2 + x1^2 + x0^4: along x0 the rise at the parameter-fixed error (about 1) exceeds UP by
    // about x0^4, nearly 1; along x1 it is UP. Without a full Hessian the axes are the parameter axes,
    // ends at +- the parameter-fixed errors, the longest first: x1 (the quartic adds to the curvature
    // of x0 over the step of its differences), and each rise is f there. An end outside a range is
    // not evaluated. A red means a check that passes a model that does not hold, measures elsewhere
    // than at the ends of the axes, or evaluates outside a range.
    auto const f = [](std::vector<double> const &x) {
        return (x[0] * x[0]) + (x[1] * x[1]) + (x[0] * x[0] * x[0] * x[0]);
    };
    GHesseErrorOptions opts;
    opts.ellipse_check = true;
    const auto r = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-3, 1e-3}, opts);
    REQUIRE(r.valid);
    CHECK_FALSE(r.ellipse_from_covariance);
    REQUIRE(r.ellipse_axes.size() == 2);
    REQUIRE(r.parameter_errors[1] > r.parameter_errors[0]);
    for(std::size_t a = 0; a < 2; ++a) {
        CAPTURE(a);
        const std::size_t p = 1 - a; // the parameter of the axis
        const auto &d = r.ellipse_axes[a].displacement;
        CHECK(d[p] == r.parameter_errors[p]);
        CHECK(d[a] == 0.);
        CHECK(std::abs(r.ellipse_axes[a].rise_high - f(d)) < 1e-12);
        CHECK(std::abs(r.ellipse_axes[a].rise_low - f({-d[0], -d[1]})) < 1e-12);
    }
    CHECK(std::abs(r.ellipse_axes[0].rise_high - 1.) < 1e-6);
    CHECK(r.ellipse_axes[1].rise_high > 1.8);
    CHECK(std::abs(r.ellipse_max_deviation - (r.ellipse_axes[1].rise_high - 1.)) < 1e-12);
    CHECK_FALSE(r.ellipse_holds);

    // x0 limited to [-0.5, 0.5]: both ends of its axis lie outside and are not evaluated
    opts.lower = {-0.5, -10.};
    opts.upper = {0.5, 10.};
    const auto cut = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-3, 1e-3}, opts);
    REQUIRE(cut.ellipse_axes.size() == 2);
    CHECK(cut.ellipse_axes[1].status_low == EllipseEndStatus::OUT_OF_RANGE);
    CHECK(cut.ellipse_axes[1].status_high == EllipseEndStatus::OUT_OF_RANGE);
    CHECK(cut.ellipse_axes[0].status_high == EllipseEndStatus::MEASURED);
    CHECK(cut.ellipse_max_deviation < 1e-6);
    CHECK(cut.ellipse_holds); // only the measured ends count
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(contour): the contour of a quadratic is its covariance ellipse closed and cut at "
    "a limit",
    "[geneva][hesse][contour]"
) {
    // f = 1/2 x^T H x of three parameters: the profile of (x0, x1), x2 minimized, is a quadratic with
    // the inverse of the 2x2 block of the covariance, so each point of the contour at level k lies on
    // p^T V_01^-1 p = k. The points run around the minimum in one direction, and the last one closes the
    // contour. With x0 limited above, the points beyond are cut at the limit (AT_LIMIT), none outside.
    // A red means a contour that is not the profile, leaves a range, or is not ordered.
    const std::array<std::array<double, 3>, 3> h{{{4., 2., 1.}, {2., 3., 0.5}, {1., 0.5, 2.}}};
    auto const f = [&h](std::vector<double> const &x) {
        double s = 0.;
        for(std::size_t i = 0; i < 3; ++i) {
            for(std::size_t j = 0; j < 3; ++j) {
                s += 0.5 * x[i] * h[i][j] * x[j];
            }
        }
        return s;
    };
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    opts.contour_pairs = {{0, 1}};
    opts.contour_levels = {1., 4.};
    opts.contour_points = 24;
    const auto r = GHesseError::estimate(batchOf(f), {0., 0., 0.}, 0., {1e-2, 1e-2, 1e-2}, opts);
    REQUIRE(r.covariance_valid);
    REQUIRE(r.contours.size() == 2);
    const auto &v = r.covariance;
    const double det = (v[0][0] * v[1][1]) - (v[0][1] * v[0][1]);
    for(const auto &c : r.contours) {
        CAPTURE(c.level);
        CHECK(c.first == 0);
        CHECK(c.second == 1);
        REQUIRE(c.status.size() == 25);
        CHECK(c.first_values.front() == c.first_values.back());
        CHECK(c.second_values.front() == c.second_values.back());
        double turned = 0.;
        for(std::size_t m = 0; m < c.status.size(); ++m) {
            CHECK(c.status[m] == MinosStatus::CROSSED);
            const double x = c.first_values[m];
            const double y = c.second_values[m];
            const double q = ((v[1][1] * x * x) - (2. * v[0][1] * x * y) + (v[0][0] * y * y)) / det;
            CHECK(std::abs(q - c.level) < 1e-6 * c.level);
            if(m > 0) {
                const double step = std::remainder(
                    std::atan2(y, x) - std::atan2(c.second_values[m - 1], c.first_values[m - 1]),
                    2. * std::numbers::pi
                );
                CHECK(step > 0.); // counter-clockwise, point after point
                turned += step;
            }
        }
        CHECK(std::abs(turned - (2. * std::numbers::pi)) < 1e-9);
    }

    // x0 at most 0.5 sigma_0 above the minimum: the points beyond are on the limit
    const double limit = 0.5 * std::sqrt(v[0][0]);
    opts.lower = {-10., -10., -10.};
    opts.upper = {limit, 10., 10.};
    opts.contour_levels = {1.};
    const auto cut = GHesseError::estimate(batchOf(f), {0., 0., 0.}, 0., {1e-2, 1e-2, 1e-2}, opts);
    REQUIRE(cut.contours.size() == 1);
    const auto &c = cut.contours.front();
    std::size_t at_limit = 0;
    for(std::size_t m = 0; m < c.status.size(); ++m) {
        CHECK(c.first_values[m] <= limit);
        if(c.status[m] == MinosStatus::AT_LIMIT) {
            ++at_limit;
            CHECK(std::abs(c.first_values[m] - limit) < 1e-12);
            const double x = c.first_values[m];
            const double y = c.second_values[m];
            const double q = ((v[1][1] * x * x) - (2. * v[0][1] * x * y) + (v[0][0] * y * y)) / det;
            CHECK(q <= 1. + 1e-9); // the profile at the limit is still below the level
        }
        else {
            CHECK(c.status[m] == MinosStatus::CROSSED);
        }
    }
    CHECK(at_limit > 0);
    CHECK(at_limit < c.status.size() / 2);
}

/******************************************************************************/

TEST_CASE("GHesseError: a point without a value is no point without curvature", "[geneva][hesse]") {
    // f = 50 x^2 + 50 y^2 + 60 x y has the profiled errors 0.177 and the covariance -0.0188. Around its
    // minimum a region has no valid value: the worst case, an infinity or NaN. Guards against such a
    // value entering a difference, whose infinite quotient then counted as a curvature of 0: an
    // error of 0, or a correlation of 0 in a covariance called valid.
    auto const f = [](double x, double y) { return (50. * x * x) + (50. * y * y) + (60. * x * y); };
    GHesseErrorOptions full;
    full.full_covariance = true;
    auto const reference = GHesseError::estimate(
        batchOf([&](std::vector<double> const &p) { return f(p[0], p[1]); }),
        {0., 0.},
        0.,
        {1e-2, 1e-2},
        full
    );
    REQUIRE(reference.covariance_valid);
    CHECK(std::abs(reference.covariance[0][1] + 0.01875) < 1e-6);

    for(double const none :
        {std::numeric_limits<double>::max(),
         std::numeric_limits<double>::infinity(),
         -std::numeric_limits<double>::infinity(),
         std::numeric_limits<double>::quiet_NaN()}) {
        CAPTURE(none);
        std::size_t n = 0;
        auto const estimate = [&](auto const &valid, GHesseErrorOptions const &opts) {
            return GHesseError::estimate(
                batchOf([&](std::vector<double> const &p) {
                    ++n;
                    return valid(p[0], p[1]) ? f(p[0], p[1]) : none;
                }),
                {0., 0.},
                0.,
                {1e-2, 1e-2},
                opts
            );
        };

        // One quadrant without a value, up to the minimum: the pair is named, no covariance
        auto const pair = estimate([](double x, double y) { return x <= 0. || y <= 0.; }, full);
        CHECK(pair.valid);
        CHECK_FALSE(pair.covariance_valid);
        CHECK(pair.covariance.empty());
        CHECK(pair.problem.contains("(0, 1)"));
        CHECK(std::abs(pair.parameter_errors[0] - 0.1 * std::sqrt(2.)) < 1e-6);
        CHECK(n == pair.n_evaluations);
        CHECK(n <= 24 + 4); // what an algorithm announces for two parameters

        // Half the plane without a value: the parameter is named, and the other has its error
        for(bool const with_covariance : {false, true}) {
            GHesseErrorOptions opts;
            opts.full_covariance = with_covariance;
            auto const half = estimate([](double, double y) { return y <= 0.; }, opts);
            CHECK(half.valid);
            CHECK_FALSE(half.covariance_valid);
            CHECK(half.problem.contains("parameter(s) 1:"));
            CHECK(half.parameter_errors[1] == 0.);
            CHECK(std::abs(half.parameter_errors[0] - 0.1 * std::sqrt(2.)) < 1e-6);
        }

        // The region begins within the first steps: smaller ones measure the same as without it
        auto const near = estimate([](double x, double y) { return x + y <= 6e-3; }, full);
        CHECK(near.problem.empty());
        REQUIRE(near.covariance_valid);
        CHECK(std::abs(near.covariance[0][0] - reference.covariance[0][0]) < 1e-5);
        CHECK(std::abs(near.covariance[0][1] - reference.covariance[0][1]) < 1e-5);

        // The point itself has none
        auto const at_none = GHesseError::estimate(
            batchOf([&](std::vector<double> const &) { return none; }),
            {0., 0.},
            none,
            {1e-2, 1e-2},
            full
        );
        CHECK_FALSE(at_none.valid);
        CHECK(at_none.problem.contains("no valid value at the point"));
    }
}

/******************************************************************************/

TEST_CASE("GHesseError: the last measured curvature of a parameter stands", "[geneva][hesse]") {
    // A parabola with the error s that has no value beyond an edge between the first step and s. The
    // first steps are measured and too small; a larger one meets the edge. Guards against that step
    // taking the curvature away again: one edge in six was reported as a parameter without an error.
    std::mt19937_64 engine(std::random_device{}());
    constexpr double FIRST = 1e-4;
    for(double const f0 : {0., 1e6}) {
        for(double const s : {0.003, 0.01, 0.03, 0.1, 0.3}) {
            for(int k = 0; k < 200; ++k) {
                double const edge =
                    FIRST *
                    std::pow(s / FIRST, std::uniform_real_distribution<double>(0., 1.)(engine));
                CAPTURE(f0, s, edge);
                auto const f = [&](std::vector<double> const &p) {
                    return p[0] > edge ? std::numeric_limits<double>::max()
                                       : f0 + (p[0] * p[0] / (s * s));
                };
                auto const r = GHesseError::estimate(batchOf(f), {0.}, f0, {FIRST});
                CHECK(r.problem.empty());
                CHECK(std::abs(r.parameter_errors[0] / s - 1.) < 0.05);
            }
        }
    }
}

/******************************************************************************/

TEST_CASE("GHesseError: a step between rounding and no value is tried", "[geneva][hesse]") {
    // The error is 0.1 on top of the value 1e8. The rise at the first step, 1e-4, is lost in the rounding,
    // and at ten times that step the objective has no value. Guards against the two steps being tried in
    // turn until the rounds are used up: a step between them measures the curvature.
    auto const f = [](std::vector<double> const &p) {
        return p[0] > 5e-4 ? std::numeric_limits<double>::max() : 1e8 + (p[0] * p[0] / 0.01);
    };
    auto const r = GHesseError::estimate(batchOf(f), {0.}, 1e8, {1e-4});
    CHECK(r.problem.empty());
    CHECK(std::abs(r.parameter_errors[0] / 0.1 - 1.) < 0.05);
}

/******************************************************************************/

TEST_CASE("GHesseError: the side of a parameter is that of its measurement", "[geneva][hesse]") {
    // x at 0.8 in [0, 1]: the first step has room on one side only, and its rise is far above the target.
    // The next step has room on both, and there the objective is flat or has no value, so that the first
    // one stands. Guards against the pairs taking the side of the later step and leaving the range.
    double const none = std::numeric_limits<double>::max();
    for(double const near : {1., none}) {
        CAPTURE(near);
        GHesseErrorOptions opts;
        opts.full_covariance = true;
        opts.minos = true;
        opts.lower = {0., -10.};
        opts.upper = {1., 10.};
        auto const f = [near](std::vector<double> const &p) {
            double const x = p[0] - 0.8;
            double const beside = x == 0. ? 1. : near;
            return (std::abs(x) < 0.1 ? beside : 1. + (1e4 * x * x)) + (p[1] * p[1]);
        };
        GHesseErrorResult r;
        CHECK_NOTHROW(r = GHesseError::estimate(batchOf(f), {0.8, 0.}, 1., {0.5, 0.1}, opts));
        REQUIRE(r.at_bound.size() == 2);
        CHECK(r.at_bound[0]);
        CHECK_FALSE(r.at_bound[1]);
        CHECK(r.parameter_errors[0] > 0.);
    }
}

/******************************************************************************/

TEST_CASE("GHesseError: a step beyond the measured one marks no bound", "[geneva][hesse]") {
    // The first step has room on both sides and is measured; a larger one has room on one side only and
    // meets no value there. Guards against the parameter being reported as one-sided at a bound.
    double const none = std::numeric_limits<double>::max();
    GHesseErrorOptions opts;
    opts.lower = {-0.004};
    opts.upper = {5.};
    auto const f = [none](std::vector<double> const &p) {
        return p[0] > 0.005 ? none : p[0] * p[0] / 0.09;
    };
    auto const r = GHesseError::estimate(batchOf(f), {0.}, 0., {1e-3}, opts);
    REQUIRE(r.at_bound.size() == 1);
    CHECK_FALSE(r.at_bound[0]);
    CHECK(std::abs(r.parameter_errors[0] - 0.3) < 1e-6);
}

/******************************************************************************/

TEST_CASE("GHesseError: a parameter that was never measured is at no bound", "[geneva][hesse]") {
    // The objective does not depend on the first parameter, whose step grows until it has room on one
    // side only. Guards against a report that this parameter, in the middle of its range, was measured
    // one-sided at a bound, and against a pair with it that leaves the range.
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    opts.lower = {0., 0.};
    opts.upper = {1., 1.};
    auto const f = [](std::vector<double> const &p) { return 100. * (p[1] - 0.5) * (p[1] - 0.5); };
    GHesseErrorResult r;
    REQUIRE_NOTHROW(r = GHesseError::estimate(batchOf(f), {0.4, 0.5}, 0., {1e-3, 1e-3}, opts));
    REQUIRE(r.at_bound.size() == 2);
    CHECK_FALSE(r.at_bound[0]);
    CHECK_FALSE(r.at_bound[1]);
    CHECK(r.parameter_errors[0] == 0.);
    CHECK(std::abs(r.parameter_errors[1] - 0.1) < 1e-6);
    CHECK_FALSE(r.covariance_valid);
}

/******************************************************************************/

TEST_CASE("GHesseError: a small negative curvature may be noise", "[geneva][hesse]") {
    // A parabola with the error 1 and a ripple of 1e-5 UP, a thousandth of the rise aimed at. At the
    // first step the ripple falls by more than the parabola rises. Guards against the parameter being
    // reported as without a minimum by that one measurement, before the step has grown to the rise.
    auto const rippled = [](double sign) {
        return [sign](std::vector<double> const &p) {
            return (sign * p[0] * p[0]) + (1e-5 * std::cos(p[0] * std::numbers::pi / 1e-3));
        };
    };
    auto const minimum = GHesseError::estimate(batchOf(rippled(1.)), {0.}, 1e-5, {1e-3});
    CHECK(minimum.valid);
    CHECK(std::abs(minimum.parameter_errors[0] - 1.) < 0.01);

    // A maximum stays one, however small the first step is
    for(double const first_step : {1e-3, 1e-5}) {
        CAPTURE(first_step);
        auto const maximum = GHesseError::estimate(batchOf(rippled(-1.)), {0.}, 1e-5, {first_step});
        CHECK_FALSE(maximum.valid);
        CHECK(maximum.parameter_errors[0] == 0.);
    }
}

/******************************************************************************/

namespace {
/** A parabola x^T H x / 2 whose parameters have ranges around its minimum 0 */
struct BoundedParabola {
    std::vector<std::vector<double>> h; ///< The Hessian
    std::vector<double> lower;          ///< The lower ends of the ranges
    std::vector<double> upper;          ///< The upper ends

    /** @brief The value @param x The point @return It */
    double operator()(std::vector<double> const &x) const {
        double s = 0.;
        for(std::size_t i = 0; i < x.size(); ++i) {
            for(std::size_t j = 0; j < x.size(); ++j) {
                s += 0.5 * x[i] * h[i][j] * x[j];
            }
        }
        return s;
    }

    /**
     * @brief The exact minimum over the parameters from number k on within their ranges: that of the
     * lowest of the parabolas that are left when each of them is put to either end or is free
     * @param x The values of the others @param order The parameters, the fixed ones first
     * @param n_fixed The number of the fixed ones @return The minimum
     */
    [[nodiscard]] double
    profile(std::vector<double> x, std::vector<std::size_t> order, std::size_t n_fixed) const {
        if(n_fixed == order.size()) {
            return (*this)(x);
        }
        double lowest = std::numeric_limits<double>::max();
        // The minimum over all that are left without a look at the ranges, by relaxation
        std::vector<double> free = x;
        for(int sweep = 0; sweep < 2000; ++sweep) {
            for(std::size_t a = n_fixed; a < order.size(); ++a) {
                std::size_t const k = order[a];
                double slope = 0.;
                for(std::size_t j = 0; j < free.size(); ++j) {
                    slope += h[k][j] * free[j];
                }
                free[k] -= slope / h[k][k];
            }
        }
        if(std::ranges::all_of(order | std::views::drop(n_fixed), [&](std::size_t k) {
               return free[k] >= lower[k] && free[k] <= upper[k];
           })) {
            return (*this)(free);
        }
        for(std::size_t a = n_fixed; a < order.size(); ++a) {
            auto fixed = order;
            std::swap(fixed[a], fixed[n_fixed]);
            std::size_t const k = order[a];
            for(double const end : {lower[k], upper[k]}) {
                x[k] = end;
                lowest = std::min(lowest, profile(x, fixed, n_fixed + 1));
            }
        }
        return lowest;
    }

    /** @brief The options of an estimate with these ranges, UP 0.5 @return They */
    [[nodiscard]] GHesseErrorOptions options() const {
        GHesseErrorOptions opts;
        opts.up = 0.5;
        opts.lower = lower;
        opts.upper = upper;
        return opts;
    }
};
} // namespace

TEST_CASE(
    "GHesseError(MINOS): another parameter that reaches its bound rests there",
    "[geneva][hesse][minos]"
) {
    // The profile is the minimum over the others within their ranges, computed here by trying every set
    // of ends. Guards against a side that is reported as not converged, or at a wrong place, because
    // the Newton step leads another parameter out of its range.
    struct Case {
        std::string name;
        BoundedParabola f;
        std::vector<std::size_t> high_others; ///< At their bound at the high side of parameter 0
        std::vector<std::size_t> low_others;  ///< At the low side
    };
    for(auto const &c : std::vector<Case>{
            {"two parameters",
             {.h = {{1., 0.8}, {0.8, 1.}}, .lower = {-10., -0.05}, .upper = {10., 10.}},
             {1},
             {}},
            {"both others rest",
             {.h = {{2., 1., -1.}, {1., 3., 0.5}, {-1., 0.5, 2.}},
              .lower = {-10., -0.05, -10.},
              .upper = {10., 10., 0.1}},
             {1, 2},
             {}},
            // Parameter 1 reaches its bound first and leaves it once parameter 2 rests at its own
            {"one leaves its bound again",
             {.h = {{4., -1., 5.}, {-1., 5., -4.}, {5., -4., 9.}},
              .lower = {-10., -0.1, -0.2},
              .upper = {10., 0.2, 0.1}},
             {2},
             {2}}
        }) {
        CAPTURE(c.name);
        std::size_t const n = c.f.h.size();
        auto opts = c.f.options();
        opts.minos = true;
        std::vector<double> const x_min(n, 0.);
        auto const r =
            GHesseError::estimate(batchOf(c.f), x_min, 0., std::vector<double>(n, 1e-3), opts);
        REQUIRE(r.covariance_valid);
        CHECK(r.minos_high_others_at_bound[0] == c.high_others);
        CHECK(r.minos_low_others_at_bound[0] == c.low_others);
        for(std::size_t j = 0; j < n; ++j) {
            std::vector<std::size_t> order(n);
            std::ranges::iota(order, std::size_t{0});
            std::swap(order[0], order[j]);
            for(double const sign : {-1., 1.}) {
                CAPTURE(j, sign);
                auto const status = (sign > 0. ? r.minos_high_status : r.minos_low_status)[j];
                double const distance = (sign > 0. ? r.minos_error_high : r.minos_error_low)[j];
                std::vector<double> x(n, 0.);
                x[j] = sign * distance;
                double const value = c.f.profile(x, order, 1);
                if(status == MinosStatus::AT_LIMIT) {
                    CHECK(value <= 0.5);
                    CHECK(x[j] == (sign > 0. ? opts.upper : opts.lower)[j]);
                }
                else {
                    CHECK(status == MinosStatus::CROSSED);
                    CHECK(std::abs(value - 0.5) < 1e-6);
                }
            }
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(MINOS): a bound on the way of a function that is no parabola",
    "[geneva][hesse][minos]"
) {
    // A bent valley, whose bottom y = x + 0.3 x^2 leaves the range of y at 0.3. Guards against a crossing
    // that differs from that of a fine scan over y.
    auto const f = [](std::vector<double> const &p) {
        double const beside = p[1] - p[0] - (0.3 * p[0] * p[0]);
        return (20. * beside * beside) + (p[0] * p[0]);
    };
    GHesseErrorOptions opts;
    opts.minos = true;
    opts.lower = {-2., -2.};
    opts.upper = {2., 0.3};
    auto const r = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-3, 1e-3}, opts);
    REQUIRE(r.minos_high_status.size() == 2);
    REQUIRE(r.minos_high_status[0] == MinosStatus::CROSSED);
    CHECK(r.minos_high_others_at_bound[0] == std::vector<std::size_t>{1});
    CHECK(r.minos_low_status[0] == MinosStatus::CROSSED);
    CHECK(r.minos_low_others_at_bound[0].empty());
    auto const scanned = [&f](double x) {
        constexpr std::size_t N = 23000; // steps of 1e-4 from -2 to 0.3
        double lowest = std::numeric_limits<double>::max();
        for(std::size_t k = 0; k <= N; ++k) {
            lowest = std::min(lowest, f({x, 0.3 - (1e-4 * static_cast<double>(k))}));
        }
        return lowest;
    };
    CHECK(std::abs(scanned(r.minos_error_high[0]) - 1.) < 1e-5);
    CHECK(std::abs(scanned(-r.minos_error_low[0]) - 1.) < 1e-5);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError(contour): a contour where a third parameter reaches its bound",
    "[geneva][hesse][contour]"
) {
    // Part of the contour is the ellipse of the pair, the other part belongs to the parabola with the
    // third parameter at its bound. Guards against points of that part that are not found.
    BoundedParabola const f{
        .h = {{4., 2., 1.}, {2., 3., 0.5}, {1., 0.5, 2.}},
        .lower = {-10., -10., -0.05},
        .upper = {10., 10., 10.}
    };
    auto opts = f.options();
    opts.full_covariance = true;
    opts.contour_pairs = {{0, 1}};
    opts.contour_points = 24;
    auto const r = GHesseError::estimate(batchOf(f), {0., 0., 0.}, 0., {1e-3, 1e-3, 1e-3}, opts);
    REQUIRE(r.contours.size() == 1);
    auto const &c = r.contours.front();
    REQUIRE(c.others_at_bound.size() == c.status.size());
    std::size_t resting = 0;
    for(std::size_t m = 0; m < c.status.size(); ++m) {
        CAPTURE(m);
        CHECK(c.status[m] == MinosStatus::CROSSED);
        double const third =
            -((f.h[2][0] * c.first_values[m]) + (f.h[2][1] * c.second_values[m])) / f.h[2][2];
        bool const rests = third < f.lower[2];
        CHECK(
            c.others_at_bound[m] ==
            (rests ? std::vector<std::size_t>{2} : std::vector<std::size_t>{})
        );
        resting += rests ? 1 : 0;
        std::vector<double> const x{
            c.first_values[m],
            c.second_values[m],
            std::max(third, f.lower[2])
        };
        CHECK(std::abs(f(x) - 0.5) < 1e-6);
    }
    CHECK(resting > 0);
    CHECK(resting < c.status.size());
}

/******************************************************************************/

TEST_CASE("GHesseError: a mixed curvature made of rounding is none", "[geneva][hesse]") {
    // Errors 0.1768 and covariance -0.01875 for the correlation -0.6, on top of the value f0. In the
    // quadrant x, y > 0 the objective has values up to x + y = e only, so that the pair is measured with
    // small steps. Guards against steps so small that the difference is the rounding of f0: a correlation
    // of 0, or a saddle, that the objective does not have.
    struct Case {
        double f0;
        double e;
        bool measurable;
    };
    for(auto const &c : std::vector<Case>{
            {0., 1e-5, true},
            {1e3, 1e-4, true},
            {1e3, 1e-5, true},
            {1e7, 1e-3, true},
            {1e6, 1e-5, false},
            {1e7, 1e-4, false},
            {1e7, 1e-5, false},
            {1e8, 1e-4, false}
        }) {
        for(double const mixed : {60., 0.}) {
            CAPTURE(c.f0, c.e, mixed);
            GHesseErrorOptions opts;
            opts.full_covariance = true;
            auto const f = [&](std::vector<double> const &p) {
                double const x = p[0];
                double const y = p[1];
                return x > 0. && y > 0. && x + y > c.e
                         ? std::numeric_limits<double>::max()
                         : c.f0 + (50. * x * x) + (50. * y * y) + (mixed * x * y);
            };
            auto const r = GHesseError::estimate(batchOf(f), {0., 0.}, c.f0, {1e-2, 1e-2}, opts);
            CHECK(r.valid);
            CHECK(r.covariance_valid == c.measurable);
            if(c.measurable) {
                // Independent parameters have the difference 0, which is a measurement
                double const covariance = mixed == 0. ? 0. : -0.01875;
                CHECK(std::abs(r.covariance[0][1] - covariance) < 1e-4);
                CHECK(r.problem.empty());
            }
            else {
                CHECK(r.covariance.empty());
                CHECK(r.problem.contains("pair(s) (0, 1)"));
                CHECK(std::abs(r.parameter_errors[0] - 0.1 * std::sqrt(2.)) < 1e-3);
            }
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a MINOS side that ends where the values end is no bound",
    "[geneva][hesse]"
) {
    // f = 50 x^2 + 50 y^2: every bound lies at 0.1414. No value for x > 0.1: the profile of x does not
    // reach f_min + UP on the high side. For x > 0.2 every bound is found although the search meets
    // the region. Guards against the edge of the region reported as a crossing.
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    opts.minos = true;
    auto const estimate = [&opts](double edge) {
        return GHesseError::estimate(
            batchOf([edge](std::vector<double> const &p) {
                return p[0] > edge ? std::numeric_limits<double>::max()
                                   : 50. * ((p[0] * p[0]) + (p[1] * p[1]));
            }),
            {0., 0.},
            0.,
            {1e-2, 1e-2},
            opts
        );
    };
    auto const cut = estimate(0.1);
    REQUIRE(cut.covariance_valid);
    CHECK_FALSE(cut.minos_valid);
    CHECK(cut.minos_high_status[0] == MinosStatus::NOT_BRACKETED);
    CHECK(cut.minos_low_status[0] == MinosStatus::CROSSED);
    CHECK(cut.minos_high_status[1] == MinosStatus::CROSSED);
    CHECK(estimate(0.2).minos_valid);
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a well and a badly determined parameter are not singular",
    "[geneva][hesse]"
) {
    // Independent parameters whose errors differ by up to a factor of 1e8, and a correlated third one:
    // each has its error, its MINOS bounds and its correlation. Guards against the eigenvalues of
    // parameters in different units being compared, which called these a flat direction.
    for(double const small : {2e-5, 9e-6, 1e-7, 1e-9}) {
        CAPTURE(small);
        // x with the error 0.1; y and z with the error `small` / sqrt(1 - 0.6^2), correlated by -0.6
        auto const f = [small](std::vector<double> const &p) {
            double const x = p[0] / 0.1;
            double const y = p[1] / small;
            double const z = p[2] / small;
            return (x * x) + (y * y) + (z * z) + (1.2 * y * z);
        };
        GHesseErrorOptions opts;
        opts.full_covariance = true;
        opts.minos = true;
        opts.ellipse_check = true;
        auto const r = GHesseError::estimate(
            batchOf(f),
            {0., 0., 0.},
            0.,
            {1e-2, 0.1 * small, 0.1 * small},
            opts
        );
        CHECK(r.problem.empty());
        REQUIRE(r.covariance_valid);
        double const profiled = small / 0.8;
        CHECK(std::abs(r.parameter_errors[0] / 0.1 - 1.) < 1e-6);
        CHECK(std::abs(r.parameter_errors[1] / profiled - 1.) < 1e-6);
        CHECK(std::abs(r.parameter_errors[2] / profiled - 1.) < 1e-6);
        CHECK(std::abs(r.covariance[1][2] / (profiled * profiled) + 0.6) < 1e-6);
        CHECK(r.minos_valid);
        CHECK(r.ellipse_holds);
        CHECK(r.condition_number > 1e7);
        // No more than the digits of a double show (the eigenvalues differ by 1e16 for the smallest)
        CHECK(r.condition_number <= 1. / std::numeric_limits<double>::epsilon());
    }

    // The badly determined two are correlated: the axes of the ellipsoid lie between them. Guards against
    // eigenvectors whose rotation is left out as small beside the curvature of the third parameter.
    GHesseErrorOptions ellipse;
    ellipse.full_covariance = true;
    ellipse.ellipse_check = true;
    auto const tilted = [](std::vector<double> const &p) {
        double const z = p[2] / 1e-8;
        return (p[0] * p[0]) + (p[1] * p[1]) + (1.2 * p[0] * p[1]) + (z * z);
    };
    auto const e =
        GHesseError::estimate(batchOf(tilted), {0., 0., 0.}, 0., {1e-2, 1e-2, 1e-9}, ellipse);
    REQUIRE(e.covariance_valid);
    CHECK(e.ellipse_holds);
    // The longest axis: sqrt(2 UP / 0.8) along (1, -1) / sqrt(2), of either sign
    auto const axis = std::ranges::max(e.ellipse_axes, {}, [](auto const &x) {
                          return std::hypot(x.displacement[0], x.displacement[1]);
                      }).displacement;
    CHECK(std::abs(std::abs(axis[0]) - std::sqrt(1.25)) < 1e-6);
    CHECK(std::abs(axis[0] + axis[1]) < 1e-6);

    // A combination that is really undetermined is found in any units
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    auto const flat = [](std::vector<double> const &p) {
        double const sum = p[0] + (1e6 * p[1]);
        return sum * sum;
    };
    auto const r = GHesseError::estimate(batchOf(flat), {0., 0.}, 0., {1e-2, 1e-8}, opts);
    CHECK_FALSE(r.covariance_valid);
    CHECK(r.problem.contains("singular"));
    CHECK(r.condition_number == 0.);
}

/******************************************************************************/

TEST_CASE("GHesseError: MINOS bounds of a parameter known to many digits", "[geneva][hesse]") {
    // A parabola around 0.3 with an error down to 1e-11: the bounds are the error. Guards against a
    // search for the crossing that ends within 1e-10 of the value of the parameter, whatever its error
    for(double const sigma : {1e-2, 1e-8, 1e-10, 1e-11}) {
        CAPTURE(sigma);
        GHesseErrorOptions opts;
        opts.full_covariance = true;
        opts.minos = true;
        auto const r = GHesseError::estimate(
            batchOf([sigma](std::vector<double> const &x) {
                double const pull = (x[0] - 0.3) / sigma;
                return pull * pull;
            }),
            {0.3},
            0.,
            {0.1 * sigma},
            opts
        );
        REQUIRE(r.minos_valid);
        CHECK(std::abs(r.minos_error_low[0] / sigma - 1.) < 1e-4);
        CHECK(std::abs(r.minos_error_high[0] / sigma - 1.) < 1e-4);
    }
}

/******************************************************************************/

TEST_CASE(
    "GHesseError: a parameter without curvature is named and leaves no range",
    "[geneva][hesse]"
) {
    // Where the value does not rise the step grows until the farther probe is the end of the range. In
    // the coordinates of a genome, [-0.5, 0.5) without its upper end, that point rounded to the one
    // behind the end for about every sixth start. Guards against an exception instead of the answer that
    // the objective does not determine the parameter, and against a curvature made of rounding.
    std::mt19937_64 engine(std::random_device{}());
    double const last = std::nextafter(0.5, 0.);
    for(int k = 0; k < 400; ++k) {
        double const start =
            k == 0 ? -0.5 : std::uniform_real_distribution<double>(-0.5, last)(engine);
        for(bool const linear : {false, true}) {
            for(bool const full : {false, true}) {
                CAPTURE(start, linear, full);
                GHesseErrorOptions opts;
                opts.full_covariance = full;
                opts.lower = {-0.5, -0.5};
                opts.upper = {last, last};
                auto const f = [linear](std::vector<double> const &x) {
                    double const d = x[1] - 0.1;
                    return (linear ? 3. * x[0] : 1.) + (100. * d * d);
                };
                std::vector<double> const x{start, 0.1};
                GHesseErrorResult r;
                CHECK_NOTHROW(r = GHesseError::estimate(batchOf(f), x, f(x), {1e-4, 1e-4}, opts));
                CHECK(r.valid);
                CHECK_FALSE(r.covariance_valid);
                CHECK(r.parameter_errors[0] == 0.);
                CHECK(std::abs(r.parameter_errors[1] - 0.1) < 1e-6);
                CHECK(r.problem.contains("no curvature along the parameter(s) 0"));
                CHECK(r.problem.contains(full ? "singular" : "does not determine"));
            }
        }
    }
    // A range of one value leaves no room for a step
    GHesseErrorOptions fixed;
    fixed.full_covariance = true;
    fixed.lower = {-1., 0.5};
    fixed.upper = {1., 0.5};
    auto const parabola = [](std::vector<double> const &p) { return (p[0] * p[0]) + p[1]; };
    GHesseErrorResult one;
    CHECK_NOTHROW(
        one = GHesseError::estimate(batchOf(parabola), {0., 0.5}, 0.5, {1e-2, 1e-2}, fixed)
    );
    CHECK(std::abs(one.parameter_errors[0] - 1.) < 1e-6);
    CHECK(one.problem.contains("no curvature along the parameter(s) 1"));

    // Nothing but a constant
    GHesseErrorOptions opts;
    opts.lower = {-0.5};
    opts.upper = {last};
    auto const r = GHesseError::estimate(
        batchOf([](std::vector<double> const &) { return 1.; }),
        {-0.5},
        1.,
        {1e-4},
        opts
    );
    CHECK_FALSE(r.valid);
    CHECK(r.problem.contains("no parameter has a positive curvature; no curvature along"));
}

/******************************************************************************/

TEST_CASE("GHesseError: a profile beside a region without values stays finite", "[geneva][hesse]") {
    // The profile of x follows y to a point next to the region: one probe of the gradient there has no
    // value. Guards against a Newton step from an infinite gradient, which evaluated the objective at
    // infinity where the parameters have no bounds.
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    opts.minos = true;
    bool finite = true;
    auto const f = [&finite](std::vector<double> const &p) {
        finite = finite && std::isfinite(p[0]) && std::isfinite(p[1]);
        return p[0] > 0.1 + 1e-9 ? std::numeric_limits<double>::max()
                                 : (p[0] * p[0]) + (p[1] * p[1]) + (1.2 * p[0] * p[1]);
    };
    auto const r = GHesseError::estimate(batchOf(f), {0., 0.}, 0., {1e-3, 1e-3}, opts);
    CHECK(finite);
    CHECK(r.covariance_valid);
    CHECK(r.minos_high_status[0] == MinosStatus::NOT_BRACKETED);
}

/******************************************************************************/

TEST_CASE("GHesseError: a profile without a free parameter needs no inverse", "[geneva][hesse]") {
    // The covariance, 2 UP / H, lies below 1e-300 and is not inverted. MINOS with one parameter and the
    // contour of the only two evaluate the objective itself. Guards against bounds that are given up there.
    using Gem::Geneva::OptimizationAlgorithms::MinosStatus;
    auto const f = [](std::vector<double> const &x) {
        double sum = 0.;
        for(double const v : x) {
            sum += 1e302 * v * v;
        }
        return sum;
    };
    GHesseErrorOptions opts;
    opts.full_covariance = true;
    SECTION("MINOS with one parameter") {
        opts.minos = true;
        auto const r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
            batchOf(f),
            {0.},
            0.,
            {1e-151},
            opts
        );
        REQUIRE(r.covariance_valid);
        CHECK(r.minos_valid);
        CHECK(r.minos_low_status.at(0) == MinosStatus::CROSSED);
        CHECK(r.minos_high_status.at(0) == MinosStatus::CROSSED);
        CHECK(std::abs((r.minos_error_low.at(0) / 1e-151) - 1.) < 1e-6);
        CHECK(std::abs((r.minos_error_high.at(0) / 1e-151) - 1.) < 1e-6);
    }
    SECTION("the contour of the only two parameters") {
        opts.contour_pairs = {{0, 1}};
        opts.contour_points = 8;
        auto const r = Gem::Geneva::OptimizationAlgorithms::GHesseError::estimate(
            batchOf(f),
            {0., 0.},
            0.,
            {1e-151, 1e-151},
            opts
        );
        REQUIRE(r.covariance_valid);
        REQUIRE(r.contours.size() == 1);
        auto const &contour = r.contours[0];
        REQUIRE(contour.status.size() == 9); // the first point closes it
        for(std::size_t k = 0; k < contour.status.size(); ++k) {
            CAPTURE(k);
            CHECK(contour.status[k] == MinosStatus::CROSSED);
            double const radius =
                std::hypot(contour.first_values[k] / 1e-151, contour.second_values[k] / 1e-151);
            CHECK(std::abs(radius - 1.) < 1e-6);
        }
    }
}

/******************************************************************************/
// An estimate is part of a checkpoint; a field that its archive left out would be lost without a word
TEST_CASE(
    "GHesseError: a result with an axis and a contour survives an archive",
    "[geneva][hesse]"
) {
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    OA::GHesseErrorResult original;
    original.valid = true;
    original.up = 0.5;
    original.parameters = {1., 2.};
    original.f_min = -3.;
    original.parameter_errors = {0.1, 0.2};
    original.ellipse_axes = {
        {.displacement = {0.25, -0.5},
         .rise_low = 1.125,
         .rise_high = 0.875,
         .status_low = OA::EllipseEndStatus::MEASURED,
         .status_high = OA::EllipseEndStatus::OUT_OF_RANGE}
    };
    original.contours = {
        {.first = 1,
         .second = 2,
         .level = 4.,
         .first_values = {1., 2., 1.},
         .second_values = {3., 4., 3.},
         .status =
             {OA::MinosStatus::CROSSED, OA::MinosStatus::AT_LIMIT, OA::MinosStatus::NOT_BRACKETED},
         .others_at_bound = {{0}, {}, {0, 3}}}
    };
    original.minos_low_others_at_bound = {{1}, {}};
    original.minos_high_others_at_bound = {{}, {0}};
    for(auto const mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        CAPTURE(Gem::Common::enumName(mode));
        OA::GHesseErrorResult restored;
        Gem::Common::archiveFromString(
            "result",
            restored,
            Gem::Common::archiveToString("result", original, mode),
            mode
        );
        CHECK(restored.ellipse_axes == original.ellipse_axes);
        CHECK(restored.contours == original.contours);
        CHECK(restored.minos_low_others_at_bound == original.minos_low_others_at_bound);
        CHECK(restored.minos_high_others_at_bound == original.minos_high_others_at_bound);
        CHECK(restored.valid);
        CHECK(restored.up == original.up);
        CHECK(restored.parameters == original.parameters);
        CHECK(restored.f_min == original.f_min);
        CHECK(restored.parameter_errors == original.parameter_errors);
    }
}
