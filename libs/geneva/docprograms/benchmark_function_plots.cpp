/**
 * @file benchmark_function_plots.cpp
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
 * The pictures of the benchmark functions in the manual's appendix, drawn by dietrich.
 *
 * Every value drawn comes from GBenchmarkFunctions.hpp, through the dispatcher the optimizers
 * evaluate with, so a figure shows the function as the code computes it and never a formula typed
 * a second time. A radially symmetric function is shown as a cut along one axis, with the curves
 * that bound it from below and above where it has them and its global minimum marked. Every other
 * function is shown over two parameters, as a colour map seen from above and as a surface, with its
 * global minimum marked on the surface where the minimum lies away from the origin. The axes are
 * numbered from 1, as in the appendix's formulas.
 *
 * The programme writes ROOT macros; the manual's `make figures` target renders them. Nothing here
 * is random, so a rerun writes the same figures.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "dietrich/GPlotDesigner.hpp"
#include "geneva/individuals/GBenchmarkFunctions.hpp"

using namespace Gem::Geneva;
using namespace Gem::Dietrich;

namespace {

/**
 * @brief The function @p id at the point (x0, x1), evaluated by the code the optimizers use.
 * @param id The function's identifier (one of the Benchmarks::FUNC_* constants)
 * @param x0 The first parameter
 * @param x1 The second parameter
 * @return The function's value
 */
double f(int id, double x0, double x1) {
    const std::array<double, 2> x{x0, x1};
    return Benchmarks::eval(id, x.data(), 2);
}

/** A curve that bounds a cut from below or above, with its legend entry and its line style. */
struct Envelope {
    std::string name;
    std::function<double(double)> bound;
    gLineStyle style; ///< the upper envelope dashed, the lower one dotted
};

/** A radially symmetric function, drawn as a cut along the first axis through the origin. */
struct Cut {
    int id;
    std::string file;
    std::string name;
    double half_width;               ///< the cut covers [-half_width, half_width]
    std::vector<Envelope> envelopes; ///< empty where the function has none
};

/** A function drawn over two parameters. */
struct Landscape {
    int id;
    std::string file;
    std::string name;
    std::array<double, 4> box; ///< the rectangle drawn: lower and upper x0, lower and upper x1
    std::size_t nodes;         ///< evaluations per axis
    std::size_t surface_nodes; ///< the surface's grid; coarser, so its mesh stays readable
    bool log_map = false;      ///< the map shows log10(1 + f): for f >= 0 spanning decades
    std::optional<std::array<double, 2>> minimum; ///< a point marked on the surface
};

/** Evaluations along a cut: fine enough for the shells of the noisy parabola near the edge. */
constexpr std::size_t CUT_NODES = 1601;
/**
 * An envelope is drawn through every 50th node of the cut (33 nodes, the origin among them), which
 * its smooth curve needs. ROOT's PNG output starts a dash pattern anew at every segment of a line,
 * so the line through all nodes, whose segments are a pixel or two long, would look solid.
 */
constexpr std::size_t ENVELOPE_STRIDE = 50;

/**
 * @brief Draws one cut, its envelopes and its minimum at the origin into a ROOT macro.
 * @param c The function and how to draw it
 * @return The value at the origin (the global minimum the figure marks)
 */
double drawCut(const Cut &c) {
    const std::string title = c.name + " along the first axis";
    GDataLog log(title, 1, 1);
    log.setShowCanvasLabel(false); // a figure of one pad has one title, the pad's

    GPlotSpec curve(plotKind::graph_2d);
    curve.plot_mode = graphPlotMode::CURVE;
    curve.name = "f(x_{1}, 0)";
    curve.pad_title = title;
    curve.x_label = "x_{1}";
    curve.y_label = "f(x_{1}, 0)";
    curve.columns = {"x", "y"};
    curve.line_width = 2;
    curve.legend = legendPosition::TOP_LEFT;
    curve.legend_room = true; // the curve leaves no corner free
    const auto curve_id = log.declareSeries(curve);

    std::vector<GDataLog::SeriesId> envelope_ids;
    for(auto const &e : c.envelopes) {
        GPlotSpec spec(plotKind::graph_2d);
        spec.plot_mode = graphPlotMode::CURVE;
        spec.name = e.name;
        spec.columns = {"x", "y"};
        spec.line_width = 2;
        spec.line_style = e.style;
        envelope_ids.push_back(log.overlaySeries(curve_id, spec));
    }

    for(std::size_t i = 0; i < CUT_NODES; ++i) {
        const double x = -c.half_width + 2. * c.half_width * static_cast<double>(i) /
                                             static_cast<double>(CUT_NODES - 1);
        log.append(curve_id, x, f(c.id, x, 0.));
        for(std::size_t e = 0; e < c.envelopes.size() and i % ENVELOPE_STRIDE == 0; ++e) {
            log.append(envelope_ids[e], x, c.envelopes[e].bound(x));
        }
    }

    const double f_0 = f(c.id, 0., 0.);
    GPlotSpec minimum(plotKind::graph_2d);
    minimum.plot_mode = graphPlotMode::SCATTER;
    minimum.drawing_args = "P*,same"; // a star, drawn onto the curve
    minimum.name = "global minimum, f(0, 0) = " + std::to_string(static_cast<int>(f_0));
    minimum.columns = {"x", "y"};
    log.append(log.overlaySeries(curve_id, minimum), 0., f_0);

    log.writeToFile(c.file + ".C", plotBackend::ROOT);
    return f_0;
}

