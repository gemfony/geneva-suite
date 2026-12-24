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
 * The tools of multi-criterion optimization: the benchmark problems with a known Pareto front, the
 * hypervolume and the trim of a set of trade-offs by hypervolume contribution.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <ranges>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GParetoTools.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "geneva/testing/GIndividualTests.hpp"

namespace Individuals = Gem::Geneva::Individuals;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Approx;
using Individuals::GParetoBenchmarkIndividual;
using Individuals::ParetoBenchmark;

namespace {
/** The parameter value of a GCriteriaPoint that stands for a non-finite criterion */
constexpr double NON_FINITE = 1e200;

/**
 * The criteria of a benchmark individual at the given parameters, with the given number of criteria
 * (0: the problem's default)
 */
std::vector<double>
criteriaAt(ParetoBenchmark problem, std::vector<double> const &x, std::size_t n_criteria = 0) {
    GParetoBenchmarkIndividual ind(
        problem,
        x.size(),
        n_criteria > 0 ? n_criteria : GParetoBenchmarkIndividual::numberOfCriteria(problem)
    );
    ind.setParameterValues<double>(x);
    ind.process();
    std::vector<double> f;
    f.reserve(ind.numberOfResults());
    for(std::size_t c = 0; c < ind.numberOfResults(); ++c) {
        f.push_back(ind.rawFitness(c));
    }
    return f;
}

/**
 * A genome whose criteria are its parameters, all minimized: a hand-made set of trade-offs is a set
 * of such genomes. A parameter of at least NON_FINITE stands for a criterion of +infinity, one of at
 * most -NON_FINITE for -infinity.
 */
class GCriteriaPoint : public Gem::Geneva::Genome::GGenomeT<GCriteriaPoint> {
public:
    using genome_only = void; // a genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GCriteriaPoint";

    explicit GCriteriaPoint(std::vector<double> const &criteria = {0., 0.}) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        for(double const f : criteria) {
            // Without bounds and around 0 every double reads back as it was given
            b.add<double>(1, Gem::Geneva::Genome::Unbounded{.init_range = {-1., 1.}}).init(f);
        }
        this->setGenome(b.build());
        this->setNumberOfResults(criteria.size());
        this->process();
        // An evaluation refuses -infinity; a set that comes from elsewhere may hold it
        for(std::size_t k = 0; k < criteria.size(); ++k) {
            if(std::abs(criteria[k]) >= NON_FINITE) {
                this->setResult(
                    k,
                    std::copysign(std::numeric_limits<double>::infinity(), criteria[k])
                );
            }
        }
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return this->parameterValues<double>();
    }
};

/** Evaluated genomes at the given points, and pointers to them as the trims take them */
struct TradeOffs {
    explicit TradeOffs(std::vector<std::vector<double>> const &points) {
        for(auto const &p : points) {
            owned.push_back(std::make_unique<GCriteriaPoint>(p));
            members.push_back(owned.back().get());
        }
    }
    std::vector<std::unique_ptr<GCriteriaPoint>> owned;
    std::vector<Gem::Geneva::Genome::GGenome const *> members;
};

/** The criteria of the given members */
std::vector<std::vector<double>>
criteriaOf(std::vector<Gem::Geneva::Genome::GGenome const *> const &members) {
    std::vector<std::vector<double>> points;
    points.reserve(members.size());
    for(auto const *m : members) {
        points.push_back(m->parameterValues<double>());
    }
    return points;
}

/**
 * The hypervolume by inclusion and exclusion over every subset of the points: the volume of the box
 * that all points of a subset dominate, added for odd and subtracted for even subsets. It costs 2^n
 * boxes, so it serves only a few points, and it shares no code with the library's sweeps and WFG.
 */
double inclusionExclusion(
    std::vector<std::vector<double>> const &points,
    std::vector<double> const &reference
) {
    double volume = 0.;
    for(std::size_t subset = 1; subset < (1UZ << points.size()); ++subset) {
        std::vector<double> corner(reference.size(), -std::numeric_limits<double>::infinity());
        for(std::size_t i = 0; i < points.size(); ++i) {
            if(((subset >> i) & 1UZ) != 0) {
                for(std::size_t c = 0; c < corner.size(); ++c) {
                    corner[c] = std::max(corner[c], points[i][c]);
                }
            }
        }
        double box = 1.;
        for(std::size_t c = 0; c < corner.size(); ++c) {
            box *= std::max(0., reference[c] - corner[c]);
        }
        volume += std::popcount(subset) % 2 == 1 ? box : -box;
    }
    return volume;
}

/** The hypervolume by the WFG algorithm alone, down to one criterion, without the sweeps for two and three */
double wfgOnly(std::vector<std::vector<double>> points, std::vector<double> const &reference) {
    if(reference.size() == 1) {
        return OA::hypervolume(std::move(points), reference);
    }
    return OA::Detail::wfgHypervolume(std::move(points), reference, wfgOnly);
}

/**
 * Points of the positive orthant of the unit sphere in the given number of criteria, which dominate
 * one another nowhere: the angles of the hyperspherical coordinates step through the given values
 */
