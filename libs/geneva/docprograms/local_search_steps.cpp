/**
 * @file local_search_steps.cpp
 */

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
 * The steps of Geneva's two local methods, for the manual's chapters on the conjugate gradient
 * descent and on the simplex of Nelder and Mead.
 *
 * Three figures:
 *
 *   - cgd-valley.C: the steepest descent and the conjugate gradient descent (Polak-Ribiere+) in the
 *     same narrow valley from the same start, as paths over the contours of the valley,
 *   - line-search.C: one line search, with the function along the direction, the line of the
 *     Armijo condition, the batch of trial lengths that GLineSearch evaluates and its last trial,
 *   - nm-valley.C: a simplex in the valley of the first figure, its triangle drawn every few
 *     iterations.
 *
 * The programme also computes the worked examples of the two chapters with the algorithms and
 * compares every number the manual prints: two steps of a conjugate gradient descent, and three moves
 * of a simplex with the four trial points of each.
 *
 * All objectives are quadratic functions f(x) = 1/2 sum_i a_i x_i^2, whose contours are ellipses and
 * are drawn as such. The parameters have no bounds. The range of their random start is the unit
 * of the algorithms' internal coordinate: the simplex uses the width 1, so that an edge of 1 is a step
 * of 1 in a parameter; the descents use a width that holds the whole valley, because their finite
 * steps and the first length of a line search are fractions of it. (No trial moves a parameter with
 * bounds by more than the width of its range; for these, which have none, there is no such limit.)
 *
 * The programme writes ROOT macros; the manual's `make figures` target renders them. It is registered
 * as a test. Both algorithms are deterministic from a given start, so a rerun draws the same figures.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GGlobalDefines.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GLineSearch.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"

using namespace Gem::Geneva;
using namespace Gem::Dietrich;

namespace {

/// The valley of the two figures: f(x, y) = 1/2 (x^2 + 20 y^2)
const std::vector<double> VALLEY{1., 20.};
/// Where both descents and the simplex start in it
constexpr std::array<double, 2> VALLEY_START{8., 1.};
/// The width of the start range of a descent's parameters, the unit of its steps: it holds the valley
constexpr double DESCENT_RANGE = 20.;
/// A run in the valley ends when the function has fallen below this value
constexpr double VALLEY_GOAL = 1.e-3;
/// The left edge of the drawn part of the valley
constexpr double VALLEY_LEFT = -2.5;

/** One evaluated point: its parameters and its value */
struct Point {
    std::vector<double> x; ///< the parameters
    double f = 0.;         ///< the value of the function
};

/** What a run did: the first individuals of its population after each iteration, and its cost */
struct RunRecord {
    std::vector<std::vector<Point>> iterations; ///< per iteration, the individuals recorded
    std::vector<std::uint64_t> evaluations;     ///< the evaluations requested up to each iteration
};

/******************************************************************************/
/**
 * @brief The quadratic function 1/2 sum_i a_i x_i^2
 * @param curvature The curvatures a_i @param x The point @return Its value
 */
double quadratic(std::span<const double> curvature, std::span<const double> x) {
    double sum = 0.;
    for(std::size_t i = 0; i < x.size(); ++i) {
        sum += 0.5 * curvature[i] * x[i] * x[i];
    }
    return sum;
}

/******************************************************************************/
/** The quadratic function as an optimization problem, with one unbounded parameter per curvature */
class GQuadraticFunction final : public Genome::GGenomeT<GQuadraticFunction> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The curvatures are the state beside the genome @return The list of members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("curvature_", self.curvature_));
    }

public:
    /** @brief The name of the class, for checkpoints and the network */
    static constexpr std::string_view class_name = "GQuadraticFunction";

    /** @brief A function of one parameter; needed to load an object */
    GQuadraticFunction()
      : GQuadraticFunction({1.}, std::array{0.}) { /* nothing */
    }

    /**
     * @brief The function with the given curvatures, at a starting point
     * @param curvature The curvatures a_i @param start The starting point, one value for each of them
     * @param width The width of the start range of each parameter
     */
    GQuadraticFunction(
        std::vector<double> curvature,
        std::span<const double> start,
        double width = 1.
    )
      : curvature_(std::move(curvature)) {
        Genome::GGenomeBuilder b;
        for(const double x : start) {
            b.add<double>(Genome::Unbounded{.init_range = {0., width}}).init(x);
        }
        this->setGenome(b.build());
    }

