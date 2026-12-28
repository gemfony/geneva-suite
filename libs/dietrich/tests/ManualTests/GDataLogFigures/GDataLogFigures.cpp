/**
 * @file GDataLogFigures.cpp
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
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

// Geneva headers go here
#include "dietrich/plotting/GDataLog.hpp"

using namespace Gem::Dietrich; // the plotting types live here

namespace {

using SeriesId = GDataLog::SeriesId;

/******************************************************************************/
/**
 * A spec of the given kind with its label, its axes labelled "x", "y" and "z".
 *
 * @param kind The kind of plot
 * @param name The plot label
 * @return The spec
 */
GPlotSpec specOf(PlotKind kind, const std::string &name) {
    GPlotSpec spec(kind);
    spec.name = name;
    spec.x_label = "x";
    spec.y_label = "y";
    spec.z_label = "z";
    return spec;
}

/**
 * A 2-d graph drawn as points, with its label and axis labels.
 *
 * @param name The plot label
 * @param x_label The label of the x axis
 * @param y_label The label of the y axis
 * @return The spec
 */
GPlotSpec scatterOf(
    const std::string &name,
    const std::string &x_label = "x",
    const std::string &y_label = "y"
) {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, name);
    spec.plot_mode = GraphPlotMode::SCATTER;
    spec.x_label = x_label;
    spec.y_label = y_label;
    return spec;
}

/**
 * A labelled star at a point: a filled red one on a 2-d pad, an open blue one (with its height) on
 * a 3-d pad. No other series of the figures is drawn with stars, so that the validity drivers can
 * count the markers by their shape.
 *
 * @param x The x value
 * @param y The y value
 * @param z The height, on a 3-d pad
 * @param label The text beside the star
 * @return The marker
 */
PlotMarker starAt(double x, double y, std::optional<double> z, const std::string &label) {
    const bool three_d = z.has_value();
    return PlotMarker{
        .x = x,
        .y = y,
        .z = z,
        .shape = three_d ? Marker::OPEN_STAR : Marker::CLOSED_STAR,
        .colour = three_d ? Color::BLUE : Color::RED,
        .size = 2.,
        .label = label
    };
}

/******************************************************************************/
/**
 * Fills the graph whose values the data validity driver reads back: five points whose values
 * every format stores exactly, followed by two whose values need all 17 significant digits
 * (1/3 and 0.1 + 0.2), so that a writer that goes through float or prints fewer digits is seen.
 *
 * @param log The log that holds the graph
 * @param id The graph
 */
void fillDataGraph(GDataLog &log, SeriesId id) {
    for(std::size_t i = 0; i < 5; i++) {
        const auto x = static_cast<double>(i);
        const double y = static_cast<double>(i) * 0.5;
        log.append(id, x, y);
    }
    log.append(id, 5., 1. / 3.);
    log.append(id, 6., 0.1 + 0.2);
}

/******************************************************************************/
/**
 * Adds a row with NaN and one with infinity to every series of a log that has floating-point rows:
 * a figure leaves them out, and one that did not would be no valid input of its tool.
 *
 * @param log The log
 */
void appendUndrawable(GDataLog &log) {
    for(SeriesId id = 0; id < log.nSeries(); ++id) {
        if(log.rows(id).empty() or log.spec(id).kind == PlotKind::HIST_1I) {
            continue;
        }
        for(const double bad :
            {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            // The first row with its last value replaced
            std::vector<double> row = log.rows(id).front();
            row.pop_back();
            row.push_back(bad);
            log.append(id, row);
        }
    }
}

/******************************************************************************/
/**
 * A graph whose values span several decades on both axes, drawn with logarithmic axes: what the
 * real tool behind each backend has to accept when a plot asks for a logarithmic scale. Two
 * further graphs are laid over it; they lie below the first one, so the pad must make room for
 * them, and the three are to be told apart by colour, by the style of their lines (solid, dashed
 * and dotted) and by a legend.
 *
 * @param log The log the graphs are declared in
 * @param label The label of the plot
 * @return The first graph, which names the pad
 */
SeriesId declareDecades(GDataLog &log, const std::string &label) {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, label);
    spec.x_label = "x (logarithmic)";
    spec.y_label = "y (logarithmic)";
    spec.x_log = true;
    spec.y_log = true;
    const SeriesId g = log.declareSeries(spec);
    GPlotSpec lower_spec = specOf(PlotKind::GRAPH_2D, "a tenth of it");
    lower_spec.line_style = LineStyle::SHORT_DASHED;
    const SeriesId lower = log.overlaySeries(g, lower_spec);
    GPlotSpec lowest_spec = specOf(PlotKind::GRAPH_2D, "a hundredth of it");
    lowest_spec.line_style = LineStyle::DOTTED;
    const SeriesId lowest = log.overlaySeries(g, lowest_spec);
    for(int i = 0; i <= 30; i++) {
        const double x = std::pow(10., -2. + (0.1 * static_cast<double>(i))); // 0.01 ... 10
        log.append(g, x, 100. * x * x);                                       // 0.01 ... 10000
        log.append(lower, x, 10. * x * x);
        log.append(lowest, x, x * x);
    }
    return g;
}