std::vector<std::vector<double>> spherePoints(std::size_t n_crit, std::size_t n_points) {
    std::vector<std::vector<double>> points;
    for(std::size_t i = 0; i < n_points; ++i) {
        std::vector<double> p(n_crit);
        double radius = 1.;
        for(std::size_t c = 0; c + 1 < n_crit; ++c) {
            // Angles in (0, pi/2), different for each point and criterion
            double const a =
                std::numbers::pi / 2. *
                std::fmod(0.1 + (0.618034 * static_cast<double>((i + 1) * (c + 2))), 1.);
            p[c] = radius * std::cos(a);
            radius *= std::sin(a);
        }
        p[n_crit - 1] = radius;
        points.push_back(std::move(p));
    }
    return points;
}

/**
 * A deterministic, scattered set of points in the unit cube, some of which dominate others
 */
std::vector<std::vector<double>> scatteredPoints(std::size_t n_crit, std::size_t n_points) {
    std::vector<std::vector<double>> points;
    for(std::size_t i = 0; i < n_points; ++i) {
        std::vector<double> p(n_crit);
        for(std::size_t c = 0; c < n_crit; ++c) {
            p[c] = std::fmod(0.381966 * static_cast<double>((i + 1) * (2 * c + 3)), 1.);
        }
        points.push_back(std::move(p));
    }
    return points;
}

/**
 * @brief The members a trim always keeps: for each criterion the smallest value, of several the best in
 * the others, of equal ones the last; at most @p n_keep, the first criteria first
 * @param members The set @param n_keep The limit @return They
 */
std::vector<Gem::Geneva::Genome::GGenome const *>
alwaysKept(std::vector<Gem::Geneva::Genome::GGenome const *> const &members, std::size_t n_keep) {
    auto points = OA::Detail::minimizedCriteria(members);
    for(auto &p : points) {
        std::ranges::replace_if(p, [](double x) { return std::isnan(x); }, NON_FINITE);
    }
    std::vector<Gem::Geneva::Genome::GGenome const *> kept;
    for(std::size_t c = 0; c < points.front().size(); ++c) {
        std::vector<std::size_t> order(members.size());
        std::ranges::iota(order, 0);
        std::ranges::sort(order, {}, [&](std::size_t i) {
            return std::tuple{points[i][c], points[i], members.size() - i};
        });
        if(kept.size() < n_keep and not std::ranges::contains(kept, members[order.front()])) {
            kept.push_back(members[order.front()]);
        }
    }
    return kept;
}

/**
 * Removes, one at a time, the member without which the others dominate the largest hypervolume, each
 * time computing every hypervolume from scratch: the definition the trim by hypervolume contribution
 * implements faster
 */
std::vector<Gem::Geneva::Genome::GGenome const *> greedyByHypervolume(
    std::vector<Gem::Geneva::Genome::GGenome const *> members,
    std::size_t n_keep,
    std::vector<double> const &reference
) {
    auto const stay = alwaysKept(members, n_keep);
    while(members.size() > n_keep) {
        std::size_t best = 0;
        double best_hv = -1.;
        for(std::size_t i = 0; i < members.size(); ++i) {
            if(std::ranges::contains(stay, members[i])) {
                continue;
            }
            auto rest = members;
            rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(i));
            double const hv = OA::hypervolume(criteriaOf(rest), reference);
            if(hv > best_hv) {
                best_hv = hv;
                best = i;
            }
        }
        members.erase(members.begin() + static_cast<std::ptrdiff_t>(best));
    }
    return members;
}
} // namespace

/******************************************************************************/

TEST_CASE("the ZDT problems evaluate as their formulas say", "[pareto]") {
    // On the front (x2 ... xn = 0, so g = 1): ZDT1 f2 = 1 - sqrt(f1), ZDT2 f2 = 1 - f1^2
    for(double const f1 : {0., 0.25, 0.64}) {
        auto const zdt1 = criteriaAt(ParetoBenchmark::ZDT1, {f1, 0., 0., 0.});
        REQUIRE(zdt1.size() == 2);
        CHECK(zdt1[0] == Approx(f1));
        CHECK(zdt1[1] == Approx(1. - std::sqrt(f1)));
        auto const zdt2 = criteriaAt(ParetoBenchmark::ZDT2, {f1, 0., 0., 0.});
        REQUIRE(zdt2.size() == 2);
        CHECK(zdt2[1] == Approx(1. - (f1 * f1)));
    }

    // Off the front: n = 4, x = (0.25, 0.5, 0.5, 0.5) -> g = 1 + 9 * 1.5 / 3 = 5.5
    auto const zdt1 = criteriaAt(ParetoBenchmark::ZDT1, {0.25, 0.5, 0.5, 0.5});
    CHECK(zdt1[1] == Approx(5.5 * (1. - std::sqrt(0.25 / 5.5))));
    auto const zdt2 = criteriaAt(ParetoBenchmark::ZDT2, {0.25, 0.5, 0.5, 0.5});
    CHECK(zdt2[1] == Approx(5.5 * (1. - ((0.25 / 5.5) * (0.25 / 5.5)))));
}

/******************************************************************************/

