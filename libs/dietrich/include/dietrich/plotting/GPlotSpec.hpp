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
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json/array.hpp>
#include <boost/json/object.hpp>

#include "common/GJsonIO.hpp"               // prettyPrintJson()
#include "dietrich/plotting/GPlotEnums.hpp" // Color, GraphPlotMode, SurfaceProjection, LegendPosition, LineStyle

namespace Gem::Dietrich {

/******************************************************************************/
/**
 * The kind of a plot. A data export's manifest (CSV/.npz) carries it, so that an external renderer
 * can draw each plot from its spec and its columns.
 */
enum class PlotKind {
    GRAPH_2D,     ///< a 2-d (x, y) graph
    GRAPH_2D_ERR, ///< a 2-d graph with x/y error bars
    GRAPH_3D,     ///< a 3-d (x, y, z) graph
    GRAPH_4D,     ///< a 4-d (x, y, z, w) graph
    HIST_1D,      ///< a 1-d histogram of double samples
    HIST_1I,      ///< a 1-d histogram of integer samples (each must fit an int32)
    HIST_2D,      ///< a 2-d histogram
    FUNCTION_1D,  ///< a sampled 1-d function plot
    FUNCTION_2D   ///< a sampled 2-d function plot
};

/**
 * @brief The stable names of the plot kinds, used in the manifest JSON and the CSV section
 * header
 */
constexpr auto gem_enum_names(PlotKind) {
    return std::to_array<std::pair<PlotKind, std::string_view>>(
        {{PlotKind::GRAPH_2D, "GRAPH_2D"},
         {PlotKind::GRAPH_2D_ERR, "GRAPH_2D_ERR"},
         {PlotKind::GRAPH_3D, "GRAPH_3D"},
         {PlotKind::GRAPH_4D, "GRAPH_4D"},
         {PlotKind::HIST_1D, "HIST_1D"},
         {PlotKind::HIST_1I, "HIST_1I"},
         {PlotKind::HIST_2D, "HIST_2D"},
         {PlotKind::FUNCTION_1D, "FUNCTION_1D"},
         {PlotKind::FUNCTION_2D, "FUNCTION_2D"}}
    );
}

/******************************************************************************/
/**
 * Derives the DEFAULT semantic role for a plot kind. The role is a free-form string
 * (deliberately not a second enum) so that a user can set a richer intent; by default
 * it is derived from the kind.
 *
 * @param k The plot kind whose default role is requested
 * @return The default role string (e.g. "xy", "distribution", "function")
 */
[[nodiscard]] inline std::string_view defaultRole(PlotKind k) {
    switch(k) {
    case PlotKind::GRAPH_2D:
        return "xy";
    case PlotKind::GRAPH_2D_ERR:
        return "xy_err";
    case PlotKind::GRAPH_3D:
        return "xyz";
    case PlotKind::GRAPH_4D:
        return "xyzw";
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
        return "distribution";
    case PlotKind::HIST_2D:
        return "distribution_2d";
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        return "function";
    }
    return "unknown";
}

/******************************************************************************/
/** @brief The number of bins of a histogram whose spec gives none */
inline constexpr std::size_t DEFAULT_N_BINS = 10;

/******************************************************************************/
/**
 * One marker that a pad shows at a point, beside its data, with an optional text beside it. It
 * belongs to a series' spec (GPlotSpec::markers) and is drawn in that series' pad, after its data.
 * The pad's legend names it if it has a legend label, with the marker itself as the sample.
 */
struct PlotMarker {
    double x = 0.;                        ///< where it lies, along x
    double y = 0.;                        ///< where it lies, along y
    std::optional<double> z;              ///< its height on a 3-d pad (a 2-d pad refuses it)
    Marker shape = Marker::CLOSED_CIRCLE; ///< its shape (NONE: the label alone)
    Color colour = Color::BLACK;          ///< its colour and that of its label
    double size = 1.;  ///< its size, relative to the backend's default marker (0: none)
    std::string label; ///< the text beside it (empty: none)
    std::string
        legend_label; ///< its entry in the pad's legend (empty: none); it needs a shape then