/**
 * @brief A sampled surface drawn with its colour map projected onto the floor or ceiling of the
 * box, and a short path drawn onto that map as an overlay (a line through markers, at the map's
 * height).
 *
 * @param log The log the surface and the path are declared in
 * @param where Where the colour map is shown
 * @param label The plot label
 * @param path_label The label of the path
 * @return The surface, which names the pad
 */
SeriesId declareProjectedSurface(
    GDataLog &log,
    SurfaceProjection where,
    const std::string &label,
    const std::string &path_label = "a path on the map"
) {
    GPlotSpec spec = specOf(PlotKind::GRAPH_3D, label);
    spec.projection = where;
    const SeriesId surface = log.declareSeries(spec);

    constexpr std::size_t NODES = 25;
    double z_lo = std::numeric_limits<double>::max();
    double z_hi = std::numeric_limits<double>::lowest();
    for(std::size_t i = 0; i < NODES; ++i) {
        for(std::size_t j = 0; j < NODES; ++j) {
            double const x = -2. + 4. * static_cast<double>(i) / static_cast<double>(NODES - 1);
            double const y = -2. + 4. * static_cast<double>(j) / static_cast<double>(NODES - 1);
            double const z = std::cos(x) * std::sin(y) + 0.1 * (x * x + y * y);
            log.append(surface, x, y, z);
            z_lo = std::min(z_lo, z);
            z_hi = std::max(z_hi, z);
        }
    }

    // The path lies on the map: its z is the height at which the projection is drawn.
    double const plane = (where == SurfaceProjection::FLOOR) ? z_lo : z_hi;
    GPlotSpec path_spec = specOf(PlotKind::GRAPH_3D, path_label);
    path_spec.plot_mode = GraphPlotMode::CURVE;
    const SeriesId path = log.overlaySeries(surface, path_spec);
    for(std::size_t k = 0; k < 20; ++k) {
        double const t = static_cast<double>(k) / 19.;
        log.append(
            path,
            1.8 * (1. - t) * std::cos(6. * t),
            1.8 * (1. - t) * std::sin(6. * t),
            plane
        );
    }
    return surface;
}

/******************************************************************************/
/**
 * Three series in colours of their own, with a legend outside the frame, at its right: orange
 * points of a line width (which gnuplot reads only after their style), a dark-green curve with
 * violet markers, and a dashed brown curve; the legend also names a single marker, a triangle.
 *
 * @param log The log the graphs are declared in
 * @param tool The name of the backend, appended to the pad's title
 */
void declareOwnColours(GDataLog &log, const std::string &tool) {
    GPlotSpec points_spec = scatterOf("points");
    points_spec.pad_title = "colours of their own, a legend outside, " + tool;
    points_spec.marker_colour = Color::ORANGE;
    points_spec.line_width = 2;
    points_spec.legend = LegendPosition::OUTSIDE_RIGHT;
    const SeriesId points = log.declareSeries(points_spec);
    GPlotSpec curve_spec = specOf(PlotKind::GRAPH_2D, "a curve with violet markers");
    curve_spec.line_colour = Color::DARK_GREEN;
    curve_spec.marker_colour = Color::VIOLET;
    const SeriesId curve = log.overlaySeries(points, curve_spec);
    GPlotSpec dashed_spec = specOf(PlotKind::GRAPH_2D, "a dashed curve");
    dashed_spec.line_colour = Color::BROWN;
    dashed_spec.line_style = LineStyle::SHORT_DASHED;
    dashed_spec.markers.push_back(
        PlotMarker{
            .x = 0.5,
            .y = 0.75,
            .shape = Marker::CLOSED_TRIANGLE,
            .colour = Color::MAGENTA,
            .size = 2.,
            .label = "T",
            .legend_label = "T: a marker"
        }
    );
    const SeriesId dashed = log.overlaySeries(points, dashed_spec);
    for(int i = 0; i <= 10; ++i) {
        const double x = 0.1 * static_cast<double>(i);
        log.append(points, x, 1. - x);
        log.append(curve, x, x * x);
        log.append(dashed, x, 0.5);
    }
}

