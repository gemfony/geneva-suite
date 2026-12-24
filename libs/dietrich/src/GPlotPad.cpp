/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 *
 * Copyright (C) Dr. Ruediger Berlich, Gemfony scientific UG (haftungsbeschraenkt)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different license.
 * Please respect the licenses of the respective files.
 *
 ********************************************************************************/

#include "GPlotPad.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp" // narrow()
#include "common/GEnumerate.hpp"
#include "common/GLogger.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace Gem::Dietrich {

namespace {

/******************************************************************************/
/**
 * @return @p range if it spans an interval, none if it is absent or empty (from the data then)
 */
std::optional<std::tuple<double, double>>
spanning(const std::optional<std::tuple<double, double>> &range) {
    if(range.has_value() and std::get<0>(*range) != std::get<1>(*range)) {
        return range;
    }
    return std::nullopt;
}

/******************************************************************************/
/**
 * Refuses the settings of @p in that its kind does not use, naming the first such setting, and
 * a number of bins or samples of 0
 *
 * @param in The spec as declared
 * @throws GException as described
 */
void checkSettingsOfKind(const GPlotSpec &in) {
    using enum PlotKind;
    const PlotKind kind = in.kind;
    const bool graph_2d = kind == GRAPH_2D or kind == GRAPH_2D_ERR;
    const bool histogram = kind == HIST_1D or kind == HIST_1I or kind == HIST_2D;
    const bool function = kind == FUNCTION_1D or kind == FUNCTION_2D;
    const bool two_axes = kind == HIST_2D or kind == FUNCTION_2D;
    const bool two_d_line = graph_2d or kind == FUNCTION_1D;

    // Per setting: its member of GPlotSpec, whether the spec sets it, whether its kind uses it
    const std::array<std::tuple<std::string_view, bool, bool>, 15> settings{{
        {"plot_mode", in.plot_mode.has_value(), graph_2d or kind == GRAPH_3D},
        {"arrows", in.arrows.has_value(), kind == GRAPH_2D},
        {"n_bins_x", in.n_bins_x.has_value(), histogram or function or kind == GRAPH_3D},
        {"n_bins_y", in.n_bins_y.has_value(), two_axes or kind == GRAPH_3D},
        {"range_x", in.range_x.has_value(), histogram or function},
        {"range_y", in.range_y.has_value(), two_axes},
        {"function", not in.function.empty(), function},
        {"marker_size", in.marker_size.has_value(), kind == GRAPH_4D},
        {"small_w_large_marker", in.small_w_large_marker.has_value(), kind == GRAPH_4D},
        {"n_best", in.n_best.has_value(), kind == GRAPH_4D},
        {"projection", in.projection.has_value(), kind == GRAPH_3D},
        {"surface", in.surface.has_value(), kind == GRAPH_3D},
        {"floor_shadow", in.floor_shadow.has_value(), kind == GRAPH_3D},
        {"line_colour", in.line_colour.has_value(), two_d_line},
        {"marker_colour", in.marker_colour.has_value(), two_d_line},
    }};
    for(const auto &[name, given, used] : settings) {
        Gem::Common::checkThat(
            used or not given,
            "series \"",
            in.name,
            "\" of kind \"",
            Gem::Common::enumName(kind),
            "\" sets \"",
            name,
            "\", which a plot of its kind does not use"
        );
    }
    for(const auto &[name, n] :
        {std::pair{"n_bins_x", in.n_bins_x}, std::pair{"n_bins_y", in.n_bins_y}}) {
        Gem::Common::checkThat(
            n.value_or(1) > 0,
            "series \"",
            in.name,
            "\" sets \"",
            name,
            "\" to 0"
        );
    }
    Gem::Common::checkThat(
        in.columns.empty() or in.columns.size() == columnsOf(kind).size(),
        "series \"",
        in.name,
        "\" names ",
        in.columns.size(),
        " columns, a plot of kind \"",
        Gem::Common::enumName(kind),
        "\" has ",
        columnsOf(kind).size()
    );
}

/******************************************************************************/
/**
 * A spec as the backends read it: the defaults of its kind applied. The role and the column names
 * stay the caller's.
 *
 * @param in The spec as declared
 * @return The resolved spec
 * @throws GException for a setting its kind does not use, 0 bins or samples, column names of a
 *         number its kind does not have (checkSettingsOfKind()), an integer histogram without a
 *         range, a function without its formula or range
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one case per plot kind, each the settings that kind has
GPlotSpec resolvedSpec(const GPlotSpec &in) {
    checkSettingsOfKind(in);
    const PlotKind kind = in.kind;
    GPlotSpec s(kind);
    s.role = in.role.empty() ? std::string(defaultRole(kind)) : in.role;
    s.name = in.name;
    s.x_label = in.x_label;
    s.y_label = in.y_label;
    s.z_label = in.z_label;
    s.x_log = in.x_log;
    s.y_log = in.y_log;
    s.drawing_args = in.drawing_args;
    s.pad_title = in.pad_title;
    s.markers = in.markers;
    s.columns = in.columns.empty() ? columnsOf(kind) : in.columns;
    if(in.legend.value_or(LegendPosition::AUTO) != LegendPosition::AUTO) {
        s.legend = in.legend;
    }
    if(in.line_width.value_or(0) > 0) {
        s.line_width = in.line_width;
    }
    if(in.line_style.value_or(LineStyle::STRAIGHT) != LineStyle::STRAIGHT) {
        s.line_style = in.line_style;
    }
    if(in.legend_room.value_or(false)) {
        s.legend_room = true;
    }
    s.line_colour = in.line_colour;
    s.marker_colour = in.marker_colour;

    const bool projected =
        in.projection.value_or(SurfaceProjection::NONE) != SurfaceProjection::NONE;

    switch(kind) {
    case PlotKind::GRAPH_2D:
        s.plot_mode = in.plot_mode.value_or(DEFAULT_PLOT_MODE);
        if(in.arrows.value_or(false)) {
            s.arrows = true;
        }
        break;
    case PlotKind::GRAPH_2D_ERR:
        s.plot_mode = in.plot_mode.value_or(DEFAULT_PLOT_MODE);
        break;
    case PlotKind::GRAPH_3D:
        if(in.plot_mode == GraphPlotMode::CURVE) {
            s.plot_mode = GraphPlotMode::CURVE;
        }
        if(projected) {
            s.projection = in.projection;
            if(not in.surface.value_or(true)) {
                s.surface = false;
            }
        }
        if(in.floor_shadow.value_or(false)) {
            s.floor_shadow = true;
        }
        s.n_bins_x = in.n_bins_x;
        s.n_bins_y = in.n_bins_y;
        break;
    case PlotKind::GRAPH_4D:
        if(in.marker_size.has_value()) {
            const auto [min_size, max_size] = *in.marker_size;
            Gem::Common::checkThat(
                0. <= min_size and min_size <= max_size,
                "the marker sizes of a 4-d graph need 0 <= minimum <= maximum; series \"",
                in.name,
                "\" has ",
                min_size,
                " and ",
                max_size
            );
        }
        if(in.marker_size.has_value() and
           *in.marker_size != std::make_tuple(DEFAULT_MIN_MARKER_SIZE, DEFAULT_MAX_MARKER_SIZE)) {
            s.marker_size = in.marker_size;
        }
        if(not in.small_w_large_marker.value_or(true)) {
            s.small_w_large_marker = false;
        }
        if(in.n_best.value_or(0) > 0) {
            s.n_best = in.n_best;
        }
        break;
    case PlotKind::HIST_1I:
        Gem::Common::checkThat(
            spanning(in.range_x).has_value(),
            "an integer histogram (kind \"",
            Gem::Common::enumName(kind),
            "\") needs a fixed value range -- an integer histogram has no range from the data."
        );
        [[fallthrough]];
    case PlotKind::HIST_1D:
        s.n_bins_x = in.n_bins_x.value_or(DEFAULT_N_BINS);
        s.range_x = spanning(in.range_x);
        break;
    case PlotKind::HIST_2D:
        s.n_bins_x = in.n_bins_x.value_or(DEFAULT_N_BINS);
        s.n_bins_y = in.n_bins_y.value_or(DEFAULT_N_BINS);
        // Each axis has its fixed range or that of its data
        s.range_x = spanning(in.range_x);
        s.range_y = spanning(in.range_y);
        break;
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D: {
        const bool two_d = kind == PlotKind::FUNCTION_2D;
        Gem::Common::checkThat(
            not in.function.empty() and in.range_x.has_value() and
                (not two_d or in.range_y.has_value()),
            "a function (kind \"",
            Gem::Common::enumName(kind),
            "\") needs its formula and the range it is drawn over."
        );
        s.function = in.function;
        s.range_x = in.range_x;
        s.n_bins_x = in.n_bins_x.value_or(DEFAULT_N_SAMPLES);
        if(two_d) {
            s.range_y = in.range_y;
            s.n_bins_y = in.n_bins_y.value_or(DEFAULT_N_SAMPLES);
        }
    } break;
    }
    return s;
}

/******************************************************************************/
/**
 * A series of a data log as the backends draw it: its resolved spec (resolvedSpec()), and its rows
 * as columns, sorted by the first column where the log asks for it. An integer histogram holds
 * whole numbers, a fraction cut off, and refuses a value an int32 cannot hold.
 *
 * @param spec The series' spec
 * @param rows Its rows
 * @param sorted Whether its rows are sorted by their first value
 * @return The series
 */
PadSeries seriesOf(const GPlotSpec &spec, std::vector<std::vector<double>> rows, bool sorted) {
    PadSeries s;
    s.spec = resolvedSpec(spec);
    s.style = drawStyleOf(s.spec);

    const std::size_t n_columns = s.spec.columns.size();
    Gem::Common::checkThat(
        n_columns > 0 or rows.empty(),
        "a plot of kind ",
        Gem::Common::enumName(s.spec.kind),
        " has no rows: series \"",
        s.spec.name,
        "\" was given some"
    );
    for(const auto &row : rows) {
        Gem::Common::checkThat(
            row.size() == n_columns,
            "series \"",
            s.spec.name,
            "\" holds a row of ",
            row.size(),
            " values, its kind has ",
            n_columns,
            " columns"
        );
    }
    if(sorted) {
        // NaN comes last: an order by < alone would be none with it
        const auto before = [](double a, double b) {
            return a < b or (std::isnan(b) and not std::isnan(a));
        };
        std::ranges::stable_sort(rows, before, [](const std::vector<double> &row) {
            return row.front();
        });
    }
    for(std::size_t c = 0; c < n_columns; ++c) {
        std::vector<double> values;
        values.reserve(rows.size());
        for(const auto &row : rows) {
            // An integer histogram holds what an int32 holds, a fraction cut off (the .npz stores
            // it as int32)
            values.push_back(
                s.spec.kind == PlotKind::HIST_1I
                    ? static_cast<double>(Gem::Common::narrow<std::int32_t>(row[c]))
                    : row[c]
            );
        }
        s.columns.push_back(std::move(values));
    }
    return s;
}

/******************************************************************************/
/**
 * The legend of a pad, in the one form every backend draws it. A legend names series, so it lists
 * the series of the pad that carry a label, the primary first and then the overlays in their
 * order; a label of white space only names nothing. Each entry's sample shows how its series is
 * drawn (legendSampleOf()). A pad with a single series shows its label as the pad's title and gets
 * no legend, and so does a pad none of whose series is labelled -- in 2-d and 3-d alike.
 *
 * @param series The series of the pad
 * @return The entries; empty: the pad has no legend
 */
std::vector<GLegendEntry> legendOf(const std::vector<PadSeries> &series) {
    std::vector<GLegendEntry> entries;
    if(series.size() < 2) {
        return entries;
    }
    for(const auto &[pos, s] : Gem::Common::enumerate(series)) {
        if(isLegendLabel(s.spec.name)) {
            entries.push_back(
                {.series = static_cast<std::size_t>(pos),
                 .label = s.spec.name,
                 .sample = legendSampleOf(s.style),
                 .line_width = s.style.line_width,
                 .line_style = s.style.line_style,
                 .line_colour = s.style.line_colour,
                 .marker_colour = s.style.marker_colour}
            );
        }
    }
    return entries;
}

/******************************************************************************/
/**
 * Where the legend of a pad lies, as the backends place it: the primary's choice, with FREEST
 * resolved from the data of the pad's series -- those drawn with a line as curves, the others as
 * points, each by its x and y values -- into the corner that covers the fewest of them; on a 3-d
 * pad it is AUTO.
 *
 * @param series The series of the pad
 * @param legend The pad's legend (legendOf())
 * @return The legend position, never FREEST
 */
LegendPosition
legendPlaceOf(const std::vector<PadSeries> &series, const std::vector<GLegendEntry> &legend) {
    const GPlotSpec &primary = series.front().spec;
    const LegendPosition position = primary.legend.value_or(LegendPosition::AUTO);
    if(position != LegendPosition::FREEST) {
        return position;
    }
    if(isThreeDimensional(primary)) {
        return LegendPosition::AUTO;
    }
    std::vector<std::vector<std::pair<double, double>>> curves;
    std::vector<std::vector<std::pair<double, double>>> points;
    for(const auto &s : series) {
        if(s.columns.size() < 2) {
            continue; // nothing to place (a 1-d histogram, a function)
        }
        // x and y: a graph with errors stores (x, ex, y, ey)
        const std::size_t y_col = s.spec.kind == PlotKind::GRAPH_2D_ERR ? 2 : 1;
        const std::size_t n = s.columns[0].size();
        std::vector<std::pair<double, double>> xy;
        xy.reserve(n);
        for(std::size_t i = 0; i < n; ++i) {
            xy.emplace_back(s.columns[0][i], s.columns[y_col][i]);
        }
        (s.style.line ? curves : points).push_back(std::move(xy));
    }
    // The width the legend's box will take: a label too long for the box at the smallest text size
    // widens it. Estimated from the longest label, at an average width of a character of 0.55 of
    // the text's height and a pad four parts wide to three high, plus the samples; a little more
    // than ROOT measures, so that the estimate errs to the free side.
    std::size_t longest = 0;
    for(const auto &e : legend) {
        longest = std::max(longest, e.label.size());
    }
    const double width =
        (static_cast<double>(longest) * 0.55 * LEGEND_MIN_TEXT_SIZE * 0.75 / 0.95) + 0.08;
    return freestLegendCorner(
        curves,
        points,
        std::max<std::size_t>(1, legend.size()),
        primary.x_log,
        primary.y_log,
        width
    );
}

/******************************************************************************/
/**
 * Refuses the markers a pad cannot draw: a marker with a height on a 2-d pad, and one without a
 * height on a 3-d pad.
 *
 * @param series The series of the pad
 */
void checkMarkers(const std::vector<PadSeries> &series) {
    const bool three_d = isThreeDimensional(series.front().spec);
    for(const auto &s : series) {
        for(const auto &[pos, marker] : Gem::Common::enumerate(s.spec.markers)) {
            Gem::Common::checkThat(
                marker.z.has_value() == three_d,
                "marker ",
                pos,
                " of series \"",
                s.spec.name,
                three_d ? "\" has no z value, but its pad is 3-d"
                        : "\" has a z value, but its pad is 2-d"
            );
        }
    }
}

/******************************************************************************/
/**
 * A pad of the given series, with its legend.
 *
 * @param series The primary, then its overlays
 * @return The pad
 */
PlotPad padOf(std::vector<PadSeries> series) {
    checkMarkers(series);
    PlotPad pad;
    pad.series = std::move(series);
    pad.legend = legendOf(pad.series);
    pad.legend_place = legendPlaceOf(pad.series, pad.legend);
    return pad;
}

} // anonymous namespace