protected:
    /** @brief Computes the value of the function @return The value, as the only criterion */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {quadratic(curvature_, this->parameterValues<double>())};
    }

private:
    std::vector<double> curvature_; ///< the curvatures a_i
};

/******************************************************************************/
/** Records the first individuals of the population after every iteration */
class GStepRecorder final
  : public Gem::Common::GReflectiveInterfaceT<GStepRecorder, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The recorder holds the state of a run, no configuration @return An empty list */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    /** @brief The class name, for the names and comparisons GReflectiveInterfaceT generates */
    static constexpr std::string_view class_name = "GStepRecorder";

    GStepRecorder() = default;

    /**
     * @brief Records into a given record
     * @param record What the recorder fills @param n_individuals How many individuals it records
     */
    GStepRecorder(RunRecord &record, std::size_t n_individuals)
      : record_(&record)
      , n_individuals_(n_individuals) { /* nothing */
    }

private:
    /**
     * @brief Records the individuals of an iteration and the evaluations requested so far
     * @param when The stage of the run @param algorithm The algorithm being monitored
     */
    void observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when != InfoMode::ITERATION) {
            return;
        }
        std::vector<Point> points;
        for(auto const &individual : algorithm) {
            if(points.size() == n_individuals_) {
                break;
            }
            points.push_back(
                {.x = individual->parameterValues<double>(), .f = individual->rawFitness(0)}
            );
        }
        record_->iterations.push_back(std::move(points));
        record_->evaluations.push_back(algorithm.nEvaluations());
    }

    RunRecord *record_ = nullptr;   ///< where the individuals go
    std::size_t n_individuals_ = 0; ///< how many of the population are recorded
};

/******************************************************************************/
/**
 * @brief Runs an algorithm on a quadratic function and records its first individuals
 * @param oa The algorithm with its own settings made @param curvature The curvatures of the function
 * @param start The starting point @param n_individuals How many individuals are recorded
 * @param width The width of the start range of each parameter
 * @return The record of the run
 */
template <typename oa_type>
RunRecord record(
    oa_type &oa,
    std::vector<double> const &curvature,
    std::span<const double> start,
    std::size_t n_individuals,
    double width = 1.
) {
    RunRecord result;
    oa.settings().report_interval = 1; // a monitor is only called on reporting iterations
    oa.registerMonitor(std::make_shared<GStepRecorder>(result, n_individuals));
    oa.push_back(std::make_unique<GQuadraticFunction>(curvature, start, width));
    oa.optimize();
    return result;
}

/******************************************************************************/
/**
 * @brief A descent in the valley
 * @param method The rule of the search direction @param start The starting point
 * @return The record of the run: the current point after each iteration
 */
RunRecord descendValley(OA::DirectionRule method, std::span<const double> start) {
    OA::GConjugateGradientDescent oa;
    oa.settings().direction_rule = method;
    oa.settings().max_iterations = 1000;
    oa.settings().quality_threshold = VALLEY_GOAL;
    return record(oa, VALLEY, start, 1, DESCENT_RANGE);
}

/******************************************************************************/
/**
 * @brief The spec of a curve of a figure
 * @param name Its legend entry (empty: none) @param colour Its colour @param style Its line style
 * @param width The width of the line
 * @return The spec
 */
GPlotSpec curve(std::string name, Color colour, LineStyle style, std::uint32_t width) {
    GPlotSpec spec(PlotKind::GRAPH_2D);
    spec.name = std::move(name);
    spec.columns = {"x", "y"};
    spec.plot_mode = GraphPlotMode::CURVE;
    spec.line_colour = colour;
    spec.line_style = style;
    spec.line_width = width;
    spec.drawing_args = "L,same";
    return spec;
}

/******************************************************************************/
/**
 * @brief Declares a figure of the valley with its contours, of which the outermost carries the pad
 * @param log The log of the figure @param title The title of the pad
 * @param contour_name The legend entry of the contours (empty: none)
 * @return The series the paths are drawn over
 */