/******************************************************************************/
/**
 * A 2-d graph of a sine and one of a cosine over [-pi, pi), 200 points each, as the script
 * backends' figures show them: the sine with the cosine laid over it, and a helix.
 *
 * @param log The log the graphs are declared in
 * @param tool The name of the backend, appended to every label
 * @return The cosine, laid over the sine
 */
SeriesId declareSineCosineHelix(GDataLog &log, const std::string &tool) {
    // The sine's maximum and the helix's start are marked and labelled: the validity drivers count
    // the drawn stars
    GPlotSpec sine_spec = scatterOf("sin(x), " + tool, "x", "sin(x)");
    sine_spec.markers.push_back(starAt(std::numbers::pi / 2., 1., std::nullopt, "maximum"));
    const SeriesId sine = log.declareSeries(sine_spec);
    // A second series sharing the first pad
    const SeriesId cosine = log.overlaySeries(sine, scatterOf("cos(x), " + tool));
    GPlotSpec helix_spec = specOf(PlotKind::GRAPH_3D, "a helix, " + tool);
    helix_spec.markers.push_back(starAt(1., 0., 0., "start"));
    const SeriesId helix = log.declareSeries(helix_spec);
    for(std::size_t i = 0; i < 200; i++) {
        double const x = 2 * std::numbers::pi * static_cast<double>(i) / 200. - std::numbers::pi;
        log.append(sine, x, std::sin(x));
        log.append(cosine, x, std::cos(x));

        double const t = 4 * std::numbers::pi * static_cast<double>(i) / 200.;
        log.append(helix, std::cos(t), std::sin(t), t);
    }
    return cosine;
}

/**
 * A 1-d, a 2-d and an integer histogram of the same 2000 samples, as the matplotlib and the Octave
 * figures show them.
 *
 * @param log The log the histograms are declared in
 * @param tool The name of the backend, appended to every label
 */
void declareHistograms(GDataLog &log, const std::string &tool) {
    GPlotSpec h1_spec = specOf(PlotKind::HIST_1D, "a 1d histogram, " + tool);
    h1_spec.x_label = "value";
    h1_spec.y_label = "count";
    h1_spec.n_bins_x = 20;
    h1_spec.range_x = std::make_tuple(-4., 4.);
    const SeriesId h1 = log.declareSeries(h1_spec);

    GPlotSpec h2_spec = specOf(PlotKind::HIST_2D, "a 2d histogram, " + tool);
    h2_spec.n_bins_x = 20;
    h2_spec.n_bins_y = 20;
    h2_spec.range_x = std::make_tuple(-4., 4.);
    h2_spec.range_y = std::make_tuple(-4., 4.);
    const SeriesId h2 = log.declareSeries(h2_spec);

    // An INTEGER histogram: it is drawn like the double histogram
    GPlotSpec h1i_spec = specOf(PlotKind::HIST_1I, "an integer histogram, " + tool);
    h1i_spec.x_label = "value";
    h1i_spec.y_label = "count";
    h1i_spec.n_bins_x = 11;
    h1i_spec.range_x = std::make_tuple(-5., 6.);
    const SeriesId h1i = log.declareSeries(h1i_spec);

    for(std::size_t i = 0; i < 2000; i++) {
        double const x = 4. * std::sin(static_cast<double>(i));
        double const y = 4. * std::cos(static_cast<double>(i) * 1.3);
        log.append(h1, std::vector<double>{x});
        log.append(h2, x, y);
        log.append(h1i, std::vector<double>{static_cast<double>(std::lround(x))});
    }
}

/******************************************************************************/
/**
 * What real runs leave behind and a tool may stumble over: a pad whose first series has no point, one
 * without any, a value of 0 on a logarithmic axis, a marker beside the data, points of one height of
 * which the best are drawn, a constant colour map, and points beside a surface.
 *
 * @param log The log the pads are declared in
 * @param tool The name of the backend, appended to every label
 */