TEST_CASE("DTLZ2 evaluates as its formula says", "[pareto]") {
    // On the front (x3 ... xn = 0.5, so g = 0) the criteria lie on the unit sphere
    auto const corner = criteriaAt(ParetoBenchmark::DTLZ2, {0., 0., 0.5, 0.5});
    REQUIRE(corner.size() == 3);
    CHECK(corner[0] == Approx(1.));
    CHECK(corner[1] == Approx(0.).margin(1e-12));
    CHECK(corner[2] == Approx(0.).margin(1e-12));

    auto const mid = criteriaAt(ParetoBenchmark::DTLZ2, {0.5, 0.5, 0.5, 0.5});
    CHECK(mid[0] == Approx(0.5));
    CHECK(mid[1] == Approx(0.5));
    CHECK(mid[2] == Approx(std::sqrt(0.5)));
    CHECK((mid[0] * mid[0]) + (mid[1] * mid[1]) + (mid[2] * mid[2]) == Approx(1.));

    // Off the front: x3 = x4 = 0 -> g = 0.5, so the point lies on the sphere of radius 1.5
    auto const off = criteriaAt(ParetoBenchmark::DTLZ2, {1. / 3., 0., 0., 0.});
    CHECK(off[0] == Approx(1.5 * std::cos(std::numbers::pi / 6.)));
    CHECK(off[1] == Approx(0.).margin(1e-12));
    CHECK(off[2] == Approx(1.5 * 0.5));
}

/******************************************************************************/

TEST_CASE("DTLZ2 evaluates its formula for any number of criteria", "[pareto]") {
    using std::numbers::pi;
    // Five criteria on the front (x5 ... xn = 0.5): a corner, and a point with angles pi/6, pi/4, 0
    // and pi/4
    auto const corner = criteriaAt(ParetoBenchmark::DTLZ2, {0., 0., 0., 0., 0.5, 0.5}, 5);
    REQUIRE(corner.size() == 5);
    CHECK(corner[0] == Approx(1.));
    for(std::size_t k = 1; k < 5; ++k) {
        CHECK(corner[k] == Approx(0.).margin(1e-12));
    }
    std::vector<double> const inside{
        std::cos(pi / 6.) * 0.5,
        std::cos(pi / 6.) * 0.5,
        0.,
        std::cos(pi / 6.) * std::sin(pi / 4.),
        0.5
    };
    auto const on = criteriaAt(ParetoBenchmark::DTLZ2, {1. / 3., 0.5, 0., 0.5, 0.5, 0.5}, 5);
    REQUIRE(on.size() == 5);
    double sum_of_squares = 0.;
    for(std::size_t k = 0; k < 5; ++k) {
        CHECK(on[k] == Approx(inside[k]).margin(1e-12));
        sum_of_squares += on[k] * on[k];
    }
    CHECK(sum_of_squares == Approx(1.));

    // Off the front: x5 = x6 = 0 -> g = 0.5, so the point lies on the sphere of radius 1.5
    auto const off = criteriaAt(ParetoBenchmark::DTLZ2, {1. / 3., 0.5, 0., 0.5, 0., 0.}, 5);
    for(std::size_t k = 0; k < 5; ++k) {
        CHECK(off[k] == Approx(1.5 * inside[k]).margin(1e-12));
    }

    // Two criteria: the quarter circle
    auto const two = criteriaAt(ParetoBenchmark::DTLZ2, {1. / 3., 0.5}, 2);
    REQUIRE(two.size() == 2);
    CHECK(two[0] == Approx(std::cos(pi / 6.)));
    CHECK(two[1] == Approx(0.5));
}

/******************************************************************************/

TEST_CASE(
    "a benchmark problem takes the criteria and parameters its definition allows",
    "[pareto]"
) {
    // DTLZ2 takes any number of criteria from two on, with at least as many parameters as criteria;
    // ZDT1 takes at least two parameters. The refusals of other criteria counts and of too few
    // parameters for DTLZ2 are checked with their messages in GIndividualSettingsTests.cpp.
    using Catch::Matchers::ContainsSubstring;
    CHECK(GParetoBenchmarkIndividual(ParetoBenchmark::DTLZ2, 5, 5).numberOfResults() == 5);
    CHECK(GParetoBenchmarkIndividual(ParetoBenchmark::DTLZ2, 3).numberOfResults() == 3);
    CHECK(GParetoBenchmarkIndividual(ParetoBenchmark::ZDT1, 2).numberOfResults() == 2);
    CHECK_THROWS_WITH(
        GParetoBenchmarkIndividual(ParetoBenchmark::ZDT1, 1),
        ContainsSubstring("the problem ZDT1 takes at least 2 parameters, not 1")
    );
}

/******************************************************************************/

TEST_CASE("checkIndividual — GParetoBenchmarkIndividual", "[pareto][individual-kit]") {
    for(auto const &[problem, n_criteria] :
        {std::pair{ParetoBenchmark::ZDT1, std::size_t{2}},
         std::pair{ParetoBenchmark::ZDT2, std::size_t{2}},
         std::pair{ParetoBenchmark::DTLZ2, std::size_t{3}}}) {
        Gem::Geneva::Testing::checkIndividual<GParetoBenchmarkIndividual>({.make_individual = [&] {
            return std::make_shared<GParetoBenchmarkIndividual>(problem, 10, n_criteria);
        }});
    }
}

/******************************************************************************/