GDataLog::SeriesId
drawValley(GDataLog &log, std::string const &title, std::string const &contour_name) {
    log.setShowCanvasLabel(false);
    log.setCanvasDimensions(1500, 720);
    constexpr std::size_t N_ANGLES = 180;
    GDataLog::SeriesId primary = 0;
    // The outermost contour passes through the starting point
    const double f_start = quadratic(VALLEY, VALLEY_START);
    for(const double level : {f_start, f_start / 2., f_start / 5., f_start / 15., f_start / 60.}) {
        const bool first = level == f_start;
        GPlotSpec spec =
            curve(first ? contour_name : std::string(), Color::GREY, LineStyle::STRAIGHT, 1);
        if(first) {
            spec.drawing_args = "AL";
            spec.pad_title = title;
            spec.x_label = "x";
            spec.y_label = "y";
            spec.legend = LegendPosition::TOP_RIGHT;
            spec.legend_room = true;
            spec.markers.push_back(
                {.x = VALLEY_START[0],
                 .y = VALLEY_START[1],
                 .shape = Marker::CLOSED_CIRCLE,
                 .size = 1.5}
            );
            spec.markers.push_back({.x = 0., .y = 0., .shape = Marker::CLOSED_STAR, .size = 2.5});
        }
        const auto id = first ? log.declareSeries(spec) : log.overlaySeries(primary, spec);
        primary = first ? id : primary;
        // f(x, y) = level is an ellipse with these half-axes; its part right of the left edge
        const double half_x = std::sqrt(2. * level / VALLEY[0]);
        const double half_y = std::sqrt(2. * level / VALLEY[1]);
        const double phi_max = std::acos(std::max(-1., VALLEY_LEFT / half_x));
        for(std::size_t k = 0; k <= N_ANGLES; ++k) {
            const double phi =
                phi_max * ((2. * static_cast<double>(k) / static_cast<double>(N_ANGLES)) - 1.);
            log.append(id, half_x * std::cos(phi), half_y * std::sin(phi));
        }
    }
    return primary;
}

/******************************************************************************/
/**
 * @brief Whether a run in the valley reached its goal
 * @param run The record of the run
 * @return Whether the best value recorded in the last iteration lies below the goal
 */
bool reachedGoal(RunRecord const &run) {
    return not run.iterations.empty() and
           std::ranges::min(run.iterations.back(), {}, &Point::f).f < VALLEY_GOAL;
}

/******************************************************************************/
/**
 * @brief The figure of the two descents, and how their cost compares over a set of starting points
 * @return Whether both reach the goal from every start, and the conjugate directions cost less in
 * the median
 */
bool compareDescents() {
    using enum OA::DirectionRule;
    const auto steepest = descendValley(STEEPEST_DESCENT, VALLEY_START);
    const auto conjugate = descendValley(CONJUGATE_PR_PLUS, VALLEY_START);

    GDataLog log("Descents in a narrow valley", 1, 1);
    const auto valley = drawValley(log, "Descents in a narrow valley", "contours of f");
    const auto draw = [&](RunRecord const &run, GPlotSpec const &spec) {
        const auto id = log.overlaySeries(valley, spec);
        for(auto const &points : run.iterations) {
            log.append(id, points[0].x[0], points[0].x[1]);
        }
    };
    // The steepest descent is the broader line, so that both show where the paths coincide
    draw(steepest, curve("steepest descent", Color::ORANGE, LineStyle::STRAIGHT, 6));
    draw(conjugate, curve("conjugate gradient", Color::BLUE, LineStyle::STRAIGHT, 2));
    log.writeToFile("cgd-valley.C", PlotBackend::ROOT);

    const auto report = [](std::string_view name, RunRecord const &run) {
        std::cout << "local_search_steps: " << name << ": " << run.iterations.size() - 1
                  << " steps, " << run.evaluations.back()
                  << " evaluations, f = " << run.iterations.back()[0].f << '\n';
    };
    report("steepest descent", steepest);
    report("conjugate gradient", conjugate);

    // One start says little about the ratio: the same comparison from 36 points of the valley
    bool ok = reachedGoal(steepest) and reachedGoal(conjugate);
    std::vector<std::uint64_t> n_steepest;
    std::vector<std::uint64_t> n_conjugate;
    for(const double x : {-8., -6., -4., 4., 6., 8.}) {
        for(const double y : {-2., -1.2, -0.4, 0.4, 1.2, 2.}) {
            const std::array start{x, y};
            const auto s = descendValley(STEEPEST_DESCENT, start);
            const auto c = descendValley(CONJUGATE_PR_PLUS, start);
            ok = ok and reachedGoal(s) and reachedGoal(c);
            n_steepest.push_back(s.evaluations.back());
            n_conjugate.push_back(c.evaluations.back());
        }
    }
    const auto median = [](std::vector<std::uint64_t> v) {
        std::ranges::sort(v);
        return (v[(v.size() / 2) - 1] + v[v.size() / 2]) / 2;
    };
    const auto median_steepest = median(n_steepest);
    const auto median_conjugate = median(n_conjugate);
    std::cout << "local_search_steps: median evaluations over " << n_steepest.size()
              << " starts: steepest descent " << median_steepest << ", conjugate gradient "
              << median_conjugate << '\n';
    return ok and median_conjugate < median_steepest;
}