void declareHardCases(GDataLog &log, const std::string &tool) {
    const SeriesId empty = log.declareSeries(specOf(PlotKind::GRAPH_2D, "empty"));
    const SeriesId kept =
        log.overlaySeries(empty, specOf(PlotKind::GRAPH_2D, "beside an empty series, " + tool));
    log.declareSeries(specOf(PlotKind::GRAPH_4D, "no point at all, " + tool));

    GPlotSpec best_spec = specOf(PlotKind::GRAPH_2D, "ends at 0, " + tool);
    best_spec.y_log = true;
    const SeriesId best = log.declareSeries(best_spec);
    const SeriesId mean = log.overlaySeries(best, specOf(PlotKind::GRAPH_2D, "does not"));
    GPlotSpec marked_spec = scatterOf("a marker beside the data, " + tool);
    marked_spec.markers.push_back(
        PlotMarker{.x = 20., .y = 50., .label = "far", .legend_label = "a marker alone"}
    );
    const SeriesId marked = log.declareSeries(marked_spec);
    GPlotSpec flat_spec = specOf(PlotKind::GRAPH_4D, "the three best, all of one z, " + tool);
    flat_spec.n_best = 3;
    const SeriesId flat = log.declareSeries(flat_spec);
    for(int i = 0; i < 10; ++i) {
        log.append(kept, i, i);
        log.append(best, i, i < 9 ? std::pow(10., 3 - i) : 0.);
        log.append(mean, i, std::pow(10., 4. - (0.5 * i)));
        log.append(marked, 0.3 * i, i);
        log.append(flat, i, i % 4, 1., i);
    }

    GPlotSpec map_spec = specOf(PlotKind::GRAPH_3D, "a constant map, " + tool);
    map_spec.projection = SurfaceProjection::FLOOR;
    GPlotSpec surface_spec = map_spec;
    surface_spec.name = "points beside a surface, " + tool;
    map_spec.surface = false;
    const SeriesId map = log.declareSeries(map_spec);
    const SeriesId surface = log.declareSeries(surface_spec);
    for(int i = 0; i < 5; ++i) {
        for(int j = 0; j < 5; ++j) {
            log.append(map, i, j, 2.);
            log.append(surface, i, j, i * j);
        }
    }
    const SeriesId beside = log.overlaySeries(surface, specOf(PlotKind::GRAPH_3D, "beside"));
    log.append(beside, 8., 8., 20.);
    log.append(beside, -2., 1., 5.);
}

/**
 * Two 1-d histograms and two 2-d histograms of values that lie beside one another, and one of whole
 * numbers beyond 64 bits.
 *
 * @param log The log the histograms are declared in
 * @param tool The name of the backend, appended to every label
 */
void declareOverlaidHistograms(GDataLog &log, const std::string &tool) {
    const SeriesId low = log.declareSeries(specOf(PlotKind::HIST_1D, "low, " + tool));
    const SeriesId high = log.overlaySeries(low, specOf(PlotKind::HIST_1D, "high, ten times more"));
    const SeriesId near = log.declareSeries(specOf(PlotKind::HIST_2D, "near, " + tool));
    const SeriesId far = log.overlaySeries(near, specOf(PlotKind::HIST_2D, "far"));
    const SeriesId large = log.declareSeries(specOf(PlotKind::HIST_1D, "large numbers, " + tool));
    for(int i = 0; i < 300; ++i) {
        log.append(large, std::vector<double>{1.2345678901234567e19 * (1 + (i % 7))});
        const double x = std::sin(static_cast<double>(i));
        const double y = std::cos(1.3 * static_cast<double>(i));
        if(i % 10 == 0) {
            log.append(low, std::vector<double>{x});
        }
        log.append(high, std::vector<double>{5. + x});
        log.append(near, x, y);
        log.append(far, 5. + x, 5. + y);
    }
}

/**
 * The two series of a data export: the graph of fillDataGraph() and a histogram of eight values.
 *
 * @param label The canvas label
 * @return The log
 */
