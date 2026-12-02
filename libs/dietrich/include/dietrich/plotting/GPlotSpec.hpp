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

#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json/array.hpp>
#include <boost/json/object.hpp>

#include "common/GJsonIO.hpp"               // prettyPrintJson()
#include "dietrich/plotting/GPlotEnums.hpp" // graphPlotMode, surfaceProjection, legendPosition, gLineStyle

namespace Gem::Dietrich {

/******************************************************************************/
/**
 * The kind of plot a plotter represents. Each plotter REPORTS its kind as a value,
 * so that the data-only backend's manifest (CSV/.npz) can fully describe each plot
 * for an external renderer without deriving it from the plotter's class (GGraph2D
 * vs. GHistogram2D ...).
 */
// NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
enum class plotKind {
    graph_2d,     ///< a 2-d (x, y) graph (GGraph2D)
    graph_2d_err, ///< a 2-d graph with x/y error bars (GGraph2ED)
    graph_3d,     ///< a 3-d (x, y, z) graph (GGraph3D)
    graph_4d,     ///< a 4-d (x, y, z, w) graph (GGraph4D)
    hist_1d,      ///< a 1-d histogram of double samples (GHistogram1D)
    hist_1i,      ///< a 1-d histogram of integer samples (GHistogram1I)
    hist_2d,      ///< a 2-d histogram (GHistogram2D)
    function_1d,  ///< a sampled 1-d function plot (GFunctionPlotter1D)
    function_2d   ///< a sampled 2-d function plot (GFunctionPlotter2D)
};
// NOLINTEND(readability-identifier-naming)

} /* namespace Gem::Dietrich */

namespace Gem::Common {
/** @brief The stable names of the plot kinds, used in the manifest JSON and the CSV section
 *  header (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::plotKind> =
    std::to_array<std::pair<Gem::Dietrich::plotKind, std::string_view>>(
        {{Gem::Dietrich::plotKind::graph_2d, "graph_2d"},
         {Gem::Dietrich::plotKind::graph_2d_err, "graph_2d_err"},
         {Gem::Dietrich::plotKind::graph_3d, "graph_3d"},
         {Gem::Dietrich::plotKind::graph_4d, "graph_4d"},
         {Gem::Dietrich::plotKind::hist_1d, "hist_1d"},
         {Gem::Dietrich::plotKind::hist_1i, "hist_1i"},
         {Gem::Dietrich::plotKind::hist_2d, "hist_2d"},
         {Gem::Dietrich::plotKind::function_1d, "function_1d"},
         {Gem::Dietrich::plotKind::function_2d, "function_2d"}}
    );
} /* namespace Gem::Common */

namespace Gem::Dietrich {

/******************************************************************************/
/**
 * Derives the DEFAULT semantic role for a plot kind. The role is a free-form string
 * (deliberately not a second enum) so that a user can set a richer intent; by default
 * it is derived from the kind.
 *
 * @param k The plot kind whose default role is requested
 * @return The default role string (e.g. "xy", "distribution", "function")
 */
[[nodiscard]] inline std::string_view defaultRole(plotKind k) {
    switch(k) {
    case plotKind::graph_2d:
        return "xy";
    case plotKind::graph_2d_err:
        return "xy_err";
    case plotKind::graph_3d:
        return "xyz";
    case plotKind::graph_4d:
        return "xyzw";
    case plotKind::hist_1d:
    case plotKind::hist_1i:
        return "distribution";
    case plotKind::hist_2d:
        return "distribution_2d";
    case plotKind::function_1d:
    case plotKind::function_2d:
        return "function";
    }
    return "unknown";
}

/******************************************************************************/
/**
 * A first-class, serializable VALUE describing the CHOICE a plotter makes: what kind
 * of plot it is, its semantic role, its labels, its drawing arguments and its column
 * (axis) names. For histograms it also carries the per-axis bin counts and ranges, for a
 * function its formula, range and sampling, and for a 4-d graph its markers: what a backend
 * needs to draw the plot from the spec and the plotter's data columns. It is a pure
 * report derived from a plotter's existing state -- it carries no plotter and adds no
 * stored member to the plotters; see GBasePlotter::plotSpec().
 */
struct GPlotSpec {
    plotKind kind = plotKind::graph_2d; ///< what kind of plot this is