/**
 * @brief Draws one function over two parameters: a colour map seen from above, and a surface.
 * @param l The function and the rectangle it is drawn over
 * @return The smallest value among the evaluations drawn
 */
double drawLandscape(const Landscape &l) {
    GDataLog log(l.name, 2, 1);
    log.setShowCanvasLabel(false); // the two pads carry the titles
    log.setCanvasDimensions(1400, 600);

    const auto declare =
        [&](const std::string &pad_title, const char *how, std::size_t n, bool lg) {
            GPlotSpec spec(plotKind::graph_3d);
            spec.name = l.name;
            spec.pad_title = pad_title;
            spec.x_label = "x_{1}";
            spec.y_label = "x_{2}";
            spec.z_label = lg ? "log_{10}(1 + f(x_{1}, x_{2}))" : "f(x_{1}, x_{2})";
            spec.columns = {"x", "y", "z"};
            spec.drawing_args = how;
            spec.n_bins_x = n; // the grid ROOT interpolates onto: the resolution of the evaluations
            spec.n_bins_y = n;
            return log.declareSeries(spec);
        };
    const auto map_id = declare(l.name + ", seen from above", "CONT4Z", l.nodes, l.log_map);
    const auto surface_id = declare(l.name + " as a surface", "SURF1", l.surface_nodes, false);

    double lowest = std::numeric_limits<double>::infinity();
    const auto sample = [&](GDataLog::SeriesId id, std::size_t n, bool lg) {
        for(std::size_t i = 0; i < n; ++i) {
            const double x0 = l.box[0] + (l.box[1] - l.box[0]) * static_cast<double>(i) /
                                             static_cast<double>(n - 1);
            for(std::size_t j = 0; j < n; ++j) {
                const double x1 = l.box[2] + (l.box[3] - l.box[2]) * static_cast<double>(j) /
                                                 static_cast<double>(n - 1);
                const double v = f(l.id, x0, x1);
                log.append(id, x0, x1, lg ? std::log10(1. + v) : v);
                lowest = std::min(lowest, v);
            }
        }
    };
    sample(map_id, l.nodes, l.log_map);
    sample(surface_id, l.surface_nodes, false);

    if(l.minimum.has_value()) {
        const auto [m0, m1] = *l.minimum;
        const double v = f(l.id, m0, m1);
        GPlotSpec mark(plotKind::graph_3d);
        mark.name = std::format("global minimum, f = {:.2f}", v);
        mark.columns = {"x", "y", "z"};
        // On the surface, not the map: ROOT draws the points of a 3-d graph in a 3-d frame, which
        // over a map seen from above would be a second box at a different scale.
        log.append(log.overlaySeries(surface_id, mark), m0, m1, v);
    }

    log.writeToFile(l.file + ".C", plotBackend::ROOT);
    return lowest;
}

} // anonymous namespace

/******************************************************************************/