GDataLog dataLog(const std::string &label) {
    GDataLog log(label, 1, 2);
    fillDataGraph(log, log.declareSeries(specOf(PlotKind::GRAPH_2D, "data graph")));
    GPlotSpec histogram_spec = specOf(PlotKind::HIST_1D, "data histogram");
    histogram_spec.x_label = "value";
    histogram_spec.n_bins_x = 10;
    histogram_spec.range_x = std::make_tuple(0., 10.);
    const SeriesId histogram = log.declareSeries(histogram_spec);
    for(std::size_t i = 0; i < 8; i++) {
        log.append(histogram, std::vector<double>{static_cast<double>(i)});
    }
    return log;
}

/******************************************************************************/
/**
 * Every kind ROOT draws, on one canvas -> result.C.
 */
// NOLINTNEXTLINE(readability-function-size) -- one figure of 26 pads, declared in their order
void writeRootFigure() {
    std::tuple<double, double> const min_max_x(-std::numbers::pi, std::numbers::pi);
    std::tuple<double, double> const min_max_y(-std::numbers::pi, std::numbers::pi);

    GDataLog log("Sine and cosine and 2D-functions", 3, 9);
    log.setCanvasDimensions(1200, 3960);

    GPlotSpec sine_spec =
        scatterOf("Sine and cosine functions, plotted through TGraph", "x", "sin(x) vs. cos(x)");
    sine_spec.markers.push_back(starAt(std::numbers::pi / 2., 1., std::nullopt, "maximum"));
    const SeriesId sine = log.declareSeries(sine_spec);
    const SeriesId cosine_over_sine = log.overlaySeries(sine, scatterOf(""));
    const SeriesId cosine =
        log.declareSeries(scatterOf("A cosine function, plotted through TGraph", "x", "cos(x)"));
    for(std::size_t i = 0; i < 1000; i++) {
        double const x = 2 * std::numbers::pi * static_cast<double>(i) / 1000. - std::numbers::pi;
        log.append(sine, x, std::sin(x));
        log.append(cosine, x, std::cos(x));
        log.append(cosine_over_sine, x, std::cos(x));
    }

    GPlotSpec sine_function = specOf(PlotKind::FUNCTION_1D, "A sine function, plotted through TF1");
    sine_function.function = "sin(x)";
    sine_function.range_x = min_max_x;
    sine_function.y_label = "sin(x)";
    log.declareSeries(sine_function);

    GPlotSpec cosine_function =
        specOf(PlotKind::FUNCTION_1D, "A cosine function, plotted through TF1");
    cosine_function.function = "cos(x)";
    cosine_function.range_x = min_max_x;
    cosine_function.y_label = "cos(x)";
    log.declareSeries(cosine_function);

    GPlotSpec schwefel = specOf(PlotKind::FUNCTION_2D, "The Schwefel function");
    schwefel.function = "-0.5*(x*sin(sqrt(abs(x))) + y*sin(sqrt(abs(y))))";
    schwefel.range_x = min_max_x;
    schwefel.range_y = min_max_y;
    schwefel.z_label = "Schwefel function";
    schwefel.drawing_args = "surf1";
    log.declareSeries(schwefel);

    GPlotSpec noisy_parabola = specOf(PlotKind::FUNCTION_2D, "The noisy parabola");
    noisy_parabola.function = "(cos(x^2+y^2) + 2)*(x^2+y^2)";
    noisy_parabola.range_x = min_max_x;
    noisy_parabola.range_y = min_max_y;
    noisy_parabola.z_label = "Noisy parabola";
    noisy_parabola.drawing_args = "surf1";
    log.declareSeries(noisy_parabola);

    // The floor projection's legend is placed in a corner: its labels are longer than the box is
    // wide at the fixed text size of a placed legend, so ROOT must draw them smaller.
    const SeriesId floor_projection =
        declareProjectedSurface(log, SurfaceProjection::FLOOR, "a surface, its map on the floor");
    log.spec(floor_projection).legend = LegendPosition::TOP_LEFT;
    declareProjectedSurface(log, SurfaceProjection::CEILING, "a surface, its map on the ceiling");
    declareDecades(log, "a power law with logarithmic axes");

    // Labels too long for a legend: on a 3-d pad with a palette, where the band may grow only to
    // the palette, and in a 2-d corner, where even the grown box is too narrow for the label.
    declareProjectedSurface(
        log,
        SurfaceProjection::FLOOR,
        "a surface",
        "a path whose label is far too long for the band at the top left of the pad"
    );
    const SeriesId power = declareDecades(
        log,
        "a power law whose label is longer than any legend box can be, so that it has to be "
        "shortened at its end, marked with three dots"
    );
    log.spec(power).legend = LegendPosition::TOP_LEFT;

    // Two labelled 4-d graphs of different ranges in one pad: one frame for both, a marker sample
    // for each.
    const SeriesId cloud = log.declareSeries(specOf(PlotKind::GRAPH_4D, "a cloud"));
    const SeriesId other =
        log.overlaySeries(cloud, specOf(PlotKind::GRAPH_4D, "another cloud, further out"));
    for(int i = 0; i < 20; ++i) {
        const double t = static_cast<double>(i) / 19.;
        log.append(cloud, t, t * t, 1. - t, t);
        log.append(other, 1. + t, -t, 2. * t, 1. - t);
    }

    // Points that fill the whole frame and a curve along their bottom: no corner is free, so the
    // legend gets a band of its own below them.
    GPlotSpec everywhere_spec = specOf(PlotKind::GRAPH_2D, "points everywhere");
    everywhere_spec.plot_mode = GraphPlotMode::SCATTER;
    everywhere_spec.legend = LegendPosition::BOTTOM_RIGHT;
    everywhere_spec.legend_room = true;
    const SeriesId everywhere = log.declareSeries(everywhere_spec);
    const SeriesId bottom =
        log.overlaySeries(everywhere, specOf(PlotKind::GRAPH_2D, "a curve along the bottom"));
    for(int i = 0; i <= 20; ++i) {
        for(int j = 0; j <= 10; ++j) {
            log.append(everywhere, i, 1. + j);
        }
        log.append(bottom, i, 1.);
    }

    // A 3-d pad of nine labelled series: the band shows six at its second, smaller text size and
    // sums up the other three in its last row.
    GPlotSpec crowd_spec = specOf(PlotKind::GRAPH_3D, "series 1");
    crowd_spec.markers.push_back(starAt(0., 0., 0., "start"));
    const SeriesId crowd = log.declareSeries(crowd_spec);
    for(int i = 0; i < 9; ++i) {
        const SeriesId member =
            i == 0 ? crowd
                   : log.overlaySeries(
                         crowd,
                         specOf(PlotKind::GRAPH_3D, "series " + std::to_string(i + 1))
                     );
        for(int k = 0; k < 5; ++k) {
            log.append(member, 0.1 * k, 0.1 * i, 0.05 * (i + k));
        }
    }
    declareOwnColours(log, "ROOT");
    declareHardCases(log, "ROOT");
    declareOverlaidHistograms(log, "ROOT");

    // A function laid over one of smaller values and a shorter range
    GPlotSpec parabola = specOf(PlotKind::FUNCTION_1D, "a parabola");
    parabola.function = "x*x";
    parabola.range_x = std::make_tuple(-1., 1.);
    const SeriesId small = log.declareSeries(parabola);
    parabola.name = "a wider one";
    parabola.function = "10*x*x+5";
    parabola.range_x = std::make_tuple(-3., 3.);
    log.overlaySeries(small, parabola);

    appendUndrawable(log);
    log.writeToFile("result.C");
}