TEST_CASE("a benchmark individual keeps its problem through an archive", "[pareto]") {
    using mode = Gem::Common::SerializationMode;
    for(auto const m : {mode::BINARY, mode::JSON}) {
        GParetoBenchmarkIndividual const original(ParetoBenchmark::DTLZ2, 7, 5);
        GParetoBenchmarkIndividual restored;
        restored.fromString(original.toString(m), m);
        CHECK(restored.problem() == ParetoBenchmark::DTLZ2);
        CHECK(restored.parameterValues<double>().size() == 7);
        CHECK(restored.numberOfResults() == 5);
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

TEST_CASE(
    "the hypervolume of four and more criteria is the volume of the union of the boxes",
    "[pareto]"
) {
    CHECK(OA::hypervolume({{0., 0., 0., 0.}}, {1., 2., 3., 4.}) == Approx(24.));

    // Box [0,2]^3 x [1,2] (volume 8) and box [1,2]^3 x [0,2] (volume 2) overlap in a unit hypercube
    std::vector<std::vector<double>> points{{0., 0., 0., 1.}, {1., 1., 1., 0.}};
    CHECK(OA::hypervolume(points, {2., 2., 2., 2.}) == Approx(9.));
    points.push_back({1., 1., 1., 1.}); // dominated
    points.push_back({0., 0., 0., 1.}); // repeated
    points.push_back({0., 0., 0., 2.}); // not below the reference
    CHECK(OA::hypervolume(points, {2., 2., 2., 2.}) == Approx(9.));

    // Five criteria: 16 + 2 - 1
    CHECK(
        OA::hypervolume({{0., 0., 0., 0., 1.}, {1., 1., 1., 1., 0.}}, {2., 2., 2., 2., 2.}) ==
        Approx(17.)
    );

    // Scattered points, some dominated, against inclusion and exclusion over all their subsets
    for(std::size_t const n_crit : {4UZ, 5UZ, 6UZ}) {
        auto const scattered = scatteredPoints(n_crit, 10);
        std::vector<double> const reference(n_crit, 1.1);
        CHECK(
            OA::hypervolume(scattered, reference) ==
            Approx(inclusionExclusion(scattered, reference))
        );
        auto const sphere = spherePoints(n_crit, 10);
        CHECK(OA::hypervolume(sphere, reference) == Approx(inclusionExclusion(sphere, reference)));
    }
}

/******************************************************************************/

TEST_CASE("the WFG algorithm agrees with the sweeps of two and three criteria", "[pareto]") {
    // Guards against a WFG that is right only where the sweeps take over from it
    for(std::size_t const n_crit : {2UZ, 3UZ}) {
        std::vector<double> const reference(n_crit, 1.1);
        for(auto const &points : {scatteredPoints(n_crit, 30), spherePoints(n_crit, 30)}) {
            double const swept = OA::hypervolume(points, reference);
            CHECK(swept > 0.);
            CHECK(wfgOnly(points, reference) == Approx(swept));
        }
    }
}

/******************************************************************************/

TEST_CASE("the hypervolume refuses points that do not match the reference", "[pareto]") {
    CHECK_THROWS_AS(OA::hypervolume({}, {}), Gem::Common::GException);
    CHECK_THROWS_AS(OA::hypervolume({{0., 0.}}, {1., 1., 1.}), Gem::Common::GException);
    CHECK(OA::hypervolume({{0.25}, {0.5}}, {1.}) == Approx(0.75));
}

/******************************************************************************/

TEST_CASE("the reference point of a trim lets a uniform set keep its ends", "[pareto]") {
    // Two criteria, three kept: H = 2 divisions, so the margin is half the extent
    CHECK(OA::Detail::trimReference({{0., 7.}, {7., 0.}}, 3) == std::vector<double>{10.5, 10.5});
    // Three criteria: six kept fill the lattice of H = 2 (6 points), five only that of H = 1 (3)
    std::vector<std::vector<double>> const corners{{0., 0., 2.}, {0., 2., 0.}, {2., 0., 0.}};
    CHECK(OA::Detail::trimReference(corners, 6) == std::vector<double>{3., 3., 3.});
    CHECK(OA::Detail::trimReference(corners, 5) == std::vector<double>{4., 4., 4.});
    // A criterion without extent counts as one of extent 1
    CHECK(OA::Detail::trimReference({{1., 2.}, {1., 2.}}, 3) == std::vector<double>{1.5, 2.5});
}

/******************************************************************************/

TEST_CASE("the trims end with one criterion and with one member kept", "[pareto]") {
    // With one criterion the lattice of the reference point has one point whatever its divisions are, and
    // the search for the largest number of them did not end. A red is the time limit of the test.
    CHECK(OA::Detail::trimReference({{1.}, {3.}}, 10) == std::vector<double>{5.});
    TradeOffs const one({{3.}, {1.}, {2.}, {1.}});
    CHECK(
        criteriaOf(OA::trimByHypervolume(one.members, 1)) == std::vector<std::vector<double>>{{1.}}
    );
    CHECK(OA::trimByHypervolume(one.members, 3).size() == 3);
    CHECK(OA::Detail::hypervolumeRemovalOrder(one.members, 0, true).size() == 4);
    auto const crowding = OA::crowdingDistances(one.members);
    REQUIRE(crowding.size() == 4);
    CHECK(std::ranges::none_of(crowding, [](double d) { return std::isnan(d); }));

    TradeOffs const two({{0., 2.}, {1., 1.}, {2., 0.}});
    CHECK(OA::trimByHypervolume(two.members, 1).size() == 1);
    CHECK(OA::Detail::hypervolumeRemovalOrder(two.members, 0, true).size() == 3);
}

/******************************************************************************/

namespace {
/** One criterion of few values, so that many candidates tie: the distance from 0 in whole steps */
class GSteps : public Gem::Geneva::Genome::GGenomeT<GSteps> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ParetoTestsSteps";

    GSteps() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(1, Gem::Geneva::Genome::Bounds{-5., 5.}).init(4.5);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {std::floor(std::abs(this->parameterValues<double>().at(0)))};
    }
};
} // namespace