    /**
     * @brief Describes this marker as a JSON object: x, y, z (if set), shape, colour, size, label
     * and legend_label (if set), in this order.
     * @return The JSON object
     */
    [[nodiscard]] boost::json::object toJsonObject() const {
        boost::json::object out;
        out["x"] = x;
        out["y"] = y;
        if(z.has_value()) {
            out["z"] = *z;
        }
        out["shape"] = Gem::Common::enumName(shape);
        out["colour"] = Gem::Common::enumName(colour);
        out["size"] = size;
        if(not label.empty()) {
            out["label"] = label;
        }
        if(not legend_label.empty()) {
            out["legend_label"] = legend_label;
        }
        return out;
    }
};

/******************************************************************************/
/**
 * A value describing a plot, describable as JSON (toJsonObject()): what kind of plot it is, its semantic role,
 * its labels, its drawing arguments and its column (axis) names. For histograms it also carries
 * the per-axis bin counts and ranges, for a function its formula, range and sampling, and for a
 * 4-d graph its marker sizes, and the markers drawn in its pad: what a backend needs to draw the
 * plot from the spec and the series' data columns. A data log holds one per series (GDataLog::declareSeries()).
 */
struct GPlotSpec {
    PlotKind kind = PlotKind::GRAPH_2D; ///< what kind of plot this is

    std::string role; ///< semantic intent; defaults from kind (see defaultRole())

    std::string name; ///< the plot label

    std::string x_label; ///< the x-axis label
    std::string y_label; ///< the y-axis label
    std::string z_label; ///< the z-axis label

    bool x_log = false; ///< whether the x-axis is logarithmic
    bool y_log = false; ///< whether the y-axis is logarithmic

    std::string drawing_args; ///< ROOT's draw options of its own (empty: from the draw style)

    std::vector<std::string> columns; ///< axis/column names, e.g. {"x","y"} or {"x","ex","y","ey"}

    /**
     * histograms: the number of x-bins; functions: the number of points sampled along x; 3-d
     * graphs: the x-nodes of the interpolated surface
     */
    std::optional<std::size_t> n_bins_x;
    /**
     * 2-d histograms: the number of y-bins; 2-d functions: the points sampled along y; 3-d graphs:
     * the y-nodes of the interpolated surface
     */
    std::optional<std::size_t> n_bins_y;

    /**
     * histograms: a fixed (min,max) x range (absent: from the data); functions: the x range they
     * are drawn over
     */
    std::optional<std::tuple<double, double>> range_x;
    std::optional<std::tuple<double, double>>
        range_y; ///< 2-d histograms: a fixed (min,max) y range; 2-d functions: the y range drawn

    std::string function; ///< functions only: the formula, in ROOT's TF1 / TF2 syntax

    std::optional<std::tuple<double, double>>
        marker_size; ///< 4-d graphs: the smallest and the largest marker (absent: the defaults)
    /// 4-d graphs: false gives a large w a large marker (absent: a small w gets a large one)
    std::optional<bool> small_w_large_marker;
    /// 4-d graphs: only the n points of best w are drawn (absent or 0: all)
    std::optional<std::size_t> n_best;

    std::optional<GraphPlotMode>
        plot_mode; ///< scatter vs. curve (2-d graphs; for a 3-d graph CURVE adds a line)

    std::optional<SurfaceProjection>
        projection; ///< 3-d graphs only: draw a surface with its colour map on the floor or ceiling

    std::optional<bool>
        surface; ///< projected 3-d graphs only: false draws the colour map alone, without the surface

    std::optional<bool>
        floor_shadow; ///< 3-d graphs only: true draws every point again, small and grey, on the floor

    std::string pad_title; ///< the title of the pad, apart from name (empty: name is the title)

    std::optional<LegendPosition>
        legend; ///< where the pad's legend lies (absent: the backend's choice)

    std::optional<std::uint32_t>
        line_width; ///< 2-d graphs: the width of the line (absent: default)

    /// 2-d graphs and 1-d functions: the style of the line (absent: straight, a solid line)
    std::optional<LineStyle> line_style;

    /**
     * Graphs and 1-d functions: the colour of the line and of the error bars (absent: the colour of
     * the series' place in its pad, as the backend gives it; ROOT draws the line of a 3-d graph in
     * black then). A 3-d graph drawn as a surface or a colour map takes its colours from that map
     */
    std::optional<Color> line_colour;

    /// Graphs and 1-d functions: the colour of the markers (absent: line_colour, if that is set)
    std::optional<Color> marker_colour;

    std::optional<bool>
        arrows; ///< 2-d graphs: true joins consecutive points by arrows (ROOT alone draws them)

    std::optional<bool> legend_room; ///< true: the frame leaves the legend a band of its own

    std::vector<PlotMarker> markers; ///< drawn in this series' pad, after its data