/**
 * The graphs gnuplot draws -> result.gp.
 */
void writeGnuplotFigure() {
    GDataLog log("Graphs through gnuplot", 2, 7);
    const SeriesId cosine = declareSineCosineHelix(log, "gnuplot");
    declareProjectedSurface(
        log,
        SurfaceProjection::FLOOR,
        "a surface, its map on the floor, gnuplot"
    );
    declareProjectedSurface(
        log,
        SurfaceProjection::CEILING,
        "a surface, its map on the ceiling, gnuplot"
    );
    // A pad with logarithmic axes, and a linear one after it: the scale must not carry over.
    declareDecades(log, "a power law with logarithmic axes, gnuplot");
    const SeriesId cosine_alone = log.declareSeries(log.spec(cosine));
    for(const auto &row : log.rows(cosine)) {
        log.append(cosine_alone, row);
    }
    declareOwnColours(log, "gnuplot");
    declareHardCases(log, "gnuplot");
    appendUndrawable(log);
    log.writeToFile("result.gp", PlotBackend::GNUPLOT);
}

/**
 * The graphs and histograms matplotlib draws -> result.py.
 */
void writeMatplotlibFigure() {
    GDataLog log("Graphs and histograms through matplotlib", 2, 9);
    declareSineCosineHelix(log, "matplotlib");
    declareHistograms(log, "matplotlib");
    declareProjectedSurface(
        log,
        SurfaceProjection::FLOOR,
        "a surface, its map on the floor, matplotlib"
    );
    declareDecades(log, "a power law with logarithmic axes, matplotlib");
    declareOwnColours(log, "matplotlib");
    declareHardCases(log, "matplotlib");
    declareOverlaidHistograms(log, "matplotlib");
    appendUndrawable(log);
    log.writeToFile("result.py", PlotBackend::MATPLOTLIB);
}

