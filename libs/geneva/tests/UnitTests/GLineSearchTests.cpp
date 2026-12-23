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

/**
 * GLineSearch, the line search of the gradient algorithms (conjugate gradient descent and L-BFGS):
 * along a descent direction it takes the lowest of the trial steps that decrease the function
 * sufficiently. The cases check the step on a sphere and along a Rosenbrock ray, the search for
 * longer and for shorter steps than the expected one, the last trial at the minimum of a parabola, the
 * limits of the length and of the number of trials, and the refusal of a direction that does not
 * descend. A red means that the gradient
 * algorithms take steps that do not decrease their function, or none at all.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstddef>
#include <ranges>
#include <vector>

#include "geneva/oa/GLineSearch.hpp"

using namespace Gem::Geneva::OptimizationAlgorithms;

namespace {

/** @brief A sphere objective f(x) = sum x_i^2. */
double sphere(std::vector<double> const &x) {
    double s = 0.;
    for(double const v : x) {
        s += v * v;
    }
    return s;
}

/** @brief The 2D Rosenbrock objective. */
double rosenbrock(std::vector<double> const &x) {
    const double a = 1. - x[0];
    const double b = x[1] - x[0] * x[0];
    return a * a + 100. * b * b;
}

/** @brief A batch evaluator over @p f: the values of a list of points. */
template <typename F>
GLineSearch::eval_fn_t batchOf(F f) {
    return [f](std::vector<std::vector<double>> const &points) {
        return points | std::views::transform(f) | std::ranges::to<std::vector<double>>();
    };
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "GLineSearch: backtracks to a sufficient-decrease step on a sphere",
    "[geneva][linesearch]"
) {
    // f(x) = x0^2 + x1^2 ; at (1,1) the gradient is (2,2) and the steepest-descent direction is (-2,-2).
    const std::vector<double> x0{1., 1.};
    const std::vector<double> dir{-2., -2.};
    const double f0 = sphere(x0);                  // = 2
    const double g0_dot_dir = 2. * -2. + 2. * -2.; // grad . dir = -8

    GLineSearch const ls;
    auto const r = Gem::Geneva::OptimizationAlgorithms::GLineSearch::search(
        batchOf(sphere),
        x0,
        dir,
        f0,
        g0_dot_dir
    );

    REQUIRE(r.success);
    CHECK(r.alpha > 0.);
    CHECK(r.f_new < f0); // strictly decreased
    // The exact 1D minimum along this ray is at alpha = 0.5 (the origin); the expected alpha = 1
    // overshoots and fails Armijo, so the search must have gone to shorter lengths.
    CHECK(r.alpha < 1.);
    CHECK(r.n_evaluations >= 1u);
}

TEST_CASE("GLineSearch: rejects a non-descent direction", "[geneva][linesearch]") {
    // grad . dir > 0 -- an ascent direction; no positive step can satisfy Armijo.
    GLineSearch const ls;
    auto const r = Gem::Geneva::OptimizationAlgorithms::GLineSearch::search(
        batchOf(sphere),
        {1., 1.},
        {2., 2.},
        sphere({1., 1.}),
        +8.
    );

    CHECK_FALSE(r.success);
    CHECK(r.alpha == 0.);
    CHECK(r.f_new == sphere({1., 1.})); // unchanged
}

TEST_CASE("GLineSearch: finds a decreasing step along a Rosenbrock ray", "[geneva][linesearch]") {
    // At (-1, 1): grad = (-4, 0); steepest-descent direction (4, 0).
    const std::vector<double> x0{-1., 1.};
    const std::vector<double> dir{4., 0.};
    const double f0 = rosenbrock(x0);             // = 4
    const double g0_dot_dir = -4. * 4. + 0. * 0.; // = -16

    GLineSearch const ls;
    auto r = Gem::Geneva::OptimizationAlgorithms::GLineSearch::search(
        batchOf(rosenbrock),
        x0,
        dir,
        f0,
        g0_dot_dir
    );

    REQUIRE(r.success);
    CHECK(r.f_new < f0);
    // The accepted point really is x0 + alpha*dir with the reported value.
    const std::vector<double> expected{x0[0] + r.alpha * dir[0], x0[1] + r.alpha * dir[1]};
    CHECK(r.x_new == expected);
    CHECK(std::abs(r.f_new - rosenbrock(r.x_new)) < 1.e-9);
}

