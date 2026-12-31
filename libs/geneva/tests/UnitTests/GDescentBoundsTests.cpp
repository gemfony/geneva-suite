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
 * The conjugate gradient descent with parameters at their bounds, next to an invalid region and without
 * bounds, for steepest descent, the conjugate directions of Polak and Ribiere and L-BFGS, each with
 * forward and with central differences:
 * - at a bound: the descent ends at the constrained minimum, a parameter leaves its bound when its
 *   minimum lies inside, the others are not hindered by one at its bound, and no trial is folded back;
 * - elsewhere: a run that stays inside its bounds evaluates the same points as one without bounds;
 * - an invalid region or a huge penalty ends no run with an exception, and a parameter without bounds
 *   reaches a minimum far from its start range.
 * A red in the second group means that the treatment of the bounds acts where there is none.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"

using namespace Gem::Geneva;

namespace {

using point_type = std::vector<double>;

/** One parameter of a problem: its start, its range and its type */
struct Parameter {
    double start = 0.;
    double lower = -10.;
    double upper = 10.;
    bool bounded = true;   ///< Whether the range is a bound, or else only the unit of the steps
    bool is_double = true; ///< double or float; the double ones come first
};

/** A function and where it is minimized */
struct Problem {
    std::string name;
    std::vector<Parameter> parameters;
    std::function<double(point_type const &)> f;
    point_type minimum; ///< The minimum under the bounds
};

// The state is global: the algorithm evaluates clones of the function, which no test can reach.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
Problem problem;                   ///< The problem a GBoundedFunction states
std::vector<point_type> evaluated; ///< The points evaluated, in their order
std::mutex evaluated_mutex;        ///< Guards evaluated
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/** The problem set last as an individual, which records the points it is evaluated at */
class GBoundedFunction : public Genome::GGenomeT<GBoundedFunction> {
public:
    using genome_only = void; // no members beside the genome
    static constexpr std::string_view class_name = "GBoundedFunction";