/**
 * The graphs and histograms Octave draws, with base functions of Octave and MATLAB only ->
 * result.m.
 */
void writeOctaveFigure() {
    GDataLog log("Graphs and histograms through Octave", 2, 10);
    declareSineCosineHelix(log, "octave");
    declareHistograms(log, "octave");
    declareProjectedSurface(
        log,
        SurfaceProjection::CEILING,
        "a surface, its map on the ceiling, Octave"
    );
    declareDecades(log, "a power law with logarithmic axes, Octave");
    // A labelled map without its surface under unlabelled points: the map is the legend's only
    // entry, a filled sample, which must reach Octave's key.
    const SeriesId map =
        declareProjectedSurface(log, SurfaceProjection::FLOOR, "a map, Octave", "");
    log.spec(map).surface = false;
    declareOwnColours(log, "Octave");
    // Three points: their w values must not reach Octave as one RGB colour
    const SeriesId three = log.declareSeries(specOf(PlotKind::GRAPH_4D, "three points, Octave"));
    for(int i = 0; i < 3; ++i) {
        log.append(three, i, i, i, 7. + i);
    }
    declareHardCases(log, "Octave");
    declareOverlaidHistograms(log, "Octave");
    appendUndrawable(log);
    log.writeToFile("result.m", PlotBackend::OCTAVE);
}

/**
 * The data exports: the raw series data (NOT a rendered plot) as a human-inspectable CSV and as a
 * binary numpy .npz, with deterministic values, so that the validity drivers can read them back
 * exactly.
 */