/******************************************************************************/
/**
 * The names of the columns of a plot kind (see the declaration).
 */
std::vector<std::string> columnsOf(PlotKind kind) {
    switch(kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::HIST_2D:
        return {"x", "y"};
    case PlotKind::GRAPH_2D_ERR:
        return {"x", "ex", "y", "ey"};
    case PlotKind::GRAPH_3D:
        return {"x", "y", "z"};
    case PlotKind::GRAPH_4D:
        return {"x", "y", "z", "w"};
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
        return {"value"};
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        break;
    }
    return {};
}

/******************************************************************************/
/*
 * The document of a data log (see the declaration).
 */
PlotDocument documentOf(const GDataLog &log) {
    PlotDocument document;
    document.canvas.label = log.canvasLabel();
    document.canvas.x_div = log.padColumns();
    document.canvas.y_div = log.padRows();
    std::tie(document.canvas.x_dim, document.canvas.y_dim) = log.canvasDimensions();
    document.canvas.add_print_command = log.addPrintCommand();
    document.canvas.show_canvas_label = log.showCanvasLabel();

    // The pads in the order of their primaries, then the overlays in their order
    std::vector<std::vector<PadSeries>> pads;
    std::vector<std::optional<std::size_t>> pad_of_primary(log.nSeries());
    for(GDataLog::SeriesId id = 0; id < log.nSeries(); ++id) {
        if(not log.primaryOf(id).has_value()) {
            pad_of_primary[id] = pads.size();
            pads.emplace_back();
            pads.back().push_back(seriesOf(log.spec(id), log.rows(id), log.sortsByFirstColumn(id)));
        }
    }
    for(GDataLog::SeriesId id = 0; id < log.nSeries(); ++id) {
        if(const auto primary = log.primaryOf(id); primary.has_value()) {
            auto &pad = pads.at(pad_of_primary.at(*primary).value());
            PadSeries s = seriesOf(log.spec(id), log.rows(id), log.sortsByFirstColumn(id));
            Gem::Common::checkThat(
                s.spec.kind == pad.front().spec.kind,
                "a pad of kinds ",
                Gem::Common::enumName(pad.front().spec.kind),
                " and ",
                Gem::Common::enumName(s.spec.kind),
                " is not drawn yet (overlay \"",
                s.spec.name,
                "\")"
            );
            pad.push_back(std::move(s));
        }
    }
    std::size_t place = 0;
    for(auto &series : pads) {
        for(PadSeries &s : series) {
            s.place = place++;
        }
        document.pads.push_back(padOf(std::move(series)));
    }
    return document;
}

