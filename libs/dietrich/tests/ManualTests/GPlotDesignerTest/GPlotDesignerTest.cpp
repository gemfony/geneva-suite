/**
 * @file GPlotDesignerTest.cpp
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

// Standard headers go here
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>

// Geneva headers go here
#include "dietrich/GPlotDesigner.hpp"

using namespace Gem::Common;
using namespace Gem::Dietrich; // the plotting types live here

namespace {

/******************************************************************************/
/**
 * Fills the graph whose values the data validity driver reads back: five points whose values
 * every format stores exactly, followed by two whose values need all 17 significant digits
 * (1/3 and 0.1 + 0.2), so that a writer that goes through float or prints fewer digits is seen.
 *
 * @param g The graph to fill
 */
void fillDataGraph(GGraph2D &g) {
    for(std::size_t i = 0; i < 5; i++) {
        const auto x = static_cast<double>(i);
        const double y = static_cast<double>(i) * 0.5;
        g &std::tuple<double, double>(x, y);
    }
    g &std::tuple<double, double>(5., 1. / 3.);
    g &std::tuple<double, double>(6., 0.1 + 0.2);
}

/******************************************************************************/
/**
 * A graph whose values span several decades on both axes, drawn with logarithmic axes: what the
 * real tool behind each backend has to accept when a plotter asks for a logarithmic scale. Two
 * further graphs are laid over it; they lie below the first one, so the pad must make room for
 * them, and the three are to be told apart by colour, by the style of their lines (solid, dashed
 * and dotted) and by a legend.
 *
 * @param label The label of the plot
 * @return The plotter
 */
std::shared_ptr<GGraph2D> decadesGraph(const std::string &label) {
    auto g = std::make_shared<GGraph2D>();
    g->setPlotLabel(label);
    g->setXAxisLabel("x (logarithmic)");
    g->setYAxisLabel("y (logarithmic)");
    g->setXAxisLogarithmic(true);
    g->setYAxisLogarithmic(true);
    auto const lower = std::make_shared<GGraph2D>();
    lower->setPlotLabel("a tenth of it");
    lower->setLineStyle(LineStyle::SHORT_DASHED);
    auto const lowest = std::make_shared<GGraph2D>();
    lowest->setPlotLabel("a hundredth of it");
    lowest->setLineStyle(LineStyle::DOTTED);
    for(int i = 0; i <= 30; i++) {
        const double x = std::pow(10., -2. + (0.1 * static_cast<double>(i))); // 0.01 ... 10
        (*g) & std::tuple<double, double>(x, 100. * x * x);                   // 0.01 ... 10000
        (*lower) & std::tuple<double, double>(x, 10. * x * x);
        (*lowest) & std::tuple<double, double>(x, x * x);
    }
    g->registerSecondaryPlotter(lower);
    g->registerSecondaryPlotter(lowest);
    return g;
}

/**
 * @brief A sampled surface drawn with its colour map projected onto the floor or ceiling of the box,
 * and a short path drawn onto that map as an overlay (a line through markers, at the map's height).
 *
 * @param where Where the colour map is shown
 * @param label The plot label
 * @return The surface plotter, with the path registered as its secondary plotter
 */
std::shared_ptr<GGraph3D> projectedSurface(SurfaceProjection where, const std::string &label) {
    auto surface = std::make_shared<GGraph3D>();
    surface->setPlotLabel(label);
    surface->setXAxisLabel("x");
    surface->setYAxisLabel("y");
    surface->setZAxisLabel("z");
    surface->setSurfaceProjection(where);

    constexpr std::size_t NODES = 25;
    double z_lo = std::numeric_limits<double>::max();
    double z_hi = std::numeric_limits<double>::lowest();
    for(std::size_t i = 0; i < NODES; ++i) {
        for(std::size_t j = 0; j < NODES; ++j) {
            double const x = -2. + 4. * static_cast<double>(i) / static_cast<double>(NODES - 1);
            double const y = -2. + 4. * static_cast<double>(j) / static_cast<double>(NODES - 1);
            double const z = std::cos(x) * std::sin(y) + 0.1 * (x * x + y * y);
            (*surface) & std::tuple<double, double, double>(x, y, z);
            z_lo = std::min(z_lo, z);
            z_hi = std::max(z_hi, z);
        }
    }

    // The path lies on the map: its z is the height at which the projection is drawn.
    double const plane = (where == SurfaceProjection::FLOOR) ? z_lo : z_hi;
    auto const path = std::make_shared<GGraph3D>();
    path->setPlotLabel("a path on the map");
    path->setDrawLines(true);
    for(std::size_t k = 0; k < 20; ++k) {
        double const t = static_cast<double>(k) / 19.;
        (*path) & std::tuple<double, double, double>(
                      1.8 * (1. - t) * std::cos(6. * t),
                      1.8 * (1. - t) * std::sin(6. * t),
                      plane
                  );
    }
    surface->registerSecondaryPlotter(path);
    return surface;
}

} // anonymous namespace