// NOLINTNEXTLINE(readability-function-size) -- one series of every kind the external renderer reads
void writeDataExports() {
    // The first series (the "data graph") holds exactly representable values and two that need 17
    // significant digits; the driver asserts that series_0's shape and its values round-trip
    // bit-exactly through numpy.load() and the CSV.
    dataLog("Series data (CSV)").writeToFile("result_data.csv", PlotBackend::CSV);
    dataLog("Series data (NPZ)").writeToFile("result_data.npz", PlotBackend::NPZ);

    // A CSV export whose names hold a quote, a backslash and text that looks like key=value pairs,
    // column names with a comma, a line break or nothing, and a histogram of seven bins ->
    // result_data_names.csv; the render validity test reads them back.
    {
        GDataLog log(R"(a "canvas" c_x_div=7)", 1, 4);
        GPlotSpec fit_spec = specOf(PlotKind::GRAPH_2D, R"(fit "A" pad=3 of \5)");
        fit_spec.columns = {"time, in s", "y"};
        fillDataGraph(log, log.declareSeries(fit_spec));
        // A histogram with a bin count other than the renderer's default of 10
        GPlotSpec binned_spec = specOf(PlotKind::HIST_1D, "seven bins");
        binned_spec.n_bins_x = 7;
        binned_spec.range_x = std::make_tuple(0., 7.);
        const SeriesId binned = log.declareSeries(binned_spec);
        for(std::size_t i = 0; i < 7; i++) {
            log.append(binned, std::vector<double>{static_cast<double>(i) + 0.5});
        }
        // An only column without a name, and a name that holds a line break
        GPlotSpec unnamed_spec = specOf(PlotKind::HIST_1D, "unnamed");
        unnamed_spec.columns = {""};
        const SeriesId unnamed = log.declareSeries(unnamed_spec);
        GPlotSpec broken_spec = specOf(PlotKind::GRAPH_2D, "broken");
        broken_spec.columns = {"iteration\nnumber", " "};
        const SeriesId broken = log.declareSeries(broken_spec);
        for(int i = 1; i <= 3; ++i) {
            log.append(unnamed, std::vector<double>{static_cast<double>(i)});
            log.append(broken, i, 2. * i);
        }
        log.writeToFile("result_data_names.csv", PlotBackend::CSV);
    }

    // A COMPREHENSIVE data export (result_data_full.npz) covering every kind the external renderer
    // (scripts/gem_plot_render.py) understands -- GRAPH_2D (+ an overlay sharing the pad),
    // GRAPH_2D_ERR, GRAPH_3D, GRAPH_4D, HIST_1D, HIST_2D and HIST_1I -- laid out on a 3x3 canvas.
    // The render-validity ctest feeds this to the bundled Python tool, exercising the (data +
    // self-describing manifest) -> figure round-trip end to end.
    GDataLog log("Series data (render coverage)", 3, 3);
    const SeriesId g2d = log.declareSeries(specOf(PlotKind::GRAPH_2D, "g2d primary"));
    const SeriesId g2d_overlay = log.overlaySeries(g2d, specOf(PlotKind::GRAPH_2D, "g2d overlay"));
    for(std::size_t i = 0; i < 6; i++) {
        const auto x = static_cast<double>(i);
        log.append(g2d, x, x * x);
        log.append(g2d_overlay, x, 2.0 * x);
    }

    const SeriesId g2ed = log.declareSeries(specOf(PlotKind::GRAPH_2D_ERR, "g2ed"));
    for(std::size_t i = 0; i < 6; i++) {
        const auto x = static_cast<double>(i);
        log.append(g2ed, x, 0.1, x * 0.5, 0.2);
    }

    const SeriesId g3d = log.declareSeries(specOf(PlotKind::GRAPH_3D, "g3d"));
    for(std::size_t i = 0; i < 20; i++) {
        const double t = static_cast<double>(i) * 0.5;
        log.append(g3d, std::sin(t), std::cos(t), t);
    }

    const SeriesId g4d = log.declareSeries(specOf(PlotKind::GRAPH_4D, "g4d"));
    for(std::size_t i = 0; i < 20; i++) {
        const double t = static_cast<double>(i) * 0.5;
        log.append(g4d, std::sin(t), std::cos(t), t, t * t);
    }

    GPlotSpec h1d_spec = specOf(PlotKind::HIST_1D, "h1d");
    h1d_spec.n_bins_x = 15;
    h1d_spec.range_x = std::make_tuple(-4., 4.);
    const SeriesId h1d = log.declareSeries(h1d_spec);
    GPlotSpec h2d_spec = specOf(PlotKind::HIST_2D, "h2d");
    h2d_spec.n_bins_x = 15;
    h2d_spec.n_bins_y = 15;
    h2d_spec.range_x = std::make_tuple(-4., 4.);
    h2d_spec.range_y = std::make_tuple(-4., 4.);
    const SeriesId h2d = log.declareSeries(h2d_spec);
    for(std::size_t i = 0; i < 64; i++) {
        const double v = std::sin(static_cast<double>(i)) * 3.0;
        const double w = std::cos(static_cast<double>(i)) * 3.0;
        log.append(h1d, std::vector<double>{v});
        log.append(h2d, v, w);
    }

    // An INTEGER histogram: its samples export with their TRUE int32 dtype (the .npz member is a
    // real numpy int32 array). The known values 0,0,1,1,1,2,...,9 let the data-validity harness
    // assert the int32 round-trip bit-exactly.
    GPlotSpec h1i_spec = specOf(PlotKind::HIST_1I, "h1i");
    h1i_spec.n_bins_x = 10;
    h1i_spec.range_x = std::make_tuple(0., 10.);
    const SeriesId h1i = log.declareSeries(h1i_spec);
    for(std::int32_t value = 0; value < 10; value++) {
        for(std::int32_t rep = 0; rep <= value; rep++) {
            log.append(h1i, std::vector<double>{static_cast<double>(value)}); // (value+1) times
        }
    }

    // Logarithmic axes and two overlaid graphs: the manifest has to carry both to the renderer.
    declareDecades(log, "a power law with logarithmic axes, data export");
    appendUndrawable(log);
    log.writeToFile("result_data_full.npz", PlotBackend::NPZ);
}

} // anonymous namespace

/******************************************************************************/
/**
 * Writes one figure per backend and the data exports into the current directory; the validity
 * drivers (Run*Validity.cmake) hand them to the real tools.
 */
int main(int /*argc*/, char *const * /*argv*/) {
    writeRootFigure();
    writeGnuplotFigure();
    writeMatplotlibFigure();
    writeOctaveFigure();
    writeDataExports();
}