/******************************************************************************/
namespace {

/**
 * Removes the rows of a series that hold NaN or infinity.
 *
 * @param s The series
 * @return The number of rows removed
 */
std::size_t eraseNonFiniteRows(PadSeries &s) {
    const std::size_t n = s.columns.empty() ? 0 : s.columns.front().size();
    std::vector<std::size_t> kept;
    for(std::size_t row = 0; row < n; ++row) {
        if(std::ranges::all_of(s.columns, [row](const auto &c) { return std::isfinite(c[row]); })) {
            kept.push_back(row);
        }
    }
    if(kept.size() < n) {
        for(std::vector<double> &column : s.columns) {
            column = kept |
                     std::views::transform([&column](std::size_t row) { return column[row]; }) |
                     std::ranges::to<std::vector<double>>();
        }
    }
    return n - kept.size();
}

/**
 * Removes the markers of a series that hold NaN or infinity.
 *
 * @param s The series
 * @return The number of markers removed
 */
std::size_t eraseNonFiniteMarkers(PadSeries &s) {
    return std::erase_if(s.spec.markers, [](const PlotMarker &m) {
        return not(std::isfinite(m.x) and std::isfinite(m.y) and std::isfinite(m.z.value_or(0.)));
    });
}

/**
 * The rows a series needs to be drawn: a surface is made of triangles, a 4-d graph scales its markers
 * between two.
 *
 * @param s The series
 * @return The number of rows
 */
std::size_t rowsNeeded(const PadSeries &s) {
    if(s.spec.kind == PlotKind::GRAPH_4D) {
        return 2;
    }
    const bool surface =
        s.spec.projection.value_or(SurfaceProjection::NONE) != SurfaceProjection::NONE or
        s.style.colour_map;
    return s.spec.kind == PlotKind::GRAPH_3D and surface ? 3 : 1;
}

/**
 * What stands in for the series of a pad none of which can be drawn: a frame with a text.
 *
 * @param lost The spec of the pad's first series
 * @return The series
 */
PadSeries emptyFrame(const GPlotSpec &lost) {
    PadSeries s;
    s.spec = resolvedSpec(GPlotSpec(PlotKind::GRAPH_2D));
    s.spec.name = lost.name;
    s.spec.pad_title = lost.pad_title;
    s.spec.x_label = lost.x_label;
    s.spec.y_label = lost.y_label;
    s.spec.markers.push_back(
        PlotMarker{.x = 0.3, .y = 0.5, .shape = Marker::NONE, .label = "no point to draw"}
    );
    s.columns = {
        {0., 1.},
        {0., 1.}
    }; // the frame's corners; the style draws neither line nor marker
    return s;
}

/**
 * Takes the series out of a pad that lost so many rows that they cannot be drawn, with a new legend.
 * The first series left stands for the pad; if none is left, an empty frame does.
 *
 * @param pad The pad
 * @param lost Per series, whether it is taken out
 */
void eraseSeries(PlotPad &pad, const std::vector<bool> &lost) {
    const GPlotSpec first = pad.primary().spec;
    std::vector<PadSeries> left;
    for(auto &&[s, is_lost] : std::views::zip(pad.series, lost)) {
        if(not is_lost) {
            left.push_back(std::move(s));
        }
    }
    if(left.empty()) {
        left.push_back(emptyFrame(first));
    }
    else if(lost.front()) {
        // The first series says what the pad looks like
        GPlotSpec &spec = left.front().spec;
        spec.x_label = first.x_label;
        spec.y_label = first.y_label;
        spec.z_label = first.z_label;
        spec.x_log = first.x_log;
        spec.y_log = first.y_log;
        spec.pad_title = first.pad_title;
        spec.legend = first.legend;
        spec.legend_room = first.legend_room;
        spec.markers.insert(spec.markers.begin(), first.markers.begin(), first.markers.end());
    }
    pad = padOf(std::move(left));
}

} // anonymous namespace

/******************************************************************************/
/*
 * A document without the rows and markers that hold NaN or infinity (see the declaration).
 */
PlotDocument drawable(PlotDocument document) {
    for(PlotPad &pad : document.pads) {
        std::vector<bool> lost;
        for(PadSeries &s : pad.series) {
            const std::size_t n_rows = eraseNonFiniteRows(s);
            const std::size_t n_markers = eraseNonFiniteMarkers(s);
            if(n_rows > 0 or n_markers > 0) {
                GEM_LOGGER << "The plot \"" << document.canvas.label << "\" leaves out " << n_rows
                           << " points and " << n_markers << " markers of the series \""
                           << s.spec.name << "\": they hold NaN or infinity." << '\n'
                           << GEM_WARNING;
            }
            lost.push_back(n_rows > 0 and s.columns.front().size() < rowsNeeded(s));
        }
        if(std::ranges::contains(lost, true)) {
            eraseSeries(pad, lost);
        }
    }
    return document;
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