/******************************************************************************/
/** Compares computed numbers with those the manual prints, and reports each that differs */
class GNumberCheck {
public:
    /**
     * @brief A comparison with a tolerance
     * @param tolerance The largest difference between a computed and a printed number
     */
    explicit GNumberCheck(double tolerance = 1.e-6)
      : tolerance_(tolerance) { /* nothing */
    }

    /**
     * @brief Compares one number
     * @param what What it is @param computed The number computed @param printed The manual's number
     */
    void compare(std::string_view what, double computed, double printed) {
        if(std::abs(computed - printed) > tolerance_) {
            std::cerr << "local_search_steps: " << what << " is " << computed
                      << ", the manual says " << printed << '\n';
            ok_ = false;
        }
    }
    /**
     * @brief Compares a point and its value
     * @param what What it is @param p The point computed @param x The manual's point
     * @param f The manual's value
     */
    void compare(std::string_view what, Point const &p, std::span<const double> x, double f) {
        for(std::size_t i = 0; i < x.size(); ++i) {
            compare(what, p.x[i], x[i]);
        }
        compare(what, p.f, f);
    }
    /** @brief Whether every number agreed @return true if none differed */
    [[nodiscard]] bool ok() const {
        return ok_;
    }

private:
    double tolerance_; ///< the largest difference that counts as agreement
    bool ok_ = true;   ///< whether every number compared so far agreed
};

/******************************************************************************/
/**
 * @brief The worked example of the conjugate gradient descent, f = 1/2 (x^2 + 16 y^2) from (8, 1/4),
 * and the figure of its first line search
 * @return Whether the numbers are those of the manual
 */