// NOLINTNEXTLINE(readability-function-size) -- single demo main driving the ROOT/gnuplot/matplotlib backends end to end with the same graph/histogram/function data
int main(int /*argc*/, char *const * /*argv*/) {
    std::tuple<double, double> const min_max_x(-std::numbers::pi, std::numbers::pi);
    std::tuple<double, double> const min_max_y(-std::numbers::pi, std::numbers::pi);

    auto const gsin_ptr = std::make_shared<GGraph2D>();
    gsin_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    gsin_ptr->setPlotLabel("Sine and cosine functions, plotted through TGraph");
    gsin_ptr->setXAxisLabel("x");
    gsin_ptr->setYAxisLabel("sin(x) vs. cos(x)");

    auto const gcos_ptr = std::make_shared<GGraph2D>();
    gcos_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    gcos_ptr->setPlotLabel("A cosine function, plotted through TGraph");
    gcos_ptr->setXAxisLabel("x");
    gcos_ptr->setYAxisLabel("cos(x)");

    auto const gcos_ptr_2 = std::make_shared<GGraph2D>();
    gcos_ptr_2->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    gsin_ptr->registerSecondaryPlotter(gcos_ptr_2);

    for(std::size_t i = 0; i < 1000; i++) {
        double const x = 2 * std::numbers::pi * static_cast<double>(i) / 1000. - std::numbers::pi;

        (*gsin_ptr) & std::tuple<double, double>(x, sin(x));
        (*gcos_ptr) & std::tuple<double, double>(x, cos(x));
        (*gcos_ptr_2) & std::tuple<double, double>(x, cos(x));
    }

    auto const gsin_plotter_1d_ptr = std::make_shared<GFunctionPlotter1D>("sin(x)", min_max_x);
    gsin_plotter_1d_ptr->setPlotLabel("A sine function, plotted through TF1");
    gsin_plotter_1d_ptr->setXAxisLabel("x");
    gsin_plotter_1d_ptr->setYAxisLabel("sin(x)");

    auto const gcos_plotter_1d_ptr = std::make_shared<GFunctionPlotter1D>("cos(x)", min_max_x);
    gcos_plotter_1d_ptr->setPlotLabel("A cosine function, plotted through TF1");
    gcos_plotter_1d_ptr->setXAxisLabel("x");
    gcos_plotter_1d_ptr->setYAxisLabel("cos(x)");

    auto const schwefel_plotter_2d_ptr = std::make_shared<GFunctionPlotter2D>(
        "-0.5*(x*sin(sqrt(abs(x))) + y*sin(sqrt(abs(y))))",
        min_max_x,
        min_max_y
    );
    schwefel_plotter_2d_ptr->setPlotLabel("The Schwefel function");
    schwefel_plotter_2d_ptr->setXAxisLabel("x");
    schwefel_plotter_2d_ptr->setYAxisLabel("y");
    schwefel_plotter_2d_ptr->setZAxisLabel("Schwefel function");
    schwefel_plotter_2d_ptr->setDrawingArguments("surf1");

    auto const noisy_parabola_plotter_2d_ptr =
        std::make_shared<GFunctionPlotter2D>("(cos(x^2+y^2) + 2)*(x^2+y^2)", min_max_x, min_max_y);
    noisy_parabola_plotter_2d_ptr->setPlotLabel("The noisy parabola");
    noisy_parabola_plotter_2d_ptr->setXAxisLabel("x");
    noisy_parabola_plotter_2d_ptr->setYAxisLabel("y");
    noisy_parabola_plotter_2d_ptr->setZAxisLabel("Noisy parabola");
    noisy_parabola_plotter_2d_ptr->setDrawingArguments("surf1");

    GPlotDesigner gpd("Sine and cosine and 2D-functions", 3, 5);

    gpd.setCanvasDimensions(1200, 2200);
    gpd.registerPlotter(gsin_ptr);
    gpd.registerPlotter(gcos_ptr);
    gpd.registerPlotter(gsin_plotter_1d_ptr);
    gpd.registerPlotter(gcos_plotter_1d_ptr);
    gpd.registerPlotter(schwefel_plotter_2d_ptr);
    gpd.registerPlotter(noisy_parabola_plotter_2d_ptr);
    // The floor projection's legend is placed in a corner: its labels are longer than the box is
    // wide at the fixed text size of a placed legend, so ROOT must draw them smaller.
    auto const floor_projection =
        projectedSurface(SurfaceProjection::FLOOR, "a surface, its map on the floor");
    floor_projection->setLegendPosition(LegendPosition::TOP_LEFT);
    gpd.registerPlotter(floor_projection);
    gpd.registerPlotter(
        projectedSurface(SurfaceProjection::CEILING, "a surface, its map on the ceiling")
    );
    gpd.registerPlotter(decadesGraph("a power law with logarithmic axes"));
    // Labels too long for a legend: on a 3-d pad with a palette, where the band may grow only to
    // the palette, and in a 2-d corner, where even the grown box is too narrow for the label.
    {
        auto const surface = projectedSurface(SurfaceProjection::FLOOR, "a surface");
        surface->secondaryPlotters().front()->setPlotLabel(
            "a path whose label is far too long for the band at the top left of the pad"
        );
        gpd.registerPlotter(surface);
        auto const power = decadesGraph(
            "a power law whose label is longer than any legend box can be, so that it has to be "
            "shortened at its end, marked with three dots"
        );
        power->setLegendPosition(LegendPosition::TOP_LEFT);
        gpd.registerPlotter(power);
        // Two labelled 4-d graphs of different ranges in one pad: one frame for both, a marker
        // sample for each.
        auto const cloud = std::make_shared<GGraph4D>();
        auto const other = std::make_shared<GGraph4D>();
        for(int i = 0; i < 20; ++i) {
            const double t = static_cast<double>(i) / 19.;
            (*cloud) & std::tuple<double, double, double, double>(t, t * t, 1. - t, t);
            (*other) & std::tuple<double, double, double, double>(1. + t, -t, 2. * t, 1. - t);
        }
        cloud->setPlotLabel("a cloud");
        other->setPlotLabel("another cloud, further out");
        cloud->registerSecondaryPlotter(other);
        gpd.registerPlotter(cloud);
        // Points that fill the whole frame and a curve along their bottom: no corner is free, so
        // the legend gets a band of its own below them.
        auto const everywhere = std::make_shared<GGraph2D>();
        everywhere->setPlotMode(GraphPlotMode::SCATTER);
        everywhere->setPlotLabel("points everywhere");
        auto const bottom = std::make_shared<GGraph2D>();
        bottom->setPlotLabel("a curve along the bottom");
        for(int i = 0; i <= 20; ++i) {
            for(int j = 0; j <= 10; ++j) {
                (*everywhere) & std::tuple<double, double>(i, 1. + j);
            }
            (*bottom) & std::tuple<double, double>(i, 1.);
        }
        everywhere->registerSecondaryPlotter(bottom);
        everywhere->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
        everywhere->setLegendRoom(true);
        gpd.registerPlotter(everywhere);
        // A 3-d pad of nine labelled series: the band shows six at its second, smaller text size
        // and sums up the other three in its last row.
        auto const crowd = std::make_shared<GGraph3D>();
        crowd->setPlotLabel("series 1");
        for(int i = 0; i < 9; ++i) {
            auto const member = i == 0 ? crowd : std::make_shared<GGraph3D>();
            for(int k = 0; k < 5; ++k) {
                (*member) & std::tuple<double, double, double>(0.1 * k, 0.1 * i, 0.05 * (i + k));
            }
            if(i > 0) {
                member->setPlotLabel("series " + std::to_string(i + 1));
                crowd->registerSecondaryPlotter(member);
            }
        }
        gpd.registerPlotter(crowd);
    }

    gpd.writeToFile("result.C");

    // -------------------------------------------------------------------------
    // A graphs-only designer emitted through the gnuplot backend. The gnuplot
    // backend supports only the graph plotters (GGraph2D/2ED/3D/4D), so this uses
    // a separate designer that registers only graphs (no functions / histograms).
    auto const gp_sin_ptr = std::make_shared<GGraph2D>();
    gp_sin_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    gp_sin_ptr->setPlotLabel("sin(x), gnuplot");
    gp_sin_ptr->setXAxisLabel("x");
    gp_sin_ptr->setYAxisLabel("sin(x)");

    // A secondary plotter sharing the first pad (a second inline dataset).
    auto const gp_cos_ptr = std::make_shared<GGraph2D>();
    gp_cos_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    gp_cos_ptr->setPlotLabel("cos(x), gnuplot");
    gp_sin_ptr->registerSecondaryPlotter(gp_cos_ptr);

    auto const gp_helix_ptr = std::make_shared<GGraph3D>();
    gp_helix_ptr->setPlotLabel("a helix, gnuplot");
    gp_helix_ptr->setXAxisLabel("x");
    gp_helix_ptr->setYAxisLabel("y");
    gp_helix_ptr->setZAxisLabel("z");

    for(std::size_t i = 0; i < 200; i++) {
        double const x = 2 * std::numbers::pi * static_cast<double>(i) / 200. - std::numbers::pi;
        (*gp_sin_ptr) & std::tuple<double, double>(x, std::sin(x));
        (*gp_cos_ptr) & std::tuple<double, double>(x, std::cos(x));

        double const t = 4 * std::numbers::pi * static_cast<double>(i) / 200.;
        (*gp_helix_ptr) & std::tuple<double, double, double>(std::cos(t), std::sin(t), t);
    }

    GPlotDesigner gpd_gnuplot("Graphs through gnuplot", 2, 3);
    gpd_gnuplot.setPlotBackend(Gem::Dietrich::PlotBackend::GNUPLOT);
    gpd_gnuplot.registerPlotter(gp_sin_ptr);
    gpd_gnuplot.registerPlotter(gp_helix_ptr);
    gpd_gnuplot.registerPlotter(
        projectedSurface(SurfaceProjection::FLOOR, "a surface, its map on the floor, gnuplot")
    );
    gpd_gnuplot.registerPlotter(
        projectedSurface(SurfaceProjection::CEILING, "a surface, its map on the ceiling, gnuplot")
    );
    // A pad with logarithmic axes, and a linear one after it: the scale must not carry over.
    gpd_gnuplot.registerPlotter(decadesGraph("a power law with logarithmic axes, gnuplot"));
    gpd_gnuplot.registerPlotter(gp_cos_ptr);
    gpd_gnuplot.writeToFile("result.gp");

    // -------------------------------------------------------------------------
    // The same graphs emitted through the matplotlib backend (which supports the
    // graph plotters and the histograms). A fresh set of plotters is
    // used because a plotter is registered into exactly one designer; the data is
    // identical to the gnuplot demo above.
    auto const mpl_sin_ptr = std::make_shared<GGraph2D>();
    mpl_sin_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    mpl_sin_ptr->setPlotLabel("sin(x), matplotlib");
    mpl_sin_ptr->setXAxisLabel("x");
    mpl_sin_ptr->setYAxisLabel("sin(x)");

    // A secondary plotter sharing the first pad (overlaid on the same axes).
    auto const mpl_cos_ptr = std::make_shared<GGraph2D>();
    mpl_cos_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    mpl_cos_ptr->setPlotLabel("cos(x), matplotlib");
    mpl_sin_ptr->registerSecondaryPlotter(mpl_cos_ptr);

    auto const mpl_helix_ptr = std::make_shared<GGraph3D>();
    mpl_helix_ptr->setPlotLabel("a helix, matplotlib");
    mpl_helix_ptr->setXAxisLabel("x");
    mpl_helix_ptr->setYAxisLabel("y");
    mpl_helix_ptr->setZAxisLabel("z");

    for(std::size_t i = 0; i < 200; i++) {
        double const x = 2 * std::numbers::pi * static_cast<double>(i) / 200. - std::numbers::pi;
        (*mpl_sin_ptr) & std::tuple<double, double>(x, std::sin(x));
        (*mpl_cos_ptr) & std::tuple<double, double>(x, std::cos(x));

        double const t = 4 * std::numbers::pi * static_cast<double>(i) / 200.;
        (*mpl_helix_ptr) & std::tuple<double, double, double>(std::cos(t), std::sin(t), t);
    }

    // Histograms are a matplotlib strength (and a gnuplot gap): a 1-d and a 2-d
    // histogram exercise ax.hist / ax.hist2d.
    auto const mpl_hist1d_ptr = std::make_shared<GHistogram1D>(20, -4.0, 4.0);
    mpl_hist1d_ptr->setPlotLabel("a 1d histogram, matplotlib");
    mpl_hist1d_ptr->setXAxisLabel("value");
    mpl_hist1d_ptr->setYAxisLabel("count");

    auto const mpl_hist2d_ptr = std::make_shared<GHistogram2D>(20, 20, -4.0, 4.0, -4.0, 4.0);
    mpl_hist2d_ptr->setPlotLabel("a 2d histogram, matplotlib");
    mpl_hist2d_ptr->setXAxisLabel("x");
    mpl_hist2d_ptr->setYAxisLabel("y");

    // An INTEGER histogram, rendered by the matplotlib backend (it reads the int32
    // samples via the type-tagged dataColumns() and emits an ax.hist call just like the
    // double histogram).
    auto const mpl_hist1i_ptr = std::make_shared<GHistogram1I>(11, -5.0, 6.0);
    mpl_hist1i_ptr->setPlotLabel("an integer histogram, matplotlib");
    mpl_hist1i_ptr->setXAxisLabel("value");
    mpl_hist1i_ptr->setYAxisLabel("count");

    for(std::size_t i = 0; i < 2000; i++) {
        double const x = 4. * std::sin(static_cast<double>(i));
        double const y = 4. * std::cos(static_cast<double>(i) * 1.3);
        (*mpl_hist1d_ptr) & x;
        (*mpl_hist2d_ptr) & std::tuple<double, double>(x, y);
        (*mpl_hist1i_ptr) & static_cast<std::int32_t>(std::lround(x));
    }

    GPlotDesigner gpd_mpl("Graphs and histograms through matplotlib", 2, 4);
    gpd_mpl.setPlotBackend(Gem::Dietrich::PlotBackend::MATPLOTLIB);
    gpd_mpl.registerPlotter(mpl_sin_ptr);
    gpd_mpl.registerPlotter(mpl_helix_ptr);
    gpd_mpl.registerPlotter(mpl_hist1d_ptr);
    gpd_mpl.registerPlotter(mpl_hist2d_ptr);
    gpd_mpl.registerPlotter(mpl_hist1i_ptr);
    gpd_mpl.registerPlotter(
        projectedSurface(SurfaceProjection::FLOOR, "a surface, its map on the floor, matplotlib")
    );
    gpd_mpl.registerPlotter(decadesGraph("a power law with logarithmic axes, matplotlib"));
    gpd_mpl.writeToFile("result.py");

    // -------------------------------------------------------------------------
    // The same graphs-and-histograms set emitted through the Octave / MATLAB backend
    // (which supports the graph plotters and histograms, using only base Octave-and-MATLAB
    // functions). A fresh set of plotters is used because a plotter is registered into
    // exactly one designer; the data is identical to the matplotlib demo above.
    auto const oct_sin_ptr = std::make_shared<GGraph2D>();
    oct_sin_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    oct_sin_ptr->setPlotLabel("sin(x), octave");
    oct_sin_ptr->setXAxisLabel("x");
    oct_sin_ptr->setYAxisLabel("sin(x)");

    // A secondary plotter sharing the first pad (overlaid via `hold on`).
    auto const oct_cos_ptr = std::make_shared<GGraph2D>();
    oct_cos_ptr->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
    oct_cos_ptr->setPlotLabel("cos(x), octave");
    oct_sin_ptr->registerSecondaryPlotter(oct_cos_ptr);

    auto const oct_helix_ptr = std::make_shared<GGraph3D>();
    oct_helix_ptr->setPlotLabel("a helix, octave");
    oct_helix_ptr->setXAxisLabel("x");
    oct_helix_ptr->setYAxisLabel("y");
    oct_helix_ptr->setZAxisLabel("z");

    for(std::size_t i = 0; i < 200; i++) {
        double const x = 2 * std::numbers::pi * static_cast<double>(i) / 200. - std::numbers::pi;
        (*oct_sin_ptr) & std::tuple<double, double>(x, std::sin(x));
        (*oct_cos_ptr) & std::tuple<double, double>(x, std::cos(x));

        double const t = 4 * std::numbers::pi * static_cast<double>(i) / 200.;
        (*oct_helix_ptr) & std::tuple<double, double, double>(std::cos(t), std::sin(t), t);
    }

    auto const oct_hist1d_ptr = std::make_shared<GHistogram1D>(20, -4.0, 4.0);
    oct_hist1d_ptr->setPlotLabel("a 1d histogram, octave");
    oct_hist1d_ptr->setXAxisLabel("value");
    oct_hist1d_ptr->setYAxisLabel("count");

    auto const oct_hist2d_ptr = std::make_shared<GHistogram2D>(20, 20, -4.0, 4.0, -4.0, 4.0);
    oct_hist2d_ptr->setPlotLabel("a 2d histogram, octave");
    oct_hist2d_ptr->setXAxisLabel("x");
    oct_hist2d_ptr->setYAxisLabel("y");

    auto const oct_hist1i_ptr = std::make_shared<GHistogram1I>(11, -5.0, 6.0);
    oct_hist1i_ptr->setPlotLabel("an integer histogram, octave");
    oct_hist1i_ptr->setXAxisLabel("value");
    oct_hist1i_ptr->setYAxisLabel("count");

    for(std::size_t i = 0; i < 2000; i++) {
        double const x = 4. * std::sin(static_cast<double>(i));
        double const y = 4. * std::cos(static_cast<double>(i) * 1.3);
        (*oct_hist1d_ptr) & x;
        (*oct_hist2d_ptr) & std::tuple<double, double>(x, y);
        (*oct_hist1i_ptr) & static_cast<std::int32_t>(std::lround(x));
    }

    GPlotDesigner gpd_oct("Graphs and histograms through Octave", 2, 4);
    gpd_oct.setPlotBackend(Gem::Dietrich::PlotBackend::OCTAVE);
    gpd_oct.registerPlotter(oct_sin_ptr);
    gpd_oct.registerPlotter(oct_helix_ptr);
    gpd_oct.registerPlotter(oct_hist1d_ptr);
    gpd_oct.registerPlotter(oct_hist2d_ptr);
    gpd_oct.registerPlotter(oct_hist1i_ptr);
    gpd_oct.registerPlotter(
        projectedSurface(SurfaceProjection::CEILING, "a surface, its map on the ceiling, Octave")
    );
    gpd_oct.registerPlotter(decadesGraph("a power law with logarithmic axes, Octave"));
    // A labelled map without its surface under unlabelled points: the map is the legend's only
    // entry, a filled sample, which must reach Octave's key.
    {
        auto const map = projectedSurface(SurfaceProjection::FLOOR, "a map, Octave");
        map->setDrawSurface(false);
        map->secondaryPlotters().front()->setPlotLabel("");
        gpd_oct.registerPlotter(map);
    }
    gpd_oct.writeToFile("result.m");

    // -------------------------------------------------------------------------
    // The CSV and NPZ backends (GDataEmitter): export the raw series data (NOT a rendered plot)
    // in BOTH formats -- a human-inspectable CSV and a binary numpy .npz. A fresh set of
    // plotters is used because a plotter is registered into exactly one designer; the
    // values are deterministic so the validity harness can round-trip them exactly.
    //
    // The first series (a GGraph2D "data graph") holds exactly representable values and two that
    // need 17 significant digits; the harness asserts that series_0's shape and its values
    // round-trip bit-exactly through numpy.load() and the CSV.
    auto const data_g2d_ptr = std::make_shared<GGraph2D>();
    data_g2d_ptr->setPlotLabel("data graph");
    data_g2d_ptr->setXAxisLabel("x");
    data_g2d_ptr->setYAxisLabel("y");
    fillDataGraph(*data_g2d_ptr);

    auto const data_hist1d_ptr = std::make_shared<GHistogram1D>(10, 0.0, 10.0);
    data_hist1d_ptr->setPlotLabel("data histogram");
    data_hist1d_ptr->setXAxisLabel("value");
    for(std::size_t i = 0; i < 8; i++) {
        (*data_hist1d_ptr) & static_cast<double>(i);
    }

    // CSV mode -> result_data.csv (human-inspectable text).
    {
        GPlotDesigner gpd_csv("Series data (CSV)", 1, 2);
        gpd_csv.setDataFormat(Gem::Dietrich::DataFormat::CSV);
        gpd_csv.registerPlotter(data_g2d_ptr);
        gpd_csv.registerPlotter(data_hist1d_ptr);
        gpd_csv.writeToFile("result_data.csv");
    }

    // NPZ mode -> result_data.npz (binary numpy archive). Fresh plotters, identical data,
    // because each plotter belongs to a single designer.
    auto const npz_g2d_ptr = std::make_shared<GGraph2D>();
    npz_g2d_ptr->setPlotLabel("data graph");
    npz_g2d_ptr->setXAxisLabel("x");
    npz_g2d_ptr->setYAxisLabel("y");
    fillDataGraph(*npz_g2d_ptr);

    auto const npz_hist1d_ptr = std::make_shared<GHistogram1D>(10, 0.0, 10.0);
    npz_hist1d_ptr->setPlotLabel("data histogram");
    npz_hist1d_ptr->setXAxisLabel("value");
    for(std::size_t i = 0; i < 8; i++) {
        (*npz_hist1d_ptr) & static_cast<double>(i);
    }

    {
        GPlotDesigner gpd_npz("Series data (NPZ)", 1, 2);
        gpd_npz.setDataFormat(Gem::Dietrich::DataFormat::NPZ);
        gpd_npz.registerPlotter(npz_g2d_ptr);
        gpd_npz.registerPlotter(npz_hist1d_ptr);
        gpd_npz.writeToFile("result_data.npz");
    }

    // A CSV export whose names hold a quote, a backslash and text that looks like the comment
    // line's own key=value pairs, and a histogram of seven bins -> result_data_names.csv; the render
    // validity test reads them back.
    {
        auto const named_ptr = std::make_shared<GGraph2D>();
        named_ptr->setPlotLabel(R"(fit "A" pad=3 of \5)");
        fillDataGraph(*named_ptr);
        // A histogram with a bin count other than the renderer's default of 10
        auto const binned_ptr = std::make_shared<GHistogram1D>(7, 0.0, 7.0);
        binned_ptr->setPlotLabel("seven bins");
        for(std::size_t i = 0; i < 7; i++) {
            (*binned_ptr) & (static_cast<double>(i) + 0.5);
        }
        GPlotDesigner gpd_names(R"(a "canvas" c_x_div=7)", 1, 2);
        gpd_names.setDataFormat(Gem::Dietrich::DataFormat::CSV);
        gpd_names.registerPlotter(named_ptr);
        gpd_names.registerPlotter(binned_ptr);
        gpd_names.writeToFile("result_data_names.csv");
    }

    // A COMPREHENSIVE data export (result_data_full.npz) covering every kind the external
    // renderer (scripts/gem_plot_render.py) understands -- GRAPH_2D (+ a secondary
    // overlay sharing the pad), GRAPH_2D_ERR, GRAPH_3D, GRAPH_4D, HIST_1D and HIST_2D --
    // laid out on a 2x3 canvas. The render-validity ctest feeds this to the bundled Python
    // tool, exercising the (data + self-describing manifest) -> figure round-trip end to end.
    {
        auto const full_g2d = std::make_shared<GGraph2D>();
        full_g2d->setPlotLabel("g2d primary");
        auto const full_g2d_overlay = std::make_shared<GGraph2D>();
        full_g2d_overlay->setPlotLabel("g2d overlay");
        for(std::size_t i = 0; i < 6; i++) {
            const auto x = static_cast<double>(i);
            (*full_g2d) & std::tuple<double, double>(x, x * x);
            (*full_g2d_overlay) & std::tuple<double, double>(x, 2.0 * x);
        }
        full_g2d->registerSecondaryPlotter(full_g2d_overlay); // overlay -> same pad

        auto const full_g2ed = std::make_shared<GGraph2ED>();
        full_g2ed->setPlotLabel("g2ed");
        for(std::size_t i = 0; i < 6; i++) {
            const auto x = static_cast<double>(i);
            (*full_g2ed) & std::tuple<double, double, double, double>(x, 0.1, x * 0.5, 0.2);
        }

        auto const full_g3d = std::make_shared<GGraph3D>();
        full_g3d->setPlotLabel("g3d");
        for(std::size_t i = 0; i < 20; i++) {
            const double t = static_cast<double>(i) * 0.5;
            (*full_g3d) & std::tuple<double, double, double>(std::sin(t), std::cos(t), t);
        }

        auto const full_g4d = std::make_shared<GGraph4D>();
        full_g4d->setPlotLabel("g4d");
        for(std::size_t i = 0; i < 20; i++) {
            const double t = static_cast<double>(i) * 0.5;
            (*full_g4d) &
                std::tuple<double, double, double, double>(std::sin(t), std::cos(t), t, t * t);
        }

        auto const full_h1d = std::make_shared<GHistogram1D>(15, -4.0, 4.0);
        full_h1d->setPlotLabel("h1d");
        auto const full_h2d = std::make_shared<GHistogram2D>(15, 15, -4.0, 4.0, -4.0, 4.0);
        full_h2d->setPlotLabel("h2d");
        for(std::size_t i = 0; i < 64; i++) {
            const double v = std::sin(static_cast<double>(i)) * 3.0;
            const double w = std::cos(static_cast<double>(i)) * 3.0;
            (*full_h1d) & v;
            (*full_h2d) & std::tuple<double, double>(v, w);
        }

        // An INTEGER histogram: its samples export with their TRUE int32 dtype (the .npz
        // member is a real numpy int32 array). The known values 0,0,1,1,1,2,...,9 let the
        // data-validity harness assert the int32 round-trip bit-exactly.
        auto const full_h1i = std::make_shared<GHistogram1I>(10, 0, 10);
        full_h1i->setPlotLabel("h1i");
        for(std::int32_t value = 0; value < 10; value++) {
            for(std::int32_t rep = 0; rep <= value; rep++) {
                (*full_h1i) & value; // value appears (value+1) times
            }
        }

        GPlotDesigner gpd_full("Series data (render coverage)", 3, 3);
        gpd_full.setDataFormat(Gem::Dietrich::DataFormat::NPZ);
        gpd_full.registerPlotter(full_g2d);
        gpd_full.registerPlotter(full_g2ed);
        gpd_full.registerPlotter(full_g3d);
        gpd_full.registerPlotter(full_g4d);
        gpd_full.registerPlotter(full_h1d);
        gpd_full.registerPlotter(full_h2d);
        gpd_full.registerPlotter(full_h1i);
        // Logarithmic axes and two overlaid graphs: the manifest has to carry both to the renderer.
        gpd_full.registerPlotter(decadesGraph("a power law with logarithmic axes, data export"));
        gpd_full.writeToFile("result_data_full.npz");
    }
}