    std::string role; ///< semantic intent; defaults from kind (see defaultRole())

    std::string name; ///< the plot label

    std::string x_label; ///< the x-axis label
    std::string y_label; ///< the y-axis label
    std::string z_label; ///< the z-axis label

    bool x_log = false; ///< whether the x-axis is logarithmic
    bool y_log = false; ///< whether the y-axis is logarithmic

    std::string drawing_args; ///< the plotter's drawing arguments

    std::vector<std::string> columns; ///< axis/column names, e.g. {"x","y"} or {"x","ex","y","ey"}

    std::optional<std::size_t>
        n_bins_x; ///< histograms: the number of x-bins; functions: the number of points sampled along
                  ///< x; 3-d graphs: the x-nodes of the interpolated surface
    std::optional<std::size_t>
        n_bins_y; ///< 2-d histograms: the number of y-bins; 2-d functions: the points sampled along
                  ///< y; 3-d graphs: the y-nodes of the interpolated surface

    std::optional<std::tuple<double, double>> range_x; ///< histograms: a fixed (min,max) x range
                                                       ///< (absent: from the data); functions: the
                                                       ///< x range they are drawn over
    std::optional<std::tuple<double, double>>
        range_y; ///< 2-d histograms: a fixed (min,max) y range; 2-d functions: the y range drawn

    std::string function; ///< functions only: the formula, in ROOT's TF1 / TF2 syntax

    std::optional<std::tuple<double, double>>
        marker_size; ///< 4-d graphs: the smallest and the largest marker (absent: the defaults)
    std::optional<bool> small_w_large_marker; ///< 4-d graphs: false gives a large w a large marker
                                              ///< (absent: a small w gets a large one)
    std::optional<std::size_t> n_best;        ///< 4-d graphs: only the n points of best w are drawn
                                              ///< (absent or 0: all)

    std::optional<graphPlotMode>
        plot_mode; ///< scatter vs. curve (2-d graphs; for a 3-d graph CURVE adds a line)

    std::optional<surfaceProjection>
        projection; ///< 3-d graphs only: draw a surface with its colour map on the floor or ceiling

    std::optional<bool>
        surface; ///< projected 3-d graphs only: false draws the colour map alone, without the surface

    std::optional<bool>
        floor_shadow; ///< 3-d graphs only: true draws every point again, small and grey, on the floor

    std::string pad_title; ///< the title of the pad, apart from name (empty: name is the title)

    std::optional<legendPosition>
        legend; ///< where the pad's legend lies (absent: the backend's choice)

    std::optional<std::uint32_t>
        line_width; ///< 2-d graphs: the width of the line (absent: default)

    std::optional<gLineStyle> line_style; ///< 2-d graphs and 1-d functions: the style of the line
                                          ///< (absent: straight, a solid line)

    std::optional<bool>
        arrows; ///< 2-d graphs: true joins consecutive points by arrows (ROOT alone draws them)

    std::optional<bool>
        legend_room; ///< true: the frame leaves the legend a band of its own (GBasePlotter::setLegendRoom())

    /***************************************************************************/
    /** @brief Default constructor (kind=graph_2d, role defaulted from it) */
    GPlotSpec()
      : role(defaultRole(kind)) { /* nothing */
    }