// NOLINTNEXTLINE(readability-function-size) -- one worked example as a linear script: the steps, the line search and its figure
bool gradientExample() {
    const std::vector<double> curvature{1., 16.};
    const std::array start{8., 0.25};
    GNumberCheck check;

    // The two steps as the algorithm takes them. With n parameters it returns to steepest descent
    // in every n-th iteration; a third parameter, which lies at its minimum and stays there, lets
    // iterations 1 and 2 be the steepest-descent step and the conjugate step of the example.
    const auto two_steps = [&](OA::DirectionRule method) {
        OA::GConjugateGradientDescent oa;
        oa.settings().direction_rule = method;
        oa.settings().finite_step = 0.001; // the steps come closer to those of the exact gradient
        oa.settings().max_iterations = 3;
        return record(
            oa,
            {curvature[0], curvature[1], 1.},
            std::array{start[0], start[1], 0.},
            1,
            DESCENT_RANGE
        );
    };
    const auto run = two_steps(OA::DirectionRule::CONJUGATE_PR_PLUS);
    const auto steepest = two_steps(OA::DirectionRule::STEEPEST_DESCENT);
    if(run.iterations.size() != 3 or steepest.iterations.size() != 3) {
        std::cerr << "local_search_steps: the example did not take three iterations\n";
        return false;
    }
    // The forward difference quotients shift the points a little
    constexpr double SHIFT = 1.e-3;
    GNumberCheck steps(SHIFT);
    steps.compare("the start", run.iterations[0][0], std::array{8., 0.25, 0.}, 32.5);
    steps.compare("the first step", run.iterations[1][0], std::array{6., -0.75, 0.}, 22.5);
    steps.compare("the conjugate step", run.iterations[2][0], std::array{0., 0., 0.}, 0.);
    steps.compare(
        "the second steepest-descent step",
        steepest.iterations[2][0],
        std::array{72. / 13., 2.25 / 13., 0.}, // 5.5385, 0.1731
        202.5 / 13.                            // 15.5769
    );

    // The difference quotients at the start with h = 0.01
    const auto quotients = [&](std::size_t j, double forward, double central) {
        constexpr double H = 0.01;
        auto up = start;
        auto down = start;
        up[j] += H;
        down[j] -= H;
        const double f_up = quadratic(curvature, up);
        const double f_down = quadratic(curvature, down);
        check.compare("a forward quotient", (f_up - quadratic(curvature, start)) / H, forward);
        check.compare("a central quotient", (f_up - f_down) / (2. * H), central);
    };
    quotients(0, 8.005, 8.);
    quotients(1, 4.08, 4.);

    // The first line search once more by itself, to see its trial lengths. An expected length of 0.15
    // makes the picture clear: one trial misses the Armijo condition, and the last one is the minimum.
    const std::vector<double> x0(start.begin(), start.end());
    const std::vector<double> direction{-8., -4.}; // the negative gradient (x, 16 y)
    const double f0 = quadratic(curvature, x0);
    const double slope = -80.; // gradient . direction
    const auto along = [&](double alpha) {
        return quadratic(
            curvature,
            std::array{x0[0] + (alpha * direction[0]), x0[1] + (alpha * direction[1])}
        );
    };
    std::vector<Point> trials; // the trial length and its value
    OA::GLineSearchOptions options;
    options.alpha_init = 0.15;
    const auto result = OA::GLineSearch::search(
        [&](std::vector<std::vector<double>> const &points) {
            std::vector<double> values;
            for(auto const &p : points) {
                values.push_back(quadratic(curvature, p));
                trials.push_back({.x = {(p[0] - x0[0]) / direction[0]}, .f = values.back()});
            }
            return values;
        },
        x0,
        direction,
        f0,
        slope,
        options
    );
    if(trials.size() != 5) {
        std::cerr << "local_search_steps: the line search took " << trials.size() << " trials\n";
        return false;
    }
    check.compare("trial 1", trials[0], std::array{0.6}, 42.1);
    check.compare("trial 2", trials[1], std::array{0.15}, 24.1);
    check.compare("trial 3", trials[2], std::array{0.0375}, 29.725);
    check.compare("trial 4", trials[3], std::array{0.009375}, 31.7640625);
    check.compare("the last trial", trials[4], std::array{0.25}, 22.5);
    check.compare("the accepted length", result.alpha, 0.25);

    // The figure
    GDataLog log("A batched line search", 1, 1);
    log.setShowCanvasLabel(false);
    log.setCanvasDimensions(1300, 800);
    GPlotSpec function = curve("f along the direction", Color::BLACK, LineStyle::STRAIGHT, 2);
    function.drawing_args = "AL";
    function.pad_title = "A batched line search";
    function.x_label = "#alpha";
    function.y_label = "f(x_{0} + #alpha d)";
    function.legend = LegendPosition::TOP_LEFT;
    const auto function_id = log.declareSeries(function);
    constexpr std::size_t N_NODES = 210;
    constexpr double ALPHA_MAX = 0.65;
    for(std::size_t k = 0; k <= N_NODES; ++k) {
        const double alpha = ALPHA_MAX * static_cast<double>(k) / static_cast<double>(N_NODES);
        log.append(function_id, alpha, along(alpha));
    }
    const auto armijo_id = log.overlaySeries(
        function_id,
        curve("Armijo limit", Color::GREY, LineStyle::LONG_DASHED, 2)
    );
    for(const double alpha : {0., ALPHA_MAX}) {
        log.append(armijo_id, alpha, f0 + (options.c1 * alpha * slope));
    }
    for(auto const &t : trials) {
        const bool accepted = &t == &trials.back(); // the minimum of the parabola, checked above
        log.spec(function_id)
            .markers.push_back(
                {.x = t.x[0],
                 .y = t.f,
                 .shape = accepted ? Marker::CLOSED_STAR : Marker::CLOSED_CIRCLE,
                 .colour = accepted ? Color::BLUE : Color::ORANGE,
                 .size = accepted ? 3.5 : 2.}
            );
    }
    log.writeToFile("line-search.C", PlotBackend::ROOT);
    return check.ok() and steps.ok();
}

/******************************************************************************/
/**
 * @brief The worked example of the simplex, f = x^2 + 2 y^2 from (4, -2) with edges of length 2
 * @return Whether the numbers are those of the manual
 */