TEST_CASE("the EA's Pareto modes take a problem with one criterion", "[pareto]") {
    // More candidates tie for the best than the archive holds, so that it is trimmed
    for(auto const mode :
        {OA::SortingMode::MU_PLUS_NU_PARETO, OA::SortingMode::MU_COMMA_NU_PARETO}) {
        CAPTURE(static_cast<int>(mode));
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().sorting_mode = mode;
        ea.settings().n_parents = 4;
        ea.settings().population_size = 20;
        ea.settings().n_record_best_individuals = 3;
        ea.settings().max_iterations = 10;
        ea.settings().max_stall_iterations = 0;
        ea.settings().report_interval = 0;
        ea.push_back(std::make_unique<GSteps>());
        ea.optimize();
        auto const bests = ea.getBestGlobalIndividuals<GSteps>();
        CHECK(bests.size() == 3);
        for(auto const &best : bests) {
            CHECK(best->rawFitness(0) == ea.bestGlobalFitness().raw);
        }
    }
}

/******************************************************************************/

TEST_CASE("the trim by hypervolume contribution keeps the ends and spreads the rest", "[pareto]") {
    // Five trade-offs, three kept: the two close ones at the upper left share least and go, the ends
    // stay. Guards against a margin of the reference point too small to keep the ends.
    TradeOffs const t({{0., 7.}, {1., 6.3}, {1.1, 6.2}, {3.5, 3.5}, {7., 0.}});
    auto const kept = OA::trimByHypervolume(t.members, 3);
    CHECK(criteriaOf(kept) == std::vector<std::vector<double>>{{0., 7.}, {3.5, 3.5}, {7., 0.}});

    // A set that fits stays as it is
    CHECK(OA::trimByHypervolume(t.members, 5) == t.members);
    CHECK(OA::trimByHypervolume(t.members, 7) == t.members);
}

/******************************************************************************/