    /**
     * @brief Constructs a spec for the given kind, defaulting the role from it.
     * @param k The plot kind this spec describes
     */
    explicit GPlotSpec(plotKind k)
      : kind(k)
      , role(defaultRole(k)) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Describes this spec as a JSON object.
     *
     * The member order is stable (kind, role, name, labels, axis scales, drawing_args, columns,
     * bins, ranges, then the settings of a function, a 4-d graph, a 3-d graph, a pad and a line),
     * so the output is deterministic. A setting that is absent, or at its rule (a linear axis, no
     * arrows, no legend room), is left out, so the object of a plot that does not use a setting does
     * not mention it.
     *
     * @return A JSON object describing this plot spec
     */
    // NOLINTNEXTLINE(readability-function-size) -- one member per setting, in the fixed order the comment above states
    [[nodiscard]] boost::json::object toJsonObject() const {
        boost::json::object out;
        out["kind"] = Gem::Common::enumName(kind);
        out["role"] = role;
        out["name"] = name;
        out["x_label"] = x_label;
        out["y_label"] = y_label;
        out["z_label"] = z_label;
        if(x_log) {
            out["x_log"] = true;
        }
        if(y_log) {
            out["y_log"] = true;
        }
        out["drawing_args"] = drawing_args;
        boost::json::array column_names;
        for(const auto &column : columns) {
            column_names.emplace_back(column);
        }
        out["columns"] = std::move(column_names);
        if(n_bins_x.has_value()) {
            out["n_bins_x"] = *n_bins_x;
        }
        if(n_bins_y.has_value()) {
            out["n_bins_y"] = *n_bins_y;
        }
        if(range_x.has_value()) {
            out["range_x"] = boost::json::array{std::get<0>(*range_x), std::get<1>(*range_x)};
        }
        if(range_y.has_value()) {
            out["range_y"] = boost::json::array{std::get<0>(*range_y), std::get<1>(*range_y)};
        }
        if(not function.empty()) {
            out["function"] = function;
        }
        if(marker_size.has_value()) {
            out["marker_size"] =
                boost::json::array{std::get<0>(*marker_size), std::get<1>(*marker_size)};
        }
        if(small_w_large_marker.has_value()) {
            out["small_w_large_marker"] = *small_w_large_marker;
        }
        if(n_best.has_value()) {
            out["n_best"] = *n_best;
        }
        if(plot_mode.has_value()) {
            out["plot_mode"] = Gem::Common::enumName(*plot_mode);
        }
        if(projection.has_value()) {
            out["projection"] = Gem::Common::enumName(*projection);
        }
        if(surface.has_value()) {
            out["surface"] = *surface;
        }
        if(floor_shadow.has_value()) {
            out["floor_shadow"] = *floor_shadow;
        }
        if(not pad_title.empty()) {
            out["pad_title"] = pad_title;
        }
        if(legend.has_value()) {
            out["legend"] = Gem::Common::enumName(*legend);
        }
        if(line_width.has_value()) {
            out["line_width"] = *line_width;
        }
        if(line_style.has_value()) {
            out["line_style"] = Gem::Common::enumName(*line_style);
        }
        if(arrows.value_or(false)) {
            out["arrows"] = true;
        }
        if(legend_room.value_or(false)) {
            out["legend_room"] = true;
        }
        return out;
    }