    GBoundedFunction() {
        Genome::GGenomeBuilder b;
        for(auto const &p : problem.parameters) {
            p.is_double ? add<double>(b, p) : add<float>(b, p);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->fpParameterValues();
        {
            std::scoped_lock const lock(evaluated_mutex);
            evaluated.push_back(x);
        }
        return {problem.f(x)};
    }

private:
    /** @brief Adds a parameter @param b The builder @param p The parameter */
    template <typename T>
    static void add(Genome::GGenomeBuilder &b, Parameter const &p) {
        auto const lower = static_cast<T>(p.lower);
        auto const upper = static_cast<T>(p.upper);
        auto const start = static_cast<T>(p.start);
        if(p.bounded) {
            b.add<T>(Genome::Bounds<T>{lower, upper}).init(start);
        }
        else {
            b.add<T>(Genome::Unbounded<T>{.init_range = {lower, upper}}).init(start);
        }
    }
};

/** One way to descend */
struct Descent {
    OA::DirectionRule method;
    bool central;
};

/** @brief Every way to descend that the cases run @return A generator of them */
auto everyDescent() {
    using gm = OA::DirectionRule;
    return GENERATE(
        Descent{gm::STEEPEST_DESCENT, false},
        Descent{gm::STEEPEST_DESCENT, true},
        Descent{gm::CONJUGATE_PR_PLUS, false},
        Descent{gm::CONJUGATE_PR_PLUS, true},
        Descent{gm::LBFGS, false},
        Descent{gm::LBFGS, true}
    );
}

/// The step of the difference quotients, per mill of the range: small, as positions are compared
constexpr double FINITE_STEP = 0.001;

/**
 * @brief Runs a descent on a problem and records what it evaluates
 * @param p The problem @param descent The rule and the kind of difference
 * @param iterations The iterations at most
 * @return The best point
 */
point_type run(Problem const &p, Descent const &descent, std::uint32_t iterations = 200) {
    problem = p;
    evaluated.clear();
    OA::GConjugateGradientDescent cgd;
    cgd.settings().finite_step = FINITE_STEP;
    cgd.settings().direction_rule = descent.method;
    cgd.settings().central_differences = descent.central;
    cgd.settings().max_iterations = iterations;
    cgd.settings().report_interval = 0;
    cgd.settings().emit_termination_reason = false;
    cgd.push_back(std::make_unique<GBoundedFunction>());
    REQUIRE_NOTHROW(cgd.optimize());
    CHECK_FALSE(cgd.earlyEnd().has_value());
    return cgd.getBestGlobalIndividual<GBoundedFunction>()->fpParameterValues();
}

/** @brief The largest value a bounded parameter can take @param p The parameter @return It */
double largestValue(Parameter const &p) {
    return p.is_double
             ? std::nextafter(p.upper, p.lower)
             : static_cast<double>(
                   std::nextafter(static_cast<float>(p.upper), static_cast<float>(p.lower))
               );
}

/** @brief The square of a number @param x The number @return Its square */
double sq(double x) {
    return x * x;
}

/** @brief The problems whose minimum lies at a bound @return They */
std::vector<Problem> minimaAtBounds() {
    return {
        {.name = "at the lower bound",
         .parameters = {{.start = 1.}, {.start = -7.}},
         .f = [](point_type const &x) { return (5. * (x[0] + 10.)) + (2. * sq(x[1] - 2.)); },
         .minimum = {-10., 2.}},
        {.name = "at the upper bound",
         .parameters = {{.start = 1.}, {.start = -7.}},
         .f = [](point_type const &x) { return (5. * (10. - x[0])) + (2. * sq(x[1] - 2.)); },
         .minimum = {10., 2.}},
        {.name = "in a corner",
         .parameters = {{.start = 1.}, {.start = 4.}, {.start = -7.}},
         .f = [](
                  point_type const &x
              ) { return (5. * (x[0] + 10.)) + (3. * (10. - x[1])) + (2. * sq(x[2] - 2.)); },
         .minimum = {-10., 10., 2.}},
        {.name = "beyond the bound",
         .parameters = {{.start = 1.}, {.start = -7.}},
         .f = [](point_type const &x) { return sq(x[0] - 15.) + (2. * sq(x[1] - 2.)); },
         .minimum = {10., 2.}},
        // Without bounds the minimum is (15, 7.5); where x0 is held at 10, x1 has to go to 5
        {.name = "coupled",
         .parameters = {{.start = 1.}, {.start = -7.}},
         .f = [](point_type const &x) { return sq(x[0] - 15.) + (2. * sq(x[1] - (x[0] / 2.))); },
         .minimum = {10., 5.}},
        {.name = "both types with and without bounds",
         .parameters =
             {{.start = 1.},
              {.start = -7., .bounded = false},
              {.start = 3., .is_double = false},
              {.start = -7., .bounded = false, .is_double = false}},
         .f =
             [](point_type const &x) {
                 return (5. * (x[0] + 10.)) + (2. * sq(x[1] - 2.)) + sq(x[2] - 15.) + sq(x[3] - 1.);
             },
         .minimum = {-10., 2., 10., 1.}},
        {.name = "the start itself",
         .parameters = {{.start = -10.}, {.start = 2.}},
         .f = [](point_type const &x) { return (5. * (x[0] + 10.)) + (2. * sq(x[1] - 2.)); },
         .minimum = {-10., 2.}},
    };
}

} // namespace

/******************************************************************************/

TEST_CASE("CGD ends at a minimum at the bounds", "[oa][cgd][bounds]") {
    auto const descent = everyDescent();
    for(auto const &p : minimaAtBounds()) {
        CAPTURE(p.name, static_cast<int>(descent.method), descent.central);
        auto const end = run(p, descent);
        for(std::size_t i = 0; i < end.size(); ++i) {
            auto const &par = p.parameters[i];
            CAPTURE(i, end[i], p.minimum[i]);
            if(par.bounded and p.minimum[i] == par.lower) {
                CHECK(end[i] == par.lower); // it sits on the bound
            }
            else if(par.bounded and p.minimum[i] == par.upper) {
                CHECK(end[i] == largestValue(par)); // the upper bound itself is excluded
            }
            else {
                CHECK(std::abs(end[i] - p.minimum[i]) < 1e-3);
            }
        }
    }
}

TEST_CASE("a trial of CGD is not folded back at a bound", "[oa][cgd][bounds]") {
    // The first parameter descends towards its bound from the start on. A trial that passed the bound
    // and was folded back would come out behind the start.
    auto const descent = everyDescent();
    for(auto const &p : minimaAtBounds()) {
        if(p.name != "at the lower bound" and p.name != "beyond the bound") {
            continue;
        }
        CAPTURE(p.name, static_cast<int>(descent.method), descent.central);
        run(p, descent);
        double const start = p.parameters[0].start;
        double const towards = p.minimum[0] > start ? 1. : -1.;
        constexpr double PROBE = 1e-4; // more than the probe of a difference quotient, 2e-5
        CHECK(std::ranges::all_of(evaluated, [&](auto const &x) {
            return towards * (x[0] - start) > -PROBE;
        }));
    }
}

TEST_CASE("a parameter held at its bound costs no line search", "[oa][cgd][bounds]") {
    // The only parameter starts at its constrained minimum. Nothing is left to move, so that only the
    // start and its probes are evaluated, however long the run is.
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    auto const end =
        run({.name = "one parameter at its bound",
             .parameters = {{.start = -10.}},
             .f = [](point_type const &x) { return sq(x[0] + 15.); },
             .minimum = {-10.}},
            descent);
    CHECK(end == point_type{-10.});
    CHECK(evaluated.size() == (descent.central ? 3U : 2U));
}

TEST_CASE("CGD ends when no starting point can go on", "[oa][cgd][bounds]") {
    // An iteration without a direction to descend in evaluates nothing. Guards against a run that goes on
    // like that for ever, because a limit on evaluations never ends it.
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    constexpr std::uint32_t ITERATIONS = 500;
    std::vector<Parameter> const two{{.start = 3.3}, {.start = -2.7}};
    // The iterations of a run from one or two starting points
    auto const iterations_of = [&](Problem const &p, std::optional<point_type> const &second) {
        problem = p;
        evaluated.clear();
        OA::GConjugateGradientDescent cgd;
        cgd.settings().direction_rule = descent.method;
        cgd.settings().central_differences = descent.central;
        cgd.settings().n_starting_points = second ? 2 : 1;
        cgd.settings().max_iterations = ITERATIONS;
        cgd.settings().max_stall_iterations = 0;
        cgd.settings().max_evaluations = 1000000;
        cgd.settings().report_interval = 0;
        cgd.push_back(std::make_unique<GBoundedFunction>());
        if(second) {
            problem.parameters[0].start = second->at(0);
            problem.parameters[1].start = second->at(1);
            cgd.push_back(std::make_unique<GBoundedFunction>());
        }
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
        cgd.optimize();
        CHECK_FALSE(cgd.earlyEnd().has_value());
        bool const said = not log->messagesWith({"no starting point"}).empty();
        CHECK(said == (cgd.iteration() < ITERATIONS));
        return cgd.iteration();
    };

    SECTION("a constant function") {
        Problem const p{.name = "constant", .parameters = two, .f = [](auto const &) {
                            return 1.;
                        }};
        CHECK(iterations_of(p, std::nullopt) == 2);
        CHECK(iterations_of(p, point_type{1., 1.}) == 2);
    }
    SECTION("a step of a piecewise constant function") {
        Problem const p{.name = "steps", .parameters = two, .f = [](point_type const &x) {
                            return std::floor(sq(x[0]) + sq(x[1]));
                        }};
        CHECK(iterations_of(p, std::nullopt) == 2);
    }
    SECTION("the first parameter reaches its bound and the second one has no slope") {
        Problem const p{.name = "bound", .parameters = two, .f = [](point_type const &x) {
                            return x[0];
                        }};
        CHECK(iterations_of(p, std::nullopt) < 50);
    }
    SECTION("one starting point stands still and the other one descends") {
        // Constant right of 0, where the first one starts
        Problem const p{.name = "half", .parameters = two, .f = [](point_type const &x) {
                            return x[0] > 0. ? 1000. : sq(x[0] + 5.) + sq(x[1]);
                        }};
        CHECK(iterations_of(p, std::nullopt) == 2);
        CHECK(iterations_of(p, point_type{-9., 4.}) > 3);
        CHECK(std::ranges::any_of(evaluated, [](auto const &x) {
            return std::abs(x[0] + 5.) + std::abs(x[1]) < 1e-2;
        }));
    }
}

TEST_CASE("CGD does not repeat a search that failed", "[oa][cgd][bounds]") {
    // A search along the steepest descent from the first length on that finds no step leaves everything as
    // it was. Guards against the same points being evaluated again in every iteration until a limit
    // ends the run, by the only starting point or by one beside others that go on.
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    // Starts at a kink, where the slope is that of its steeper side and every step leads up, or at 9
    auto const run_of = [&](std::vector<double> const &starts, std::uint32_t iterations) {
        evaluated.clear();
        OA::GConjugateGradientDescent cgd;
        cgd.settings().direction_rule = descent.method;
        cgd.settings().central_differences = descent.central;
        cgd.settings().n_starting_points = starts.size();
        cgd.settings().max_iterations = iterations;
        cgd.settings().max_stall_iterations = 0;
        cgd.settings().report_interval = 0;
        for(double const start : starts) {
            problem = {
                .name = "a kink and a parabola",
                .parameters = {{.start = start}},
                .f =
                    [](point_type const &x) {
                        return x[0] > 5. ? sq(x[0] - 7.) : std::max(3. * (x[0] - 3.), 3. - x[0]);
                    },
                .minimum = {}
            };
            cgd.push_back(std::make_unique<GBoundedFunction>());
        }
        cgd.optimize();
        REQUIRE(cgd.lastHalt().has_value());
        CHECK(cgd.lastHalt()->name == "no_descent");
        return cgd.iteration();
    };
    auto const evaluations_at_kink = [] {
        // The longest trial there is four times the first length, 0.008; those from 9 land elsewhere
        return std::ranges::count_if(evaluated, [](auto const &x) {
            return std::abs(x[0] - 3.) < 0.01;
        });
    };

    // One search, and an iteration that finds nothing left to do
    CHECK(run_of({3.}, 100) == 3);
    auto const once = evaluations_at_kink();
    CHECK(once > (descent.central ? 3 : 2));
    // The other one descends to the end of what its difference quotients allow
    CHECK(run_of({3., 9.}, 100) > 3);
    CHECK(evaluations_at_kink() == once);
    CHECK(std::ranges::any_of(evaluated, [](auto const &x) { return std::abs(x[0] - 7.) < 1e-4; }));
}

TEST_CASE("a descent begins anew when a parameter reaches its bound", "[oa][cgd][bounds]") {
    // The first step takes x0 to its bound, which changes the set of held parameters. The direction and
    // the length of that step belong to x0; the next one follows the gradient of the others from the
    // first length on.
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    Problem const p{
        .name = "one bound reached",
        .parameters = {{.start = -9.}, {.start = -7.}, {.start = 6.}},
        .f = [](
                 point_type const &x
             ) { return (500. * (x[0] + 10.)) + (2. * sq(x[1] - 2.)) + (3. * sq(x[2] + 1.)); },
        .minimum = {-10., 2., -1.}
    };
    auto const point = run(p, descent, 2);
    REQUIRE(point[0] == -10.);
    std::size_t const before = evaluated.size();
    run(p, descent, 3);
    REQUIRE(evaluated.size() >= before + 4);
    double longest = 0.;
    for(std::size_t t = before; t < before + 4; ++t) {
        auto const &trial = evaluated[t];
        CHECK(trial[0] == -10.);
        double const dx = trial[1] - point[1];
        double const dy = trial[2] - point[2];
        longest = std::max({longest, std::abs(dx), std::abs(dy)});
        // Along the negative gradient of the two free parameters. The best point may be a probe of
        // the starting point, 2e-5 away from it.
        double const ratio = (4. * (point[1] - 2.)) / (6. * (point[2] + 1.));
        CHECK(std::abs(dx - (ratio * dy)) < 6e-5);
    }
    double const first = 20. * OA::GConjugateGradientDescentSettings{}.first_step / 1000.;
    CHECK(std::abs(longest - (4. * first)) < 0.05 * first); // the first trial is a longer one
}

TEST_CASE("a free parameter at its bound is not taken for a held one", "[oa][cgd][bounds]") {
    // The second step lies along x1 alone: the descent of both together would lead x0 out at its bound,
    // although its own slope points inward, so that x0 is free. Guards against x0 counting as held then:
    // the descent would begin anew where x0 stays free, and would not where it becomes held.
    struct Case {
        std::string name;
        Parameter x0;
        Parameter x1;
        std::array<double, 3> minimum; ///< of x0, of x1 and the slope of the valley
        std::array<double, 2> factors;
        OA::DirectionRule method;
        std::uint32_t iteration; ///< the one that shows it
        bool anew;               ///< whether the descent begins anew in it
    };
    using gm = OA::DirectionRule;
    for(auto const &c : std::vector<Case>{
            {"stays free", {6.}, {9.}, {-9., -1., -2.}, {5., 2.}, gm::CONJUGATE_PR_PLUS, 4, false},
            {"becomes held", {2.}, {2.}, {-11., 9., 1.}, {3., 3.}, gm::LBFGS, 3, true}
        }) {
        CAPTURE(c.name);
        auto const f = [&c](point_type const &x) {
            double const dy = x[1] - c.minimum[1];
            return (c.factors[0] * sq(x[0] - c.minimum[0] + (c.minimum[2] * dy))) +
                   (c.factors[1] * sq(dy));
        };
        Problem const p{.name = c.name, .parameters = {c.x0, c.x1}, .f = f, .minimum = {}};
        Descent const descent{.method = c.method, .central = true};
        run(p, descent, c.iteration);
        std::size_t const before = evaluated.size();
        run(p, descent, c.iteration + 1);
        REQUIRE(evaluated.size() >= before + 4);
        // How far apart the trials of the first round lie
        double spread = 0.;
        for(std::size_t i = 0; i < 2; ++i) {
            auto const [low, high] = std::ranges::minmax(
                std::span(evaluated).subspan(before, 4) |
                std::views::transform([i](auto const &x) { return x[i]; })
            );
            spread = std::max(spread, high - low);
        }
        double const longest =
            4. * 20. * OA::GConjugateGradientDescentSettings{}.first_step / 1000.;
        CHECK((spread < longest) == c.anew);
    }
}

TEST_CASE("a parameter leaves its bound for a minimum inside", "[oa][cgd][bounds]") {
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    auto const inside = [](point_type const &x) { return sq(x[0] - 3.) + (2. * sq(x[1] - 2.)); };
    SECTION("which it starts at") {
        Problem const p{
            .name = "start at two bounds",
            .parameters = {{.start = std::nextafter(10., 0.)}, {.start = -10.}},
            .f = inside,
            .minimum = {3., 2.}
        };
        auto const end = run(p, descent);
        CHECK(std::abs(end[0] - 3.) < 1e-3);
        CHECK(std::abs(end[1] - 2.) < 1e-3);
    }
    SECTION("which it reaches on the way") {
        // As long as x1 is far from 2, the valley of x0 lies beyond its upper bound
        Problem const p{
            .name = "a valley that comes back",
            .parameters = {{.start = 1.}, {.start = -8.}},
            .f = [](
                     point_type const &x
                 ) { return sq(x[0] - 3. + (5. * (x[1] - 2.))) + (20. * sq(x[1] - 2.)); },
            .minimum = {3., 2.}
        };
        auto const end = run(p, descent);
        CHECK(std::ranges::any_of(evaluated, [&](auto const &x) {
            return x[0] == largestValue(p.parameters[0]);
        }));
        CHECK(std::abs(end[0] - 3.) < 1e-3);
        CHECK(std::abs(end[1] - 2.) < 1e-3);
    }
}

TEST_CASE("the difference quotient next to a bound is right", "[oa][cgd][bounds]") {
    // The start is a quarter of a probe away from the upper bound. A probe that is folded back there has
    // another distance and the other sign, so that the first steps would not follow the gradient.
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    double const quarter = 0.25 * 20. * FINITE_STEP / 1000.;
    Problem const p{
        .name = "next to the bound",
        .parameters = {{.start = 10. - quarter}, {.start = -4.}},
        .f = [](point_type const &x) { return sq(x[0] - 3.) + (3. * sq(x[1] - 2.)); },
        .minimum = {3., 2.}
    };
    run(p, descent, 1);
    std::size_t const before = evaluated.size();
    run(p, descent, 2);
    REQUIRE(evaluated.size() >= before + 4);
    for(std::size_t t = before; t < before + 4; ++t) {
        double const dx = evaluated[t][0] - p.parameters[0].start;
        double const dy = evaluated[t][1] - p.parameters[1].start;
        CAPTURE(dx, dy);
        CHECK(std::abs((dx / dy) - (14. / -36.)) < 1e-3); // the components of the gradient
    }
}

TEST_CASE("bounds change nothing for a run that stays inside", "[oa][cgd][bounds]") {
    auto const descent = everyDescent();
    auto const rosenbrock = [](point_type const &x) {
        return (100. * sq(x[1] - sq(x[0]))) + sq(1. - x[0]);
    };
    auto const quadratic = [](point_type const &x) {
        return (0.5 * sq(x[0])) + (5. * sq(x[1])) + (1.5 * sq(x[2]));
    };
    Parameter const wide{.lower = -1000., .upper = 1000.};
    auto const from = [&](std::vector<double> const &start) {
        std::vector<Parameter> parameters;
        for(double const x : start) {
            parameters.push_back(wide);
            parameters.back().start = x;
        }
        return parameters;
    };
    for(auto const &p :
        {Problem{.name = "quadratic", .parameters = from({8., 1., -5.}), .f = quadratic},
         Problem{.name = "Rosenbrock", .parameters = from({-1.2, 1.}), .f = rosenbrock}}) {
        for(std::uint32_t const iterations : {1U, 2U, 3U, 4U, 5U, 9U, 12U}) {
            if(p.name == "quadratic" and iterations > 5) {
                continue; // at the minimum the gradient vanishes and the lengths tried grow
            }
            CAPTURE(p.name, static_cast<int>(descent.method), descent.central, iterations);
            run(p, descent, iterations);
            auto with_bounds = evaluated;
            auto free = p;
            for(auto &par : free.parameters) {
                par.bounded = false;
            }
            run(free, descent, iterations);
            auto without = evaluated;
            // The premise: nothing this run evaluates lies outside the range
            REQUIRE(std::ranges::all_of(without, [](auto const &x) {
                return std::ranges::all_of(x, [](double v) { return std::abs(v) < 1000.; });
            }));
            // The points of a batch are evaluated in any order
            std::ranges::sort(with_bounds);
            std::ranges::sort(without);
            CHECK(with_bounds == without);
        }
    }
}

/******************************************************************************/

TEST_CASE("CGD stops at an invalid region without an exception", "[oa][cgd][bounds]") {
    auto const descent = everyDescent();
    constexpr double WORST = std::numeric_limits<double>::max(); // of an individual without a value
    for(double const penalty : {WORST, std::numeric_limits<double>::infinity(), 1e300, 1e150}) {
        CAPTURE(static_cast<int>(descent.method), descent.central, penalty);
        auto const f = [penalty](point_type const &x) {
            return x[0] > 3. ? penalty : sq(x[0] - 5.) + (2. * sq(x[1] - 2.));
        };
        auto const end =
            run({.name = "a constraint",
                 .parameters = {{.start = 0.}, {.start = -4.}},
                 .f = f,
                 .minimum = {3., 2.}},
                descent);
        CHECK(f(end) <= f({0., -4.}));
        if(penalty >= WORST) {
            // The parameter next to the invalid region is held, the other one goes on
            CHECK(end[0] > 2.99);
            CHECK(end[0] <= 3.);
            CHECK(std::abs(end[1] - 2.) < 1e-2);
        }
    }
}

TEST_CASE("CGD probes on the valid side of an invalid region", "[oa][cgd][bounds]") {
    // With central differences only; the one probe of a forward difference lies in the invalid region
    using gm = OA::DirectionRule;
    for(auto const method : {gm::STEEPEST_DESCENT, gm::CONJUGATE_PR_PLUS, gm::LBFGS}) {
        CAPTURE(static_cast<int>(method));
        auto const end =
            run({.name = "start at a constraint",
                 .parameters = {{.start = 3.}, {.start = -4.}},
                 .f =
                     [](point_type const &x) {
                         return x[0] > 3. ? std::numeric_limits<double>::max()
                                          : sq(x[0] + 2.) + (2. * sq(x[1] - 2.));
                     },
                 .minimum = {-2., 2.}},
                {.method = method, .central = true});
        CHECK(std::abs(end[0] + 2.) < 1e-3);
        CHECK(std::abs(end[1] - 2.) < 1e-3);
    }
}

TEST_CASE("CGD is not limited to the start range without bounds", "[oa][cgd][bounds]") {
    auto const descent = everyDescent();
    CAPTURE(static_cast<int>(descent.method), descent.central);
    Parameter const free{.start = 0.5, .lower = -1., .upper = 1., .bounded = false};
    SECTION("a minimum a thousand ranges away") {
        auto const end = run(
            {.name = "far",
             .parameters = {free, free},
             .f = [](point_type const &x) { return sq(x[0] - 2001.) + (3. * sq(x[1] + 1501.)); },
             .minimum = {2001., -1501.}},
            descent
        );
        CHECK(std::abs(end[0] - 2001.) < 1e-2);
        CHECK(std::abs(end[1] + 1501.) < 1e-2);
    }
    SECTION("no minimum at all") {
        // The run ends regularly (checked in run()) and has not left the finite values
        auto const end =
            run({.name = "a slope",
                 .parameters = {free},
                 .f = [](point_type const &x) { return -x[0]; },
                 .minimum = {}},
                descent);
        CHECK(end[0] > 1e6);
        CHECK(std::isfinite(end[0]));
    }
}

/******************************************************************************/

TEST_CASE("a parameter can hold its limits in the normalized coordinate", "[geneva][bounds]") {
    // The value below 0.5 of the type double is rounded to 0.5 in a float parameter, which is the
    // excluded end of the range: the parameter would hold another value than the limit says
    problem = {
        .name = "both types",
        .parameters =
            {{.start = 1.},
             {.start = 1., .bounded = false},
             {.start = 1., .is_double = false},
             {.start = 1., .bounded = false, .is_double = false}},
        .f = {},
        .minimum = {}
    };
    GBoundedFunction individual;
    auto const limits = internalFpLimits(individual);
    REQUIRE(limits.size() == 4);
    for(std::size_t const i : {std::size_t{0}, std::size_t{2}}) {
        CAPTURE(i);
        for(double const limit : {limits[i].lower, limits[i].upper}) {
            auto x = individual.internalFpValues();
            x[i] = limit;
            individual.setInternalFpValues(x);
            CHECK(individual.internalFpValues()[i] == limit);
        }
        CHECK(individual.fpParameterValues()[i] == largestValue(problem.parameters[i]));
    }
    for(std::size_t const i : {std::size_t{1}, std::size_t{3}}) {
        CHECK(std::isinf(limits[i].lower));
        CHECK(std::isinf(limits[i].upper));
    }
}