TEST_CASE("GLineSearch: goes on with longer steps while they are better", "[geneva][linesearch]") {
    // f(10 - alpha) = (10 - alpha)^2: the expected length 1 decreases the value from 100 to 81, the
    // minimum lies at length 10. Guards against taking a step only because it is good enough.
    std::vector<std::size_t> rounds;
    std::vector<double> lengths;
    auto const r = GLineSearch::search(
        [&](std::vector<std::vector<double>> const &points) {
            rounds.push_back(points.size());
            for(auto const &p : points) {
                lengths.push_back(10. - p[0]);
            }
            return batchOf(sphere)(points);
        },
        {10.},
        {-1.},
        100.,
        -20.
    );

    REQUIRE(r.success);
    // The series around 1, of which the longest length is the best; then longer ones, none of them
    // better; then the minimum of the parabola, which is that of a quadratic function
    CHECK(rounds == std::vector<std::size_t>{4, 4, 1});
    CHECK(lengths == std::vector<double>{4., 1., 0.25, 0.0625, 16., 64., 256., 1024., 10.});
    CHECK(r.alpha == 10.);
    CHECK(r.f_new == 0.);
    CHECK(r.n_evaluations == lengths.size());
}

TEST_CASE("GLineSearch: takes the lowest trial and not the longest", "[geneva][linesearch]") {
    // Along f = alpha^2 - 2 alpha the lengths 1.9 and 0.475 both decrease the value sufficiently
    GLineSearchOptions opts;
    opts.alpha_init = 0.475;
    auto const f = [](std::vector<double> const &x) { return (x[0] * x[0]) - (2. * x[0]); };
    auto const r = GLineSearch::search(batchOf(f), {0.}, {1.}, 0., -2., opts);
    REQUIRE(r.success);
    CHECK(std::abs(r.alpha - 1.) < 1e-12);

    // Where the parabola does not improve on the series, the best trial of the series is kept
    auto const kink = [](std::vector<double> const &x) { return std::abs(x[0] - 0.475); };
    auto const k = GLineSearch::search(batchOf(kink), {0.}, {1.}, 0.475, -1., opts);
    REQUIRE(k.success);
    CHECK(k.alpha == 0.475);
    CHECK(k.f_new == 0.);
}

TEST_CASE("GLineSearch: a trial equal to the start is no step", "[geneva][linesearch]") {
    // The decrease the Armijo condition asks for is below the resolution of the value 1, so that the
    // limit is 1 as well. A search that took such a trial would go on for ever at the same value.
    auto const flat = [](std::vector<double> const &) { return 1.; };
    auto const r = GLineSearch::search(batchOf(flat), {0.}, {1.}, 1., -1e-15);
    CHECK_FALSE(r.success);
    CHECK(r.alpha == 0.);
    CHECK(r.x_new == std::vector{0.});
}

TEST_CASE("GLineSearch: keeps the limits of the length and of the trials", "[geneva][linesearch]") {
    auto const probes = GENERATE(std::size_t{1}, std::size_t{3}, std::size_t{4});
    CAPTURE(probes);
    GLineSearchOptions opts;
    opts.probes_per_round = probes;

    // A function that falls for ever: the length ends at alpha_max or with the trials
    auto const slope = [](std::vector<double> const &x) { return -x[0]; };
    opts.alpha_max = 50.;
    auto const longest = GLineSearch::search(batchOf(slope), {0.}, {1.}, 0., -1., opts);
    REQUIRE(longest.success);
    CHECK(longest.alpha == 50.);
    opts.alpha_init = 1000.; // above the limit
    CHECK(GLineSearch::search(batchOf(slope), {0.}, {1.}, 0., -1., opts).alpha == 50.);
    opts = GLineSearchOptions{.probes_per_round = probes};
    auto const unlimited = GLineSearch::search(batchOf(slope), {0.}, {1.}, 0., -1., opts);
    CHECK(unlimited.n_evaluations >= opts.max_probes);
    CHECK(unlimited.n_evaluations <= opts.max_probes + probes - 1);

    // A function that rises although its slope claims a descent: no trial passes
    auto const rise = [](std::vector<double> const &x) { return x[0]; };
    opts.alpha_min = 0.;
    auto const spent = GLineSearch::search(batchOf(rise), {0.}, {1.}, 0., -1., opts);
    CHECK_FALSE(spent.success);
    CHECK(spent.x_new == std::vector{0.});
    CHECK(spent.n_evaluations >= opts.max_probes);
    CHECK(spent.n_evaluations <= opts.max_probes + probes - 1);
    opts.alpha_min = 0.01;
    auto const shortest = GLineSearch::search(batchOf(rise), {0.}, {1.}, 0., -1., opts);
    CHECK_FALSE(shortest.success);
    // 1, 1/4, 1/16 and 1/64, and 4 where a round has room for a longer one
    CHECK(shortest.n_evaluations == (probes > 1 ? 5U : 4U));
}