bool simplexExample() {
    OA::GNelderMead oa;
    oa.settings().initial_edge = 2.;
    oa.settings().max_iterations = 4;
    // Three vertices and their four trial points: the whole population
    const auto run = record(oa, {2., 4.}, std::array{4., -2.}, 3 + OA::NM_N_TRIALS);
    if(run.iterations.size() != 4) {
        std::cerr << "local_search_steps: the simplex took " << run.iterations.size()
                  << " iterations\n";
        return false;
    }
    GNumberCheck check;
    const auto compare = [&](std::string_view what,
                             std::vector<Point> const &individuals,
                             std::vector<Point> const &printed) {
        for(std::size_t i = 0; i < printed.size(); ++i) {
            check.compare(what, individuals[i], printed[i].x, printed[i].f);
        }
    };
    // The vertices keep their places in the population: a trial point replaces the worst in place.
    // The trials follow in the order reflection, expansion, inside and outside contraction.
    compare(
        "the first simplex",
        run.iterations[0],
        {{.x = {4., -2.}, .f = 24.}, {.x = {6., -2.}, .f = 44.}, {.x = {4., 0.}, .f = 16.}}
    );
    compare(
        "iteration 1",
        run.iterations[1],
        {{.x = {4., -2.}, .f = 24.},
         {.x = {6., -2.}, .f = 44.},
         {.x = {4., 0.}, .f = 16.},
         {.x = {2., 0.}, .f = 4.},
         {.x = {0., 1.}, .f = 2.},
         {.x = {5., -1.5}, .f = 29.5},
         {.x = {3., -0.5}, .f = 9.5}}
    );
    compare(
        "iteration 2",
        run.iterations[2],
        {{.x = {4., -2.}, .f = 24.},
         {.x = {0., 1.}, .f = 2.},
         {.x = {4., 0.}, .f = 16.},
         {.x = {0., 3.}, .f = 18.},
         {.x = {-2., 5.5}, .f = 64.5},
         {.x = {3., -0.75}, .f = 10.125},
         {.x = {1., 1.75}, .f = 7.125}}
    );
    compare(
        "iteration 3",
        run.iterations[3],
        {{.x = {1., 1.75}, .f = 7.125},
         {.x = {0., 1.}, .f = 2.},
         {.x = {4., 0.}, .f = 16.},
         {.x = {-3., 2.75}, .f = 24.125},
         {.x = {-6.5, 4.125}, .f = 76.28125},
         {.x = {2.25, 0.6875}, .f = 6.0078125},
         {.x = {-1.25, 2.0625}, .f = 10.0703125}}
    );
    check.compare(
        "the evaluations of an iteration",
        static_cast<double>(run.evaluations[3] - run.evaluations[2]),
        4.
    );
    std::cout << "local_search_steps: simplex example: evaluations";
    for(const auto n : run.evaluations) {
        std::cout << ' ' << n;
    }
    std::cout << '\n';
    return check.ok();
}

/******************************************************************************/
/**
 * @brief The figure of a simplex in the valley
 * @return Whether the simplex reached the goal
 */
bool simplexInValley() {
    OA::GNelderMead oa;
    oa.settings().initial_edge = 0.5;
    oa.settings().max_iterations = 1000;
    oa.settings().quality_threshold = VALLEY_GOAL;
    // The three vertices, which are drawn, and the trials, one of which reaches the goal first
    const auto run = record(oa, VALLEY, VALLEY_START, 3 + OA::NM_N_TRIALS);

    GDataLog log("A simplex in a narrow valley", 1, 1);
    const auto valley = drawValley(log, "A simplex in a narrow valley", "");
    constexpr std::size_t EVERY = 2;
    for(std::size_t i = 0; i < run.iterations.size(); i += EVERY) {
        const bool odd = (i / EVERY) % 2 == 1;
        const auto id = log.overlaySeries(
            valley,
            curve("", odd ? Color::ORANGE : Color::BLUE, LineStyle::STRAIGHT, 2)
        );
        for(const std::size_t v : {0, 1, 2, 0}) { // closed
            log.append(id, run.iterations[i][v].x[0], run.iterations[i][v].x[1]);
        }
    }
    log.writeToFile("nm-valley.C", PlotBackend::ROOT);
    std::cout << "local_search_steps: simplex: " << run.iterations.size() - 1 << " iterations, "
              << run.evaluations.back() << " evaluations\n";
    return reachedGoal(run);
}

} // anonymous namespace

/******************************************************************************/

int main() {
    GGenevaInitializer const gi;

    // One consumer per process (Invariant 5); a single thread is plenty for these small runs.
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1},
        consumerModules()
    );

    bool ok = true;
    const auto part = [&ok](std::string_view name, bool succeeded) {
        if(not succeeded) {
            std::cerr << "local_search_steps: " << name << " failed\n";
            ok = false;
        }
    };
    part("the comparison of the descents", compareDescents());
    part("the example of the gradient descent", gradientExample());
    part("the example of the simplex", simplexExample());
    part("the simplex in the valley", simplexInValley());
    return ok ? 0 : 1;
}