TEST_CASE(
    "the trim by hypervolume contribution removes as the hypervolume computed anew would",
    "[pareto]"
) {
    // Removing one member at a time, the trim keeps what removing the member without which the rest
    // dominates most keeps, with every hypervolume computed from scratch. Guards against shares that
    // are not updated, or updated at the wrong member, after a removal.
    SECTION("two criteria") {
        std::vector<std::vector<double>> points;
        for(double const f1 : {0., 0.03, 0.1, 0.12, 0.3, 0.33, 0.5, 0.7, 0.72, 1.}) {
            points.push_back({f1, 1. - std::sqrt(f1)});
        }
        TradeOffs const t(points);
        for(std::size_t const n_keep : {9UZ, 6UZ, 4UZ, 2UZ}) {
            auto const reference = OA::Detail::trimReference(criteriaOf(t.members), n_keep);
            CHECK(
                OA::trimByHypervolume(t.members, n_keep) ==
                greedyByHypervolume(t.members, n_keep, reference)
            );
        }
    }

    SECTION("three criteria") {
        // Points of the unit sphere's positive octant, which dominate one another nowhere
        std::vector<std::vector<double>> points;
        for(double const a : {0., 0.2, 0.5, 0.9, 1.3, std::numbers::pi / 2.}) {
            for(double const b : {0.1, 0.7, 1.2}) {
                points.push_back(
                    {std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)}
                );
            }
        }
        points.resize(16); // the pole once
        TradeOffs const t(points);
        for(std::size_t const n_keep : {15UZ, 10UZ, 5UZ}) {
            auto const reference = OA::Detail::trimReference(criteriaOf(t.members), n_keep);
            CHECK(
                OA::trimByHypervolume(t.members, n_keep) ==
                greedyByHypervolume(t.members, n_keep, reference)
            );
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "the exclusive share of a point is the hypervolume the set loses without it",
    "[pareto]"
) {
    // On small whole numbers every volume is exact, so that the difference of two hypervolumes is the
    // share itself; the sets hold repeated and dominated points
    std::mt19937 engine(std::random_device{}());
    std::uniform_int_distribution<int> coordinate(0, 12);
    for(std::size_t const n_crit : {2UZ, 3UZ}) {
        std::vector<double> const reference(n_crit, 13.);
        for(int draw = 0; draw < 200; ++draw) {
            std::vector<std::vector<double>> points(12, std::vector<double>(n_crit));
            for(auto &p : points) {
                std::ranges::generate(p, [&] { return static_cast<double>(coordinate(engine)); });
            }
            CAPTURE(points);
            double const all = OA::hypervolume(points, reference);
            for(std::size_t i = 0; i < points.size(); ++i) {
                auto others = points;
                others.erase(others.begin() + static_cast<std::ptrdiff_t>(i));
                CHECK(
                    OA::Detail::exclusiveHypervolume(points, i, reference) ==
                    all - OA::hypervolume(others, reference)
                );
            }
        }
    }
}

/******************************************************************************/

TEST_CASE("one far trade-off does not decide which of the others a trim keeps", "[pareto]") {
    // The front f2 = 1 / f1 at 30 points and one point at a tiny f1. Guards against shares taken as
    // differences of areas as large as the far point makes them: they were all rounded away, and the
    // trim left a hole where the first points went.
    auto const kept_beside = [](double far) {
        std::vector<std::vector<double>> points;
        for(int i = 1; i <= 30; ++i) {
            double const f1 = 0.1 * i;
            points.push_back({f1, 1. / f1});
        }
        points.push_back({far, 1. / far});
        TradeOffs const t(points);
        auto kept = criteriaOf(OA::trimByHypervolume(t.members, 15));
        CHECK(kept.back() == points.back()); // the end of the front stays
        kept.pop_back();
        return kept;
    };
    auto const expected = kept_beside(1e-3);
    CHECK(expected.size() == 14);
    for(double const far : {1e-9, 1e-14, 1e-16, 1e-100}) {
        CAPTURE(far);
        CHECK(kept_beside(far) == expected);
    }
}

/******************************************************************************/

TEST_CASE("a trim keeps the best member of each criterion", "[pareto]") {
    using Points = std::vector<std::vector<double>>;
    auto const kept = [](Points const &points, std::size_t n_keep) {
        TradeOffs const t(points);
        return criteriaOf(OA::trimByHypervolume(t.members, n_keep));
    };
    SECTION("an end of the front that lies close to its neighbour") {
        // The first two share least; the end stays and its neighbour goes
        Points const front{{0., 7.}, {0.01, 6.99}, {3.5, 3.5}, {6.99, 0.01}, {7., 0.}};
        CHECK(kept(front, 4).front() == front.front());
        CHECK(kept(front, 3) == Points{{0., 7.}, {3.5, 3.5}, {7., 0.}});
        CHECK(kept(front, 2) == Points{{0., 7.}, {7., 0.}});
        CHECK(kept(front, 1) == Points{{0., 7.}}); // the first criterion comes first
    }
    SECTION("three criteria") {
        Points const front{
            {5., 5., 1.},
            {5., 1., 5.},
            {3., 3., 3.},
            {1., 5., 5.},
            {2.9, 3.1, 3.},
            {3.1, 2.9, 3.}
        };
        CHECK(kept(front, 3) == Points{{5., 5., 1.}, {5., 1., 5.}, {1., 5., 5.}});
        CHECK(kept(front, 2) == Points{{5., 1., 5.}, {1., 5., 5.}});
        CHECK(kept(front, 1) == Points{{1., 5., 5.}});
        CHECK(kept(front, 4).size() == 4);
    }
    SECTION("equally good ones take one place, and the best in the others gets it") {
        Points const front{{0., 4., 3.}, {0., 3., 4.}, {0., 5., 2.}, {4., 0., 9.}, {9., 9., 0.}};
        CHECK(kept(front, 3) == Points{{0., 3., 4.}, {4., 0., 9.}, {9., 9., 0.}});
        CHECK(kept({{1., 1.}, {1., 1.}, {1., 1.}}, 1) == Points{{1., 1.}});
    }
    SECTION("one member may be the best of several criteria") {
        Points const front{{0., 0., 9.}, {1., 1., 1.}, {2., 2., 0.}, {1.5, 1.5, 0.5}};
        CHECK(kept(front, 2) == Points{{0., 0., 9.}, {2., 2., 0.}});
    }
    SECTION("one criterion") {
        CHECK(kept({{3.}, {1.}, {2.}}, 1) == Points{{1.}});
    }
    SECTION("a best that is infinitely bad in another criterion") {
        Points const front{{0., NON_FINITE}, {1., 5.}, {2., 4.}, {3., 3.}, {4., 2.}};
        CHECK(kept(front, 3).front() == front.front());
    }
    SECTION("the hand-over puts them first") {
        TradeOffs const t({{3.5, 3.5}, {0.01, 6.99}, {6.99, 0.01}, {0., 7.}, {7., 0.}});
        auto const order = OA::Detail::handOverRank(t.members);
        CHECK(order[0] == 3);
        CHECK(order[1] == 4);
        CHECK(order[2] == 0);
    }
}

/******************************************************************************/

TEST_CASE("the units of the criteria do not decide what a trim keeps", "[pareto]") {
    // Guards against shares that overflow or vanish as products of very large or small criteria: they
    // are all equal then, and the first members go. Powers of two change no digit of a criterion.
    for(auto const &[n_crit, exponents] :
        {std::pair{2UZ, std::vector{-600, 600}},
         std::pair{3UZ, std::vector{-365, 365}},
         std::pair{4UZ, std::vector{-300, 300}}}) {
        auto const points = spherePoints(n_crit, 16);
        auto const kept_positions = [&points](int first, int others) {
            auto scaled = points;
            for(auto &p : scaled) {
                for(std::size_t c = 0; c < p.size(); ++c) {
                    p[c] = std::ldexp(p[c], c == 0 ? first : others);
                }
            }
            TradeOffs const t(scaled);
            auto const kept = OA::trimByHypervolume(t.members, 8);
            return t.members | std::views::transform([&kept](auto const *m) {
                       return std::ranges::contains(kept, m);
                   }) |
                   std::ranges::to<std::vector<bool>>();
        };
        auto const expected = kept_positions(0, 0);
        for(int const exponent : exponents) {
            CAPTURE(n_crit, exponent);
            CHECK(kept_positions(exponent, exponent) == expected);
            CHECK(kept_positions(0, exponent) == expected);
        }
    }
}

/******************************************************************************/

TEST_CASE("the trim by hypervolume contribution orders non-finite trade-offs defined", "[pareto]") {
    // Two infinitely bad and one infinitely good criterion among five finite trade-offs: the bad go
    // first, the good stays first, and the finite ones are trimmed as without them. Guards against an
    // infinite reference point or NaN shares, which would remove the finite members at random.
    constexpr double BAD = NON_FINITE;
    constexpr double GOOD = -NON_FINITE;
    TradeOffs const t(
        {{0., 7.}, {BAD, 0.5}, {1., 6.3}, {GOOD, 9.}, {1.1, 6.2}, {0.2, BAD}, {3.5, 3.5}, {7., 0.}}
    );
    using Points = std::vector<std::vector<double>>;
    CHECK(
        criteriaOf(OA::trimByHypervolume(t.members, 4)) ==
        Points{{0., 7.}, {GOOD, 9.}, {3.5, 3.5}, {7., 0.}}
    );
    CHECK(
        criteriaOf(OA::trimByHypervolume(t.members, 6)) ==
        Points{{0., 7.}, {1., 6.3}, {GOOD, 9.}, {1.1, 6.2}, {3.5, 3.5}, {7., 0.}}
    );
    // Of the infinitely bad ones the first goes first
    CHECK(
        criteriaOf(OA::trimByHypervolume(t.members, 7)) ==
        Points{{0., 7.}, {1., 6.3}, {GOOD, 9.}, {1.1, 6.2}, {0.2, BAD}, {3.5, 3.5}, {7., 0.}}
    );
    CHECK(criteriaOf(OA::trimByHypervolume(t.members, 1)) == Points{{GOOD, 9.}});
}

/******************************************************************************/

TEST_CASE(
    "the trim by hypervolume contribution of four and five criteria removes as computed anew",
    "[pareto]"
) {
    // Removing one member at a time, the trim keeps what the brute-force greedy removal keeps, also
    // where the shares and the hypervolumes come from the WFG algorithm
    for(auto const &[n_crit, n_points] : {std::pair{4UZ, 12UZ}, std::pair{5UZ, 10UZ}}) {
        TradeOffs const t(spherePoints(n_crit, n_points));
        for(std::size_t const n_keep : {n_points - 1, n_points / 2, 3UZ}) {
            auto const reference = OA::Detail::trimReference(criteriaOf(t.members), n_keep);
            CHECK(
                OA::trimByHypervolume(t.members, n_keep) ==
                greedyByHypervolume(t.members, n_keep, reference)
            );
        }
    }
}

/******************************************************************************/

namespace {
using MemberList = std::vector<Gem::Geneva::Genome::GGenome const *>;

/**
 * @brief Removes finite members one at a time, each time the one with the smallest share, computed anew
 * @param finite The members @param points Their criteria @param room How many stay
 * @param is_best Whether a member is the best of a criterion and stays in any case
 */
void removeSmallestShares(
    MemberList &finite,
    std::vector<std::vector<double>> points,
    std::size_t room,
    std::function<bool(MemberList::value_type)> const &is_best
) {
    if(finite.size() <= room) {
        return;
    }
    std::size_t const n_bests = std::ranges::count_if(finite, is_best);
    std::vector<double> const reference = OA::Detail::trimReference(points, room);
    while(finite.size() > std::max(room, n_bests)) {
        std::vector<double> share;
        share.reserve(points.size());
        for(std::size_t i = 0; i < points.size(); ++i) {
            share.push_back(
                is_best(finite[i]) ? NON_FINITE
                                   : OA::Detail::exclusiveHypervolume(points, i, reference)
            );
        }
        auto const gone = std::ranges::min_element(share) - share.begin();
        finite.erase(finite.begin() + gone);
        points.erase(points.begin() + gone);
    }
}

/**
 * The trim by hypervolume contribution with every share computed anew before each removal, and the
 * members with non-finite criteria placed apart: the worst (+infinity or NaN) go first, those with
 * -infinity stay before every finite member, the first of each group goes first
 */
MemberList trimComputingEveryShare(MemberList members, std::size_t n_keep) {
    MemberList const stay = alwaysKept(members, n_keep);
    MemberList const bests = alwaysKept(members, members.size());
    auto const is_best = [&bests](auto const *m) { return std::ranges::contains(bests, m); };
    MemberList worst;
    MemberList finite;
    MemberList best;
    std::vector<std::vector<double>> points;
    for(auto const &[member, p] :
        std::views::zip(members, OA::Detail::minimizedCriteria(members))) {
        if(std::ranges::any_of(p, [](double f) {
               return not(f <= std::numeric_limits<double>::max());
           })) {
            worst.push_back(member);
        }
        else if(std::ranges::contains(p, -std::numeric_limits<double>::infinity())) {
            best.push_back(member);
        }
        else {
            finite.push_back(member);
            points.push_back(p);
        }
    }
    auto const last = [](MemberList const &group, std::size_t n) {
        return MemberList(
            group.end() - static_cast<std::ptrdiff_t>(std::min(n, group.size())),
            group.end()
        );
    };
    // The bests of the criteria first, then the other groups by what is left of the limit
    MemberList kept = stay;
    auto const add = [&](MemberList group) {
        std::erase_if(group, is_best);
        std::ranges::copy(last(group, n_keep - kept.size()), std::back_inserter(kept));
    };
    std::size_t const n_not_finite =
        best.size() + static_cast<std::size_t>(std::ranges::count_if(worst, is_best));
    removeSmallestShares(finite, points, n_keep - std::min(n_keep, n_not_finite), is_best);
    add(best);
    add(finite);
    add(worst);
    std::erase_if(members, [&kept](auto const *m) { return not std::ranges::contains(kept, m); });
    return members;
}

/**
 * The hand-over order of evaluated members with several criteria by repeated trims: each front, seen
 * by criteria with equal ones last to first, is trimmed by one member at a time, the member that goes
 * first standing last; the best in the main criterion first of all
 */
std::vector<std::size_t> handOverByRepeatedTrims(MemberList const &members) {
    auto const by_criteria = [&members](std::size_t a, std::size_t b) {
        return std::ranges::lexicographical_compare(
            members[a]->transformedFitnesses(),
            members[b]->transformedFitnesses(),
            Gem::Common::ASCENDING_NAN_LAST
        );
    };
    std::vector<std::size_t> order;
    for(auto const &front : OA::Detail::paretoFronts(members)) {
        std::vector<std::size_t> left = front;
        std::ranges::stable_sort(left, by_criteria);
        std::vector<std::size_t> front_order(front.size());
        for(std::size_t k = front.size(); k > 1; --k) {
            MemberList left_members;
            for(std::size_t const i : left | std::views::reverse) {
                left_members.push_back(members[i]);
            }
            auto const kept = trimComputingEveryShare(left_members, k - 1);
            auto const gone = std::ranges::find_if(left, [&](std::size_t i) {
                return not std::ranges::contains(kept, members[i]);
            });
            front_order[k - 1] = *gone;
            left.erase(gone);
        }
        front_order.front() = left.front();
        std::ranges::copy(front_order, std::back_inserter(order));
    }
    auto const best =
        std::ranges::min_element(order, Gem::Geneva::GBestFirst{}, [&members](std::size_t i) {
            return members[i];
        });
    std::ranges::rotate(order.begin(), best, best + 1);
    return order;
}

/**
 * Random trade-offs drawn by a standard engine: points of a sphere's positive part, some on a coarse
 * grid (equal values, and some points dominated), some repeated, and some with a criterion of
 * +infinity or -infinity
 */
std::vector<std::vector<double>>
randomTradeOffs(std::mt19937 &engine, std::size_t n_crit, std::size_t n_points) {
    std::normal_distribution<double> normal;
    std::uniform_real_distribution<double> uniform;
    std::vector<std::vector<double>> points;
    while(points.size() < n_points) {
        double const kind = uniform(engine);
        if(kind < 0.1 && not points.empty()) {
            points.push_back(
                points
                    [static_cast<std::size_t>(uniform(engine) * static_cast<double>(points.size()))]
            );
            continue;
        }
        std::vector<double> p(n_crit);
        for(double &x : p) {
            x = std::abs(normal(engine)) + 1e-3;
        }
        double const norm = std::sqrt(std::ranges::fold_left(p, 0., [](double s, double x) {
            return s + (x * x);
        }));
        for(double &x : p) {
            x = 5. * x / norm;
            if(kind > 0.8) {
                x = std::round(x * 10.) / 10.;
            }
        }
        if(kind > 0.95) {
            p[static_cast<std::size_t>(uniform(engine) * static_cast<double>(n_crit))] =
                uniform(engine) < 0.5 ? NON_FINITE : -NON_FINITE;
        }
        points.push_back(std::move(p));
    }
    return points;
}
} // namespace

/******************************************************************************/

TEST_CASE(
    "the hypervolume removal order removes as computing every share anew does",
    "[pareto][handover]"
) {
    // Random sets of two to five criteria: the trim keeps, and the hand-over order is, exactly what
    // computing every share anew before each removal gives. Guards against a share that is reused
    // although a removal or a moved reference point made it smaller than another.
    // Evenly spaced trade-offs on a decimal grid: many shares are equal and round differently, so a
    // share reused without its rounding taken into account picks another of the equal ones
    for(auto const &[n_crit, steps] :
        {std::pair{2UZ, 10UZ}, {2UZ, 30UZ}, {3UZ, 10UZ}, {3UZ, 12UZ}}) {
        std::vector<std::vector<double>> points;
        for(std::size_t i = 0; i <= steps; ++i) {
            for(std::size_t j = 0; i + j <= steps && (n_crit == 3 || j == 0); ++j) {
                std::vector<double> p{
                    0.1 * static_cast<double>(i),
                    0.1 * static_cast<double>(steps - i - j)
                };
                if(n_crit == 3) {
                    p.push_back(0.1 * static_cast<double>(j));
                }
                points.push_back(std::move(p));
            }
        }
        TradeOffs const t(points);
        CAPTURE(n_crit, steps);
        CHECK(OA::Detail::handOverRank(t.members) == handOverByRepeatedTrims(t.members));
        CHECK(
            OA::trimByHypervolume(t.members, points.size() / 3) ==
            trimComputingEveryShare(t.members, points.size() / 3)
        );
    }

    std::uint32_t const seed = std::random_device{}();
    CAPTURE(seed);
    std::mt19937 engine(seed);
    for(auto const &[n_crit, n_max, n_draws] :
        {std::tuple{2UZ, 60UZ, 40UZ}, {3UZ, 60UZ, 20UZ}, {4UZ, 40UZ, 10UZ}, {5UZ, 30UZ, 10UZ}}) {
        for(std::size_t draw = 0; draw < n_draws; ++draw) {
            std::size_t const n_points =
                std::uniform_int_distribution<std::size_t>(2, n_max)(engine);
            TradeOffs const t(randomTradeOffs(engine, n_crit, n_points));
            std::size_t const n_keep =
                std::uniform_int_distribution<std::size_t>(1, n_points - 1)(engine);
            CAPTURE(n_crit, n_points, n_keep, criteriaOf(t.members));
            CHECK(
                OA::trimByHypervolume(t.members, n_keep) ==
                trimComputingEveryShare(t.members, n_keep)
            );
            CHECK(OA::Detail::handOverRank(t.members) == handOverByRepeatedTrims(t.members));
        }
    }
}