// NOLINTNEXTLINE(readability-function-size) -- documentation program's main: a linear script of the figures it draws
int main() {
    using namespace Benchmarks;

    // The noisy parabola (cos(r^2) + 2) r^2 lies between r^2 and 3 r^2; Salomon's
    // 1 + 0.1 r - cos(2 pi r) between 0.1 r and 2 + 0.1 r. On the cut, r = |x_1|.
    const std::vector<Cut> cuts{
        {.id = FUNC_PARABOLA,
         .file = "benchmark-parabola",
         .name = "Parabola",
         .half_width = 8.,
         .envelopes = {}},
        {.id = FUNC_NOISYPARABOLA,
         .file = "benchmark-noisy-parabola",
         .name = "Berlich noisy parabola",
         .half_width = 8.,
         .envelopes =
             {{.name = "upper envelope 3x_{1}^{2}",
               .bound = [](double x) { return 3. * x * x; },
               .style = gLineStyle::shortdashed},
              {.name = "lower envelope x_{1}^{2}",
               .bound = [](double x) { return x * x; },
               .style = gLineStyle::dotted}}},
        {.id = FUNC_SALOMON,
         .file = "benchmark-salomon",
         .name = "Salomon function",
         .half_width = 8.,
         .envelopes = {
             {.name = "upper envelope 2 + 0.1|x_{1}|",
              .bound = [](double x) { return 2. + 0.1 * std::abs(x); },
              .style = gLineStyle::shortdashed},
             {.name = "lower envelope 0.1|x_{1}|",
              .bound = [](double x) { return 0.1 * std::abs(x); },
              .style = gLineStyle::dotted}
         }},
    };
    // The rectangle drawn: [-h, h] in both parameters, or a box of its own.
    const auto sq = [](double h) { return std::array<double, 4>{-h, h, -h, h}; };
    const std::vector<Landscape> landscapes{
        {.id = FUNC_PARABOLA,
         .file = "benchmark-parabola-2d",
         .name = "Parabola",
         .box = sq(10.),
         .nodes = 101,
         .surface_nodes = 41},
        {.id = FUNC_ROSENBROCK,
         .file = "benchmark-rosenbrock",
         .name = "Rosenbrock function",
         .box = {-2., 2., -1., 3.},
         .nodes = 161,
         .surface_nodes = 61,
         .log_map = true},
        {.id = FUNC_ACKLEY,
         .file = "benchmark-ackley",
         .name = "Ackley function (pairwise)",
         .box = sq(10.),
         .nodes = 161,
         .surface_nodes = 81},
        {.id = FUNC_RASTRIGIN,
         .file = "benchmark-rastrigin",
         .name = "Rastrigin function",
         .box = sq(5.12),
         .nodes = 161,
         .surface_nodes = 81},
        {.id = FUNC_SCHWEFEL,
         .file = "benchmark-schwefel",
         .name = "Schwefel function",
         .box = sq(500.),
         .nodes = 161,
         .surface_nodes = 81},
        {.id = FUNC_NEGPARABOLA,
         .file = "benchmark-negative-parabola",
         .name = "Negative parabola",
         .box = sq(10.),
         .nodes = 101,
         .surface_nodes = 41},
        {.id = FUNC_ACKLEY_CANONICAL,
         .file = "benchmark-ackley-canonical",
         .name = "Ackley function",
         .box = sq(10.),
         .nodes = 201,
         .surface_nodes = 81},
        {.id = FUNC_GRIEWANK,
         .file = "benchmark-griewank",
         .name = "Griewank function",
         .box = sq(40.),
         .nodes = 201,
         .surface_nodes = 81},
        {.id = FUNC_LEVY,
         .file = "benchmark-levy",
         .name = "Levy function",
         .box = sq(10.),
         .nodes = 201,
         .surface_nodes = 101},
        // The minimum of x^4 - 16 x^2 + 5 x, the root of 4 x^3 - 32 x + 5 near -2.9, in each axis.
        {.id = FUNC_STYBLINSKI_TANG,
         .file = "benchmark-styblinski-tang",
         .name = "Styblinski-Tang function",
         .box = sq(5.),
         .nodes = 161,
         .surface_nodes = 61,
         .log_map = false,
         .minimum = std::array<double, 2>{-2.903534, -2.903534}},
        // With n = 2 the weights are 1 and 10^6, so over [-5, 5] in both parameters the function
        // is a valley along x_1 a few pixels wide. Over a hundredth of that range in x_2 its level
        // lines are visible as ellipses, ten times as long as wide on the drawn axes; the map
        // shows log10(1 + f), as the values still span three decades.
        {.id = FUNC_ELLIPSOID,
         .file = "benchmark-ellipsoid",
         .name = "Ellipsoid function",
         .box = {-5., 5., -0.05, 0.05},
         .nodes = 201,
         .surface_nodes = 81,
         .log_map = true},
        // Its narrowest ridge, near x_2 = pi, is about 0.2 wide: a dozen evaluations across it.
        {.id = FUNC_MICHALEWICZ,
         .file = "benchmark-michalewicz",
         .name = "Michalewicz function",
         .box = {0., GBM_PI, 0., GBM_PI},
         .nodes = 201,
         .surface_nodes = 81},
        // The quartic term makes the values span five decades over the domain.
        {.id = FUNC_ZAKHAROV,
         .file = "benchmark-zakharov",
         .name = "Zakharov function",
         .box = {-5., 10., -5., 10.},
         .nodes = 201,
         .surface_nodes = 81,
         .log_map = true},
    };

    // Each minimum a cut marks is the global one the appendix states, f = 0 at the origin; a point
    // marked on a surface lies no higher than any evaluation drawn of that function.
    bool minima_hold = true;
    for(auto const &c : cuts) {
        minima_hold = minima_hold && drawCut(c) == 0.;
    }
    for(auto const &l : landscapes) {
        const double lowest = drawLandscape(l);
        if(l.minimum.has_value()) {
            minima_hold = minima_hold && f(l.id, (*l.minimum)[0], (*l.minimum)[1]) <= lowest;
        }
    }

    std::cout << "benchmark_function_plots: wrote " << cuts.size() << " cuts and "
              << landscapes.size() << " landscapes\n";
    if(not minima_hold) {
        std::cerr << "benchmark_function_plots: a marked minimum is not the lowest value drawn\n";
        return 1;
    }
    return 0;
}