    /***************************************************************************/
    /** @brief Default constructor (kind=GRAPH_2D, role defaulted from it) */
    GPlotSpec()
      : role(defaultRole(kind)) { /* nothing */
    }

    /**
     * @brief Constructs a spec for the given kind, defaulting the role from it.
     * @param k The plot kind this spec describes
     */
    explicit GPlotSpec(PlotKind k)
      : kind(k)
      , role(defaultRole(k)) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Describes this spec as a JSON object.
     *
     * The member order is stable (kind, role, name, labels, axis scales, drawing_args, columns,
     * bins, ranges, then the settings of a function, a 4-d graph, a 3-d graph, a pad and a line (its
     * width, style and colours), and the markers), so the output is deterministic. A setting that is absent, or at its rule (a linear axis, no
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
        if(line_colour.has_value()) {
            out["line_colour"] = Gem::Common::enumName(*line_colour);
        }
        if(marker_colour.has_value()) {
            out["marker_colour"] = Gem::Common::enumName(*marker_colour);
        }
        if(arrows.value_or(false)) {
            out["arrows"] = true;
        }
        if(legend_room.value_or(false)) {
            out["legend_room"] = true;
        }
        if(not markers.empty()) {
            boost::json::array marker_objects;
            for(const auto &marker : markers) {
                marker_objects.emplace_back(marker.toJsonObject());
            }
            out["markers"] = std::move(marker_objects);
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
namespace Detail {
/**
 * @brief A text in capitals: drawing arguments are read in any case, as ROOT reads them
 * @param text The text
 * @return The text with its letters in upper case
 */
[[nodiscard]] inline std::string upperCase(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return text;
}
} /* namespace Detail */

/******************************************************************************/
/**
 * What the sample of a legend entry shows, so that it looks like its series: a line, markers,
 * both, a box filled (or outlined) as the series' bars are, or a box in the middle colour of the
 * colour map a surface, a map or a 2-d histogram is drawn with.
 */
enum class LegendSample {
    LINE,            ///< a line (a curve, a function)
    MARKER,          ///< markers alone (points, a scatter plot)
    LINE_AND_MARKER, ///< a line through markers
    FILL,            ///< a box with the series' own fill and outline (the bars of a histogram)
    COLOUR_MAP       ///< a box in the middle colour of the colour map (a surface, a map)
};

/**
 * @brief The stable names of the legend samples, as the data export's manifest carries them
 */
constexpr auto gem_enum_names(LegendSample) {
    return std::to_array<std::pair<LegendSample, std::string_view>>(
        {{LegendSample::LINE, "LINE"},
         {LegendSample::MARKER, "MARKER"},
         {LegendSample::LINE_AND_MARKER, "LINE_AND_MARKER"},
         {LegendSample::FILL, "FILL"},
         {LegendSample::COLOUR_MAP, "COLOUR_MAP"}}
    );
}

/**
 * One entry of a pad's legend, as every backend draws it: it names a series, or one of the pad's
 * markers.
 */
struct GLegendEntry {
    std::size_t series = 0; ///< the series it names: 0 the pad's primary series, k its k-th overlay
    /**
     * the marker it names instead of a series, by its place among the markers of all series of the
     * pad; its sample is that marker (absent: the entry names a series)
     */
    std::optional<std::size_t> marker;
    std::string label; ///< the text: the series' plot label, or the marker's legend label
    LegendSample sample = LegendSample::LINE; ///< what the sample shows (legendSampleOf())
    std::uint32_t line_width =
        0; ///< the width of the series' line, which a line sample takes (0: the backend's default)
    LineStyle line_style =
        LineStyle::STRAIGHT; ///< the style of the series' line, which a line sample takes
    /// the colour of the series' line, which a line sample takes (absent: the colour of its place)
    std::optional<Color> line_colour;
    /// the colour of the series' markers, which a marker sample takes (absent: the colour of its place)
    std::optional<Color> marker_colour;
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
    LineStyle line_style = LineStyle::STRAIGHT; ///< the style of the line
    std::optional<Color> line_colour; ///< the colour of the line (absent: the colour of its place)
    std::optional<Color>
        marker_colour; ///< the colour of the markers (absent: the colour of its place)
};

/**
 * The one decision of how a series is drawn, for every plot kind, from its kind, its plot mode
 * (scatter or curve), its arrows, its projection, its line width and style, and its drawing
 * arguments where it has its own -- ROOT's draw options: "L"/"C" draw a line,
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
 * is solid. A 2-d graph and a 1-d function take the spec's line colour, and its marker colour or,
 * where that is absent, the line colour for their markers; every other series is drawn in the
 * colours its backend gives it.
 *
 * @param spec The series' plot spec
 * @return How the series is drawn
 */
// NOLINTNEXTLINE(readability-function-size) -- one decision per kind of plot, read top to bottom; each case is a few lines
[[nodiscard]] inline GDrawStyle drawStyleOf(const GPlotSpec &spec) {
    std::string args = Detail::upperCase(spec.drawing_args);
    for(auto at = args.find("SAME"); at != std::string::npos; at = args.find("SAME")) {
        args.erase(at, 4); // "same" places a series in a pad; it does not say how it is drawn
    }
    const auto has = [&args](std::string_view token) { return args.contains(token); };
    const bool colour_map = has("SURF") or has("COL") or has("CONT") or has("LEGO") or has("TRI");
    const bool own_args = args.find_first_not_of(", ") != std::string::npos;
    const bool curve = spec.plot_mode.value_or(GraphPlotMode::CURVE) == GraphPlotMode::CURVE;

    GDrawStyle style;
    style.line_width = spec.line_width.value_or(0);
    switch(spec.kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::GRAPH_2D_ERR: {
        style.error_bars = spec.kind == PlotKind::GRAPH_2D_ERR;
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
    case PlotKind::GRAPH_3D: {
        if(spec.projection.value_or(SurfaceProjection::NONE) != SurfaceProjection::NONE or
           colour_map) {
            style.colour_map = true;
        }
        else if(own_args) {
            style.line = has("LINE");
            style.markers = has("P") or not style.line;
        }
        else {
            style.markers = true;
            style.line = spec.plot_mode == GraphPlotMode::CURVE;
        }
    } break;
    case PlotKind::GRAPH_4D:
        style.markers = true;
        break;
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
        if(has("P") or has("E")) {
            style.markers = true;
            style.error_bars = has("E");
        }
        else {
            style.fill = true;
        }
        break;
    case PlotKind::HIST_2D:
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
    case PlotKind::FUNCTION_2D:
        style.colour_map = true;
        break;
    case PlotKind::FUNCTION_1D:
        style.markers = has("P");
        style.line = not style.markers;
        break;
    }
    // A line style dashes the line of a 2-d graph or a 1-d function; the line through the points
    // of a 3-d graph stays solid.
    const bool two_d_line = spec.kind == PlotKind::GRAPH_2D or
                            spec.kind == PlotKind::GRAPH_2D_ERR or
                            spec.kind == PlotKind::FUNCTION_1D;
    if(style.line and two_d_line) {
        style.line_style = spec.line_style.value_or(LineStyle::STRAIGHT);
    }
    // A surface or a colour map takes its colours from the map
    if(two_d_line or (spec.kind == PlotKind::GRAPH_3D and not style.colour_map)) {
        style.line_colour = spec.line_colour;
        style.marker_colour =
            spec.marker_colour.has_value() ? spec.marker_colour : spec.line_colour;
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
[[nodiscard]] inline LegendSample legendSampleOf(const GDrawStyle &style) {
    if(style.colour_map) {
        return LegendSample::COLOUR_MAP;
    }
    if(style.fill) {
        return LegendSample::FILL;
    }
    if(style.line and style.markers) {
        return LegendSample::LINE_AND_MARKER;
    }
    return style.line ? LegendSample::LINE : LegendSample::MARKER;
}

/******************************************************************************/
/**
 * The box a legend placed in a corner takes in a ROOT pad, in coordinates of the pad (0 to 1,
 * inside ROOT's default margins of a tenth), sized to its number of entries. A program that
 * wants to know whether a corner is free of its data can compare its data with it. A legend
 * outside the frame (OUTSIDE_RIGHT) lies at the right of the pad, its top level with the frame's;
 * the frame ends left of it.
 *
 * @param position The place (AUTO has no box of its own; it gets the lower right's)
 * @param n_series The number of entries
 * @return x1, y1, x2, y2
 */
[[nodiscard]] inline std::tuple<double, double, double, double>
legendBox(LegendPosition position, std::size_t n_series) {
    constexpr double WIDTH = 0.32;
    constexpr double ENTRY_HEIGHT = 0.065;
    constexpr double PADDING = 0.03;
    const double height =
        (ENTRY_HEIGHT * static_cast<double>(n_series == 0 ? 1 : n_series)) + PADDING;
    const bool left =
        position == LegendPosition::TOP_LEFT or position == LegendPosition::BOTTOM_LEFT;
    const bool top = position == LegendPosition::TOP_LEFT or position == LegendPosition::TOP_RIGHT;
    if(position == LegendPosition::OUTSIDE_RIGHT) {
        return {0.98 - WIDTH, 0.9 - height, 0.98, 0.9};
    }
    const double x1 = left ? 0.12 : 0.88 - WIDTH;
    double y1 = top ? 0.88 - height : 0.13;
    if(position == LegendPosition::CENTER_RIGHT) {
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
inline constexpr double CANVAS_LABEL_TEXT_SIZE = 0.75;
/** The text size of a legend placed in a corner, relative to the pad's height (ROOT) */
inline constexpr double LEGEND_TEXT_SIZE = 0.045;
/**
 * The smallest text size of a legend with a box of its own (ROOT): ROOT's default size of axis
 * labels, relative to the pad's height. A legend whose widest label does not fit its box at this
 * size gets a wider box rather than smaller text.
 */
inline constexpr double LEGEND_MIN_TEXT_SIZE = 0.035;
/**
 * The second, lower floor of a legend's text size (ROOT): the rows of a crowded band of a 3-d pad
 * (six or seven entries, see legendBox3D()) share its height at this size, and no legend's text
 * gets smaller.
 */
inline constexpr double LEGEND_CROWDED_TEXT_SIZE = 0.025;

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
 * without a vertex inside counts one too, so that a curve is never cheaper to cover than a cloud;
 * the data are placed in the pad as ROOT frames them (the range of the data widened by a twentieth
 * on each side, by a factor of 1.1 on a logarithmic axis, inside margins of a tenth), and a segment
 * is straight in the pad, as it is drawn. A point off a logarithmic axis (at or below zero) is not
 * shown and counts nothing, nor does a segment that ends in one. It is the freest corner, not a
 * free one: where every corner covers data, the legend covers the fewest. A box narrower than
 * @p width is judged at that width, grown away from its side of the pad as a legend grows for long
 * labels (at most to the frame).
 *
 * @param curves Series drawn with a line, each its points in drawing order
 * @param points Series drawn as markers alone, each its points
 * @param n_series The number of entries of the legend
 * @param x_log Whether the x axis is logarithmic
 * @param y_log Whether the y axis is logarithmic
 * @param width The width the box will take at least (0: legendBox()'s own)
 * @return The freest of the five places
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one computation: the lambdas share the pad's mapping
[[nodiscard]] inline LegendPosition freestLegendCorner(
    const std::vector<std::vector<std::pair<double, double>>> &curves,
    const std::vector<std::vector<std::pair<double, double>>> &points,
    std::size_t n_series,
    bool x_log = false,
    bool y_log = false,
    double width = 0.
) {
    using Point = std::pair<double, double>;
    // not(x <= 0.) rather than x > 0.: a NaN coordinate counts as shown, as on a linear axis.
    const auto shown = [&](const Point &p) {
        return (not x_log or not(p.first <= 0.)) and (not y_log or not(p.second <= 0.));
    };
    const auto axis = [](double v, bool log) { return log ? std::log10(v) : v; };
    double x_lo = std::numeric_limits<double>::max();
    double x_hi = std::numeric_limits<double>::lowest();
    double y_lo = x_lo;
    double y_hi = x_hi;
    for(const auto *set : {&curves, &points}) {
        for(const auto &series : *set) {
            for(const auto &p : series | std::views::filter(shown)) {
                x_lo = std::min(x_lo, axis(p.first, x_log));
                x_hi = std::max(x_hi, axis(p.first, x_log));
                y_lo = std::min(y_lo, axis(p.second, y_log));
                y_hi = std::max(y_hi, axis(p.second, y_log));
            }
        }
    }
    const auto to_pad = [](double v, double lo, double hi, bool log) {
        const double width = hi > lo ? hi - lo : 1.;
        const double widen = log ? std::log10(1.1) : 0.05 * width;
        return 0.1 + (0.8 * (v - (lo - widen)) / (width + (2. * widen)));
    };
    const auto in_pad = [&](const Point &p) {
        return Point{
            to_pad(axis(p.first, x_log), x_lo, x_hi, x_log),
            to_pad(axis(p.second, y_log), y_lo, y_hi, y_log)
        };
    };
    std::vector<Point> vertices;
    for(const auto *set : {&curves, &points}) {
        for(const auto &series : *set) {
            for(const auto &p : series | std::views::filter(shown)) {
                vertices.push_back(in_pad(p));
            }
        }
    }
    std::vector<std::pair<Point, Point>> segments; // the drawn segments of the curves, in the pad
    for(const auto &curve : curves) {
        for(std::size_t i = 0; i + 1 < curve.size(); i++) {
            if(shown(curve[i]) and shown(curve[i + 1])) {
                segments.emplace_back(in_pad(curve[i]), in_pad(curve[i + 1]));
            }
        }
    }
    LegendPosition best = LegendPosition::BOTTOM_RIGHT;
    double fewest = std::numeric_limits<double>::max();
    for(const auto corner :
        {LegendPosition::BOTTOM_RIGHT,
         LegendPosition::CENTER_RIGHT,
         LegendPosition::TOP_LEFT,
         LegendPosition::BOTTOM_LEFT,
         LegendPosition::TOP_RIGHT}) {
        auto [x1, y1, x2, y2] = legendBox(corner, n_series);
        if(x2 - x1 <
           width) { // the box a long label grows, away from its side, at most to the frame
            const bool right = corner == LegendPosition::TOP_RIGHT or
                               corner == LegendPosition::BOTTOM_RIGHT or
                               corner == LegendPosition::CENTER_RIGHT;
            if(right) {
                x1 = std::max(0.1, x2 - width);
            }
            else {
                x2 = std::min(0.9, x1 + width);
            }
        }
        const auto inside = [&](const Point &p) {
            return p.first >= x1 and p.first <= x2 and p.second >= y1 and p.second <= y2;
        };
        // Whether the segment from a to b meets the box (Liang-Barsky: the part of the segment's
        // parameter range [0, 1] that lies between each pair of the box's edges).
        const auto crosses = [&](const Point &a, const Point &b) {
            if(not(std::isfinite(a.first) and std::isfinite(a.second) and std::isfinite(b.first) and
                   std::isfinite(b.second))) {
                return false;
            }
            const double dx = b.first - a.first;
            const double dy = b.second - a.second;
            double t_in = 0.;
            double t_out = 1.;
            for(const auto &[p, q] :
                {Point{-dx, a.first - x1},
                 Point{dx, x2 - a.first},
                 Point{-dy, a.second - y1},
                 Point{dy, y2 - a.second}}) {
                if(p == 0.) {
                    if(q < 0.) {
                        return false; // parallel to this edge and outside it
                    }
                }
                else if(p < 0.) {
                    t_in = std::max(t_in, q / p);
                }
                else {
                    t_out = std::min(t_out, q / p);
                }
            }
            return t_in <= t_out;
        };
        auto covered = static_cast<double>(std::ranges::count_if(vertices, inside));
        for(const auto &[a, b] : segments) {
            if(not inside(a) and not inside(b) and crosses(a, b)) {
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

/** The most rows the band of a 3-d pad shows (legendBox3D()); more entries are summed up in the last */
inline constexpr std::size_t LEGEND_3D_MAX_ROWS = 7;

/**
 * The text size of the band of a 3-d pad for its number of rows: LEGEND_MIN_TEXT_SIZE for up to five,
 * which fill the band to its bottom, and LEGEND_CROWDED_TEXT_SIZE for six or seven, which share it.
 *
 * @param n_rows The number of rows (at most LEGEND_3D_MAX_ROWS)
 * @return The text size, relative to the pad's height
 */
[[nodiscard]] inline double legendTextSize3D(std::size_t n_rows) {
    return n_rows <= 5 ? LEGEND_MIN_TEXT_SIZE : LEGEND_CROWDED_TEXT_SIZE;
}

/**
 * @param spec The plot spec of a pad's primary series
 * @return true if the pad is drawn as a 3-d box: a 3-d or 4-d graph, or a 2-d histogram or
 *         function drawn as a surface or lego plot
 */
[[nodiscard]] inline bool isThreeDimensional(const GPlotSpec &spec) {
    if(spec.kind == PlotKind::GRAPH_3D or spec.kind == PlotKind::GRAPH_4D) {
        return true;
    }
    if(spec.kind == PlotKind::HIST_2D or spec.kind == PlotKind::FUNCTION_2D) {
        const std::string args = Detail::upperCase(spec.drawing_args);
        return args.contains("SURF") or args.contains("LEGO") or args.contains("TRI");
    }
    return false;
}

/******************************************************************************/

} /* namespace Gem::Dietrich */