    /***************************************************************************/
    /**
     * @brief Serializes this spec as JSON text: toJsonObject(), indented as
     * Gem::Common::prettyPrintJson() writes it (numbers in full precision, strings escaped).
     *
     * @return A JSON object string describing this plot spec
     */
    [[nodiscard]] std::string toJson() const {
        return Gem::Common::prettyPrintJson(toJsonObject());
    }
};

/******************************************************************************/
/**
 * What the sample of a legend entry shows, so that it looks like its series: a line, markers,
 * both, a box filled (or outlined) as the series' bars are, or a box in the middle colour of the
 * colour map a surface, a map or a 2-d histogram is drawn with.
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class legendSample {
    LINE,            ///< a line (a curve, a function)
    MARKER,          ///< markers alone (points, a scatter plot)
    LINE_AND_MARKER, ///< a line through markers
    FILL,            ///< a box with the series' own fill and outline (the bars of a histogram)
    COLOUR_MAP       ///< a box in the middle colour of the colour map (a surface, a map)
};

} /* namespace Gem::Dietrich */

namespace Gem::Common {
/** @brief The stable names of the legend samples, as the data export's manifest carries them
 *  (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::legendSample> =
    std::to_array<std::pair<Gem::Dietrich::legendSample, std::string_view>>(
        {{Gem::Dietrich::legendSample::LINE, "line"},
         {Gem::Dietrich::legendSample::MARKER, "marker"},
         {Gem::Dietrich::legendSample::LINE_AND_MARKER, "line_and_marker"},
         {Gem::Dietrich::legendSample::FILL, "fill"},
         {Gem::Dietrich::legendSample::COLOUR_MAP, "colour_map"}}
    );
} /* namespace Gem::Common */

namespace Gem::Dietrich {

/**
 * One entry of a pad's legend, as every backend draws it (GBasePlotter::legendEntries()).
 */
struct GLegendEntry {
    std::size_t series =
        0; ///< the series it names: 0 the pad's primary plotter, k its k-th secondary plotter
    std::string label;                        ///< the text: the series' plot label
    legendSample sample = legendSample::LINE; ///< what the sample shows (legendSampleOf())
    std::uint32_t line_width =
        0; ///< the width of the series' line, which a line sample takes (0: the backend's default)
    gLineStyle line_style =
        gLineStyle::straight; ///< the style of the series' line, which a line sample takes
};

/**
 * @param label A plot label
 * @return true if the label names something: it has a character other than white space. A label
 *         of white space only is no label.
 */
[[nodiscard]] inline bool isLegendLabel(std::string_view label) {
    return std::ranges::any_of(label, [](unsigned char c) { return std::isspace(c) == 0; });
}

/**
 * How a series is drawn, resolved once from its plot spec (drawStyleOf()). Every backend takes both
 * its drawing of the series and the series' legend sample from it, so that a sample cannot show
 * what is not drawn; ROOT's draw option of a 2-d graph is made from it as well.
 */
struct GDrawStyle {
    bool line = false;       ///< a line through the points (a curve, a function)
    bool markers = false;    ///< a marker at every point
    bool error_bars = false; ///< error bars at the points (a 2-d graph with errors)
    bool fill = false; ///< bars or boxes in the series' own colours (a 1-d histogram, ROOT's BOX)
    bool colour_map = false;      ///< a surface or map coloured by the palette
    bool arrows = false;          ///< arrows between consecutive points (ROOT alone draws them)
    std::uint32_t line_width = 0; ///< the width of the line (0: the backend's default)
    gLineStyle line_style = gLineStyle::straight; ///< the style of the line
};

/**
 * The one decision of how a series is drawn, for every plotter type, from its kind, its plot mode
 * (scatter or curve), its arrows, its projection, its line width and style, and its drawing
 * arguments where it has its own -- ROOT's draw options, which the plotters report in their spec
 * also where they choose them themselves (a 2-d histogram's set2DOpt()): "L"/"C" draw a line,
 * "P"/"*" markers, "B"/"F" a fill, "E" error bars, "SURF", "COL", "CONT", "LEGO", "TRI" a colour
 * map, "BOX" boxes, "SCAT" points, "LINE" a 3-d line.
 *
 * - a 2-d graph: markers for a scatter plot (and where arrows join the points), a line through
 *   markers for a curve; a graph with errors adds its error bars;
 * - a 3-d graph: the colour map for a projected surface, markers for points, a line through
 *   markers for a curve;
 * - a 4-d graph: markers;
 * - a 1-d histogram: its bars, or markers with error bars for "P" / "E";
 * - a 2-d histogram: the colour map (ROOT's default, COL), boxes for "BOX", points for "SCAT",
 *   "ARR" and "TEXT";
 *   a 2-d function: the colour map;
 * - a 1-d function: a line.
 *
 * The line of a 2-d graph and of a 1-d function takes the spec's line style; every other line
 * is solid.
 *
 * @param spec The series' plot spec (GBasePlotter::plotSpec())
 * @return How the series is drawn
 */
// NOLINTNEXTLINE(readability-function-size) -- one decision per kind of plot, read top to bottom; each case is a few lines
[[nodiscard]] inline GDrawStyle drawStyleOf(const GPlotSpec &spec) {
    std::string args;
    for(char const c : spec.drawing_args) {
        args += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    for(auto at = args.find("SAME"); at != std::string::npos; at = args.find("SAME")) {
        args.erase(at, 4); // "same" places a series in a pad; it does not say how it is drawn
    }
    const auto has = [&args](std::string_view token) { return args.contains(token); };
    const bool colour_map = has("SURF") or has("COL") or has("CONT") or has("LEGO") or has("TRI");
    const bool own_args = args.find_first_not_of(", ") != std::string::npos;
    const bool curve = spec.plot_mode.value_or(graphPlotMode::CURVE) == graphPlotMode::CURVE;

    GDrawStyle style;
    style.line_width = spec.line_width.value_or(0);
    switch(spec.kind) {
    case plotKind::graph_2d:
    case plotKind::graph_2d_err: {
        style.error_bars = spec.kind == plotKind::graph_2d_err;
        if(own_args) {
            style.fill = has("B") or has("F");
            style.line = has("L") or has("C");
            style.markers = has("P") or has("*");
            if(not(style.fill or style.line or style.markers)) {
                style.line = true; // ROOT joins the points of a graph without an option by a line
            }
        }
        else {
            style.arrows = spec.arrows.value_or(false);
            style.markers = true;
            style.line = curve and not style.arrows; // arrows join the points instead
        }
    } break;
    case plotKind::graph_3d: {
        if(spec.projection.value_or(surfaceProjection::NONE) != surfaceProjection::NONE or
           colour_map) {
            style.colour_map = true;
        }
        else if(own_args) {
            style.line = has("LINE");
            style.markers = has("P") or not style.line;
        }
        else {
            style.markers = true;
            style.line = spec.plot_mode == graphPlotMode::CURVE;
        }
    } break;
    case plotKind::graph_4d:
        style.markers = true;
        break;
    case plotKind::hist_1d:
    case plotKind::hist_1i:
        if(has("P") or has("E")) {
            style.markers = true;
            style.error_bars = has("E");
        }
        else {
            style.fill = true;
        }
        break;
    case plotKind::hist_2d:
        if(has("BOX")) {
            style.fill = true;
        }
        else if(has("SCAT") or has("ARR") or has("TEXT")) {
            style.markers = true; // points (or arrows, numbers) where the entries lie
        }
        else {
            style.colour_map = true; // ROOT's default for a 2-d histogram is COL
        }
        break;
    case plotKind::function_2d:
        style.colour_map = true;
        break;
    case plotKind::function_1d:
        style.markers = has("P");
        style.line = not style.markers;
        break;
    }
    // A line style dashes the line of a 2-d graph or a 1-d function; the line through the points
    // of a 3-d graph stays solid.
    const bool two_d_line = spec.kind == plotKind::graph_2d or
                            spec.kind == plotKind::graph_2d_err or
                            spec.kind == plotKind::function_1d;
    if(style.line and two_d_line) {
        style.line_style = spec.line_style.value_or(gLineStyle::straight);
    }
    return style;
}

/**
 * What a series' legend sample shows, from how the series is drawn (drawStyleOf()): the colour map,
 * the fill, a line through markers, a line, or markers (also for error bars alone).
 *
 * @param style How the series is drawn
 * @return What its legend sample shows
 */
[[nodiscard]] inline legendSample legendSampleOf(const GDrawStyle &style) {
    if(style.colour_map) {
        return legendSample::COLOUR_MAP;
    }
    if(style.fill) {
        return legendSample::FILL;
    }
    if(style.line and style.markers) {
        return legendSample::LINE_AND_MARKER;
    }
    return style.line ? legendSample::LINE : legendSample::MARKER;
}

/******************************************************************************/
/**
 * The box a legend placed in a corner takes in a ROOT pad, in coordinates of the pad (0 to 1,
 * inside ROOT's default margins of a tenth), sized to its number of entries. A program that
 * wants to know whether a corner is free of its data can compare its data with it.
 *
 * @param position The place (AUTO has no box of its own; it gets the lower right's)
 * @param n_series The number of entries
 * @return x1, y1, x2, y2
 */
[[nodiscard]] inline std::tuple<double, double, double, double>
legendBox(legendPosition position, std::size_t n_series) {
    constexpr double WIDTH = 0.32;
    constexpr double ENTRY_HEIGHT = 0.065;
    constexpr double PADDING = 0.03;
    const double height =
        (ENTRY_HEIGHT * static_cast<double>(n_series == 0 ? 1 : n_series)) + PADDING;
    const bool left =
        position == legendPosition::TOP_LEFT or position == legendPosition::BOTTOM_LEFT;
    const bool top = position == legendPosition::TOP_LEFT or position == legendPosition::TOP_RIGHT;
    const double x1 = left ? 0.12 : 0.88 - WIDTH;
    double y1 = top ? 0.88 - height : 0.13;
    if(position == legendPosition::CENTER_RIGHT) {
        y1 = 0.5 - (height / 2.);
    }
    return {x1, y1, x1 + WIDTH, y1 + height};
}

/******************************************************************************/
/**
 * The text size of the canvas label, the title of a ROOT figure, relative to the height of its box.
 * ROOT's own choice for a label (no size set) follows the height of the label's letters, so a label
 * without descenders (g, j, p, q, y) came out smaller than one with them; with this size every label
 * has one size. A label too wide for its box at this size is drawn smaller.
 */
constexpr double CANVASLABELTEXTSIZE = 0.75;
/** The text size of a legend placed in a corner, relative to the pad's height (ROOT) */
constexpr double LEGENDTEXTSIZE = 0.045;
/**
 * The smallest text size of a legend with a box of its own (ROOT): ROOT's default size of axis
 * labels, relative to the pad's height. A legend whose widest label does not fit its box at this
 * size gets a wider box rather than smaller text.
 */
constexpr double LEGENDMINTEXTSIZE = 0.035;
/**
 * The second, lower floor of a legend's text size (ROOT): the rows of a crowded band of a 3-d pad
 * (six or seven entries, see legendBox3D()) share its height at this size, and no legend's text
 * gets smaller.
 */
constexpr double LEGENDCROWDEDTEXTSIZE = 0.025;

/******************************************************************************/
/**
 * The box of the legend of a 3-d pad whose legend position is AUTO, in ROOT: the band at the top
 * left of the pad, left of and below the pad's title and above the back-left top edge of the 3-d
 * box and the top of the z axis, where ROOT's default 3-d view draws neither data nor an axis nor
 * the colour palette. ROOT's own placement (TPad::PlaceBox) knows only the pad's 2-d grid and put
 * the legend over the front-left axis and its labels. The box reaches from the top of that band
 * downwards, one entry height per entry, and a few entries fill it.
 *
 * @param n_series The number of entries
 * @return x1, y1, x2, y2 in coordinates of the pad (0 to 1)
 */
[[nodiscard]] inline std::tuple<double, double, double, double> legendBox3D(std::size_t n_series) {
    constexpr double X1 = 0.01;
    constexpr double X2 = 0.35;
    constexpr double TOP = 0.92;
    constexpr double ENTRY_HEIGHT = 0.04;
    constexpr double PADDING = 0.02;
    constexpr double BOTTOM = 0.70; // the lowest the band reaches: five entries
    const double height =
        (ENTRY_HEIGHT * static_cast<double>(n_series == 0 ? 1 : n_series)) + PADDING;
    return {X1, std::max(BOTTOM, TOP - height), X2, TOP};
}

/**
 * The place of a 2-d pad's legend that covers the least of its data: of the boxes legendBox() gives
 * the lower right, the middle of the right side, the top left, the lower left and the top right
 * (in this order of preference), the one that covers the least of the data: every point of a cloud
 * and every vertex of a curve counts one, and a straight segment of a curve that crosses the box
 * without a vertex inside counts one too (it is sampled along its length), so that a curve is
 * never cheaper to cover than a cloud; the data are placed in the pad
 * as ROOT frames them (the range of the data widened by a twentieth on each side, by a factor of
 * 1.1 on a logarithmic axis, inside margins of a tenth). It is the freest corner, not a free one:
 * where every corner covers data, the legend covers the fewest. A box narrower than @p width is
 * judged at that width, grown away from its side of the pad as a legend grows for long labels
 * (at most to the frame).
 *
 * @param curves Series drawn with a line, each its points in drawing order
 * @param points Series drawn as markers alone, each its points
 * @param n_series The number of entries of the legend
 * @param x_log Whether the x axis is logarithmic
 * @param y_log Whether the y axis is logarithmic
 * @param width The width the box will take at least (0: legendBox()'s own)
 * @return The freest of the five places
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one computation: the lambdas share the pad's mapping and the samples of the series
[[nodiscard]] inline legendPosition freestLegendCorner(
    const std::vector<std::vector<std::pair<double, double>>> &curves,
    const std::vector<std::vector<std::pair<double, double>>> &points,
    std::size_t n_series,
    bool x_log = false,
    bool y_log = false,
    double width = 0.
) {
    const auto axis = [](double v, bool log) { return log ? std::log10(v) : v; };
    double x_lo = std::numeric_limits<double>::max();
    double x_hi = std::numeric_limits<double>::lowest();
    double y_lo = x_lo;
    double y_hi = x_hi;
    for(const auto *set : {&curves, &points}) {
        for(const auto &series : *set) {
            for(const auto &[x, y] : series) {
                if((x_log and x <= 0.) or (y_log and y <= 0.)) {
                    continue; // not shown on a logarithmic axis
                }
                x_lo = std::min(x_lo, axis(x, x_log));
                x_hi = std::max(x_hi, axis(x, x_log));
                y_lo = std::min(y_lo, axis(y, y_log));
                y_hi = std::max(y_hi, axis(y, y_log));
            }
        }
    }
    const auto to_pad = [](double v, double lo, double hi, bool log) {
        const double width = hi > lo ? hi - lo : 1.;
        const double widen = log ? std::log10(1.1) : 0.05 * width;
        return 0.1 + (0.8 * (v - (lo - widen)) / (width + (2. * widen)));
    };
    constexpr int SAMPLES = 200;
    // Every point of a cloud and every vertex of a curve counts one; a straight segment of a curve
    // that crosses a box without a vertex inside counts one as well (it is sampled along its length),
    // so that a curve is never cheaper to cover than a cloud of as many points.
    std::vector<std::pair<double, double>> vertices;
    std::vector<std::vector<std::pair<double, double>>>
        segments; // a segment's samples between its vertices
    // not(x <= 0.) rather than x > 0.: a NaN coordinate counts as shown, as on a linear axis.
    const auto shown = [&](double x, double y) {
        return (not x_log or not(x <= 0.)) and (not y_log or not(y <= 0.));
    };
    const auto in_pad = [&](double x, double y) {
        return std::pair{
            to_pad(axis(x, x_log), x_lo, x_hi, x_log),
            to_pad(axis(y, y_log), y_lo, y_hi, y_log)
        };
    };
    for(const auto *set : {&curves, &points}) {
        for(const auto &series : *set) {
            for(const auto &[x, y] : series) {
                if(shown(x, y)) {
                    vertices.push_back(in_pad(x, y));
                }
            }
        }
    }
    for(const auto &curve : curves) {
        for(std::size_t i = 0; i + 1 < curve.size(); i++) {
            std::vector<std::pair<double, double>> segment;
            for(int k = 1; k < SAMPLES; k++) {
                const double t = static_cast<double>(k) / SAMPLES;
                const double x = curve[i].first + (t * (curve[i + 1].first - curve[i].first));
                const double y = curve[i].second + (t * (curve[i + 1].second - curve[i].second));
                if(shown(x, y)) {
                    segment.push_back(in_pad(x, y));
                }
            }
            if(shown(curve[i].first, curve[i].second) and
               shown(curve[i + 1].first, curve[i + 1].second)) {
                segment.push_back(in_pad(curve[i].first, curve[i].second)); // the ends, to tell a
                segment.push_back(
                    in_pad(curve[i + 1].first, curve[i + 1].second)
                ); // crossing segment
            }
            segments.push_back(std::move(segment));
        }
    }
    legendPosition best = legendPosition::BOTTOM_RIGHT;
    double fewest = std::numeric_limits<double>::max();
    for(const auto corner :
        {legendPosition::BOTTOM_RIGHT,
         legendPosition::CENTER_RIGHT,
         legendPosition::TOP_LEFT,
         legendPosition::BOTTOM_LEFT,
         legendPosition::TOP_RIGHT}) {
        auto [x1, y1, x2, y2] = legendBox(corner, n_series);
        if(x2 - x1 <
           width) { // the box a long label grows, away from its side, at most to the frame
            const bool right = corner == legendPosition::TOP_RIGHT or
                               corner == legendPosition::BOTTOM_RIGHT or
                               corner == legendPosition::CENTER_RIGHT;
            if(right) {
                x1 = std::max(0.1, x2 - width);
            }
            else {
                x2 = std::min(0.9, x1 + width);
            }
        }
        const auto inside = [&](const std::pair<double, double> &p) {
            return p.first >= x1 and p.first <= x2 and p.second >= y1 and p.second <= y2;
        };
        auto covered = static_cast<double>(std::ranges::count_if(vertices, inside));
        for(const auto &segment : segments) {
            const bool ends_inside = segment.size() >= 2 and (inside(segment[segment.size() - 1]) or
                                                              inside(segment[segment.size() - 2]));
            if(not ends_inside and std::ranges::any_of(segment, inside)) {
                covered += 1.; // crosses the box without a vertex inside
            }
        }
        if(covered < fewest - 1e-12) {
            fewest = covered;
            best = corner;
        }
    }
    return best;
}

/** The most rows the band of a 3-d pad shows (legendBox3D()); more series are summed up in the last */
constexpr std::size_t LEGEND3DMAXROWS = 7;

/**
 * The text size of the band of a 3-d pad for its number of rows: LEGENDMINTEXTSIZE for up to five,
 * which fill the band to its bottom, and LEGENDCROWDEDTEXTSIZE for six or seven, which share it.
 *
 * @param n_rows The number of rows (at most LEGEND3DMAXROWS)
 * @return The text size, relative to the pad's height
 */
[[nodiscard]] inline double legendTextSize3D(std::size_t n_rows) {
    return n_rows <= 5 ? LEGENDMINTEXTSIZE : LEGENDCROWDEDTEXTSIZE;
}

/**
 * @param spec The plot spec of a pad's primary plotter
 * @return true if the pad is drawn as a 3-d box: a 3-d or 4-d graph, or a 2-d histogram or
 *         function drawn as a surface or lego plot
 */
[[nodiscard]] inline bool isThreeDimensional(const GPlotSpec &spec) {
    if(spec.kind == plotKind::graph_3d or spec.kind == plotKind::graph_4d) {
        return true;
    }
    if(spec.kind == plotKind::hist_2d or spec.kind == plotKind::function_2d) {
        std::string args;
        for(char const c : spec.drawing_args) {
            args += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return args.contains("SURF") or args.contains("LEGO") or args.contains("TRI");
    }
    return false;
}

/******************************************************************************/

} /* namespace Gem::Dietrich */
