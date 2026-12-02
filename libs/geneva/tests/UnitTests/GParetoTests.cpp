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
 * The tools of multi-criterion optimization: the benchmark problems with a known Pareto front and the
 * hypervolume.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GParetoTools.hpp"

namespace Individuals = Gem::Geneva::Individuals;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Approx;
using Individuals::GParetoBenchmarkIndividual;
using Individuals::paretoBenchmark;

namespace {
/** The criteria of a benchmark individual at the given parameters */
std::vector<double> criteriaAt(paretoBenchmark problem, std::vector<double> const &x) {
    GParetoBenchmarkIndividual ind(problem, x.size());
    ind.assignValueVector<double>(x);
    ind.process();
    std::vector<double> f;
    for(std::size_t c = 0; c < ind.numberOfResults(); ++c) {
        f.push_back(ind.raw_fitness(c));
    }
    return f;
}
} // namespace

/******************************************************************************/

TEST_CASE("the ZDT problems evaluate as their formulas say", "[pareto]") {
    // On the front (x2 ... xn = 0, so g = 1): ZDT1 f2 = 1 - sqrt(f1), ZDT2 f2 = 1 - f1^2
    for(double const f1 : {0., 0.25, 0.64}) {
        auto const zdt1 = criteriaAt(paretoBenchmark::ZDT1, {f1, 0., 0., 0.});
        REQUIRE(zdt1.size() == 2);
        CHECK(zdt1[0] == Approx(f1));
        CHECK(zdt1[1] == Approx(1. - std::sqrt(f1)));
        auto const zdt2 = criteriaAt(paretoBenchmark::ZDT2, {f1, 0., 0., 0.});
        REQUIRE(zdt2.size() == 2);
        CHECK(zdt2[1] == Approx(1. - (f1 * f1)));
    }

    // Off the front: n = 4, x = (0.25, 0.5, 0.5, 0.5) -> g = 1 + 9 * 1.5 / 3 = 5.5
    auto const zdt1 = criteriaAt(paretoBenchmark::ZDT1, {0.25, 0.5, 0.5, 0.5});
    CHECK(zdt1[1] == Approx(5.5 * (1. - std::sqrt(0.25 / 5.5))));
    auto const zdt2 = criteriaAt(paretoBenchmark::ZDT2, {0.25, 0.5, 0.5, 0.5});
    CHECK(zdt2[1] == Approx(5.5 * (1. - ((0.25 / 5.5) * (0.25 / 5.5)))));
}

/******************************************************************************/

TEST_CASE("DTLZ2 evaluates as its formula says", "[pareto]") {
    // On the front (x3 ... xn = 0.5, so g = 0) the criteria lie on the unit sphere
    auto const corner = criteriaAt(paretoBenchmark::DTLZ2, {0., 0., 0.5, 0.5});
    REQUIRE(corner.size() == 3);
    CHECK(corner[0] == Approx(1.));
    CHECK(corner[1] == Approx(0.).margin(1e-12));
    CHECK(corner[2] == Approx(0.).margin(1e-12));

    auto const mid = criteriaAt(paretoBenchmark::DTLZ2, {0.5, 0.5, 0.5, 0.5});
    CHECK(mid[0] == Approx(0.5));
    CHECK(mid[1] == Approx(0.5));
    CHECK(mid[2] == Approx(std::sqrt(0.5)));
    CHECK((mid[0] * mid[0]) + (mid[1] * mid[1]) + (mid[2] * mid[2]) == Approx(1.));

    // Off the front: x3 = x4 = 0 -> g = 0.5, so the point lies on the sphere of radius 1.5
    auto const off = criteriaAt(paretoBenchmark::DTLZ2, {1. / 3., 0., 0., 0.});
    CHECK(off[0] == Approx(1.5 * std::cos(std::numbers::pi / 6.)));
    CHECK(off[1] == Approx(0.).margin(1e-12));
    CHECK(off[2] == Approx(1.5 * 0.5));
}

/******************************************************************************/

TEST_CASE("a benchmark problem refuses too few parameters", "[pareto]") {
    CHECK_THROWS_AS(
        GParetoBenchmarkIndividual(paretoBenchmark::ZDT1, 1),
        Gem::Common::gem_exception
    );
    CHECK_THROWS_AS(
        GParetoBenchmarkIndividual(paretoBenchmark::DTLZ2, 2),
        Gem::Common::gem_exception
    );
    CHECK(GParetoBenchmarkIndividual(paretoBenchmark::DTLZ2, 3).numberOfResults() == 3);
}

/******************************************************************************/

TEST_CASE("a benchmark individual keeps its problem through an archive", "[pareto]") {
    using mode = Gem::Common::serializationMode;
    for(auto const m : {mode::GEM_BINARY, mode::GEM_JSON}) {
        GParetoBenchmarkIndividual const original(paretoBenchmark::DTLZ2, 5);
        GParetoBenchmarkIndividual restored;
        restored.fromString(original.toString(m), m);
        CHECK(restored.getProblem() == paretoBenchmark::DTLZ2);
        CHECK(restored.parameterValues<double>().size() == 5);
    }
}

/******************************************************************************/

TEST_CASE("the hypervolume of two criteria is the area of the dominated staircase", "[pareto]") {
    // Three steps of the staircase below (4, 4): 3 * 1 + 2 * 1 + 1 * 1
    std::vector<std::vector<double>> points{{1., 3.}, {2., 2.}, {3., 1.}};
    CHECK(OA::hypervolume(points, {4., 4.}) == Approx(6.));

    // A dominated point, a repeated one and points not below the reference add nothing
    points.insert(points.end(), {{3., 3.}, {2., 2.}, {5., 0.}, {4., 0.5}});
    CHECK(OA::hypervolume(points, {4., 4.}) == Approx(6.));
    CHECK(OA::hypervolume({}, {4., 4.}) == 0.);

    // The convex ZDT1 front 1 - sqrt(f1), sampled densely, covers 2/3 of the unit square
    std::vector<std::vector<double>> front;
    constexpr std::size_t N = 2000;
    for(std::size_t i = 0; i < N; ++i) {
        double const f1 = static_cast<double>(i) / N;
        front.push_back({f1, 1. - std::sqrt(f1)});
    }
    CHECK(OA::hypervolume(front, {1., 1.}) == Approx(2. / 3.).margin(1e-3));
}

/******************************************************************************/

TEST_CASE("the hypervolume of three criteria is the volume of the union of the boxes", "[pareto]") {
    CHECK(OA::hypervolume({{0., 0., 0.}}, {1., 2., 3.}) == Approx(6.));

    // Box [0,2]x[0,2]x[1,2] (volume 4) and box [1,2]x[1,2]x[0,2] (volume 2) overlap in a unit cube
    std::vector<std::vector<double>> points{{0., 0., 1.}, {1., 1., 0.}};
    CHECK(OA::hypervolume(points, {2., 2., 2.}) == Approx(5.));
    points.push_back({1., 1., 1.}); // dominated
    CHECK(OA::hypervolume(points, {2., 2., 2.}) == Approx(5.));
}

/******************************************************************************/

TEST_CASE("the hypervolume refuses what it cannot compute exactly", "[pareto]") {
    CHECK_THROWS_AS(OA::hypervolume({{0.}}, {1.}), Gem::Common::gem_exception);
    CHECK_THROWS_AS(
        OA::hypervolume({{0., 0., 0., 0.}}, {1., 1., 1., 1.}),
        Gem::Common::gem_exception
    );
    CHECK_THROWS_AS(OA::hypervolume({{0., 0.}}, {1., 1., 1.}), Gem::Common::gem_exception);
}

/******************************************************************************/
