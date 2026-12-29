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

#include "GPlotDetail.hpp"
#include "common/GClassicStream.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GEnumerate.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <ostream>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, exception types, GClassicStream,
// ...); make them visible here without per-name qualification. This affects lookup only within
// Gem::Dietrich.
using namespace Gem::Common;

namespace {

/** @brief The matplotlib backend, as the shared script driver (GPlotDetail.hpp) needs it */
constexpr ScriptBackend MATPLOTLIB_BACKEND{
    .with_histograms = true,
    .where = "the matplotlib backend",
    .name = "matplotlib"
};

/******************************************************************************/
// Helpers backing the matplotlib backend. The classification / validation / column-literal
// skeleton is the shared script-backend driver in GPlotDetail.hpp; only the
// matplotlib-specific plotting calls live here.

/** @brief matplotlib's marker for a marker shape (open shapes get no face colour) */
std::string_view mplMarker(Marker m) {
    switch(m) {
    case Marker::OPEN_CIRCLE:
    case Marker::CLOSED_CIRCLE:
        return "o";
    case Marker::OPEN_TRIANGLE:
    case Marker::CLOSED_TRIANGLE:
        return "^";
    case Marker::OPEN_STAR:
    case Marker::CLOSED_STAR:
        return "*";
    case Marker::NONE:
        break;
    }
    return "";
}

/**
 * @brief The markers of a pad (padMarkers()), drawn after its data, each a one-point plot at zorder
 * 5, and a label beside its point; on a flat Axes without their heights. A marker the legend names is
 * kept as `_marker_<place>`, the legend's sample.
 */
std::string mplMarkers(const PlotPad &pad, bool three_d) {
    GClassicStream out;
    for(const auto &[pos, m] : Gem::Common::enumerate(padMarkers(pad))) {
        const std::string_view colour = scriptColour(m.colour).hex;
        if(m.shape != Marker::NONE) {
            if(isLegendLabel(m.legend_label)) {
                out << "_marker_" << pos << ", = ";
            }
            out << "ax.plot(" << markerCoordinates(m, three_d, ", ", "[", "]") << ", marker=\""
                << mplMarker(m.shape) << "\", markersize=" << 6. * m.size << ", color=\"" << colour
                << "\", markerfacecolor=\""
                << (isOpenMarker(m.shape) ? std::string_view{"none"} : colour)
                << R"(", linestyle="none", zorder=5))" << '\n';
        }
        if(not m.label.empty() and three_d) {
            // A 3-d Axes places a text at a point of its box; leading spaces keep it off the marker
            out << "ax.text(" << markerCoordinates(m, three_d, ", ") << ", \"  "
                << backslashEscape(m.label) << "\", color=\"" << colour << "\", zorder=5)" << '\n';
        }
        else if(not m.label.empty()) {
            // The text starts a little beyond the marker's half width (its size is 6 * size).
            out << "ax.annotate(\"" << backslashEscape(m.label) << "\", (" << m.x << ", " << m.y
                << "), xytext=(" << (3. * m.size) + 4.
                << R"(, 0), textcoords="offset points", va="center", )"
                << "color=\"" << colour << "\", zorder=5)" << '\n';
        }
    }
    return out.str();
}

/** @brief The keyword argument for a line width that was set (", linewidth=N"), or nothing */
std::string lineWidthArgument(const PadSeries &p) {
    const std::uint32_t width = p.spec.line_width.value_or(0);
    return width > 0 ? ", linewidth=" + std::to_string(width) : std::string{};
}

/**
 * @brief The keyword argument for a histogram's fixed range (", range=(lo, hi)"; for a 2-d
 * histogram ", range=[(lo, hi), (lo, hi)]", None for an axis without one), or nothing
 */
std::string rangeArgument(const GPlotSpec &spec, bool two_axes) {
    GClassicStream out;
    const auto pair = [&out](const std::optional<std::tuple<double, double>> &range) {
        if(range.has_value()) {
            out << "(" << std::get<0>(*range) << ", " << std::get<1>(*range) << ")";
        }
        else {
            out << "None";
        }
    };
    if(two_axes && (spec.range_x.has_value() || spec.range_y.has_value())) {
        out << ", range=[";
        pair(spec.range_x);
        out << ", ";
        pair(spec.range_y);
        out << "]";
    }
    else if(not two_axes && spec.range_x.has_value()) {
        out << ", range=";
        pair(spec.range_x);
    }
    return out.str();
}

/**
 * @brief matplotlib's line style of a LineStyle, as a Python literal: a named style, or an
 * (offset, (on, off, ...)) dash pattern for those it has no name for
 */
std::string_view mplLineStyle(LineStyle line_style) {
    // In the order of LineStyle's values, STRAIGHT (1) to LONG_DASHED (7)
    static constexpr std::array<std::string_view, 7> STYLES{
        R"("-")",
        R"("--")",
        R"(":")",
        R"("-.")",
        "(0, (8, 3, 1, 3))",
        "(0, (8, 3, 1, 3, 1, 3))",
        "(0, (8, 3))"
    };
    return STYLES.at(static_cast<std::size_t>(line_style) - 1);
}

/**
 * @brief The keyword arguments of a line plot drawn as a style says: a line in its style,
 * markers, or both
 */
std::string mplLineAndMarker(const GDrawStyle &style) {
    std::string args = std::string(", marker=\"") + (style.markers ? "o" : "none") + "\"";
    if(not style.line) {
        args += ", linestyle=\"none\"";
    }
    else if(style.line_style != LineStyle::STRAIGHT) {
        args += ", linestyle=" + std::string(mplLineStyle(style.line_style));
    }
    return args;
}

/**
 * @brief The keyword arguments of a series' colours of its own: the line's colour (or, without a
 * line, the markers') as the series' colour, and the markers' where they differ from the line's;
 * empty for a series drawn in the colour matplotlib gives it
 */
std::string mplColourArguments(const GDrawStyle &style) {
    std::string args;
    if(const auto colour = style.line ? style.line_colour : style.marker_colour;
       colour.has_value()) {
        args += std::format(R"(, color="{}")", scriptColour(*colour).hex);
    }
    if(ownMarkerColour(style.line and style.markers, style.line_colour, style.marker_colour)) {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) -- ownMarkerColour() checked it
        const std::string_view marker = scriptColour(*style.marker_colour).hex;
        args += std::format(R"(, markerfacecolor="{}", markeredgecolor="{}")", marker, marker);
    }
    return args;
}

/** @brief matplotlib's format string of a style: "-o", "o", "-", or "none" */
std::string_view mplFormat(const GDrawStyle &style) {
    if(style.line and style.markers) {
        return "-o";
    }
    if(style.line or style.markers) {
        return style.line ? "-" : "o";
    }
    return "none";
}

/** @brief matplotlib's name of a legend corner ("lower right", ...); AUTO has none */
std::string_view matplotlibLegendLocation(LegendPosition position) {
    switch(position) {
    case LegendPosition::TOP_LEFT:
        return "upper left";
    case LegendPosition::TOP_RIGHT:
        return "upper right";
    case LegendPosition::BOTTOM_LEFT:
        return "lower left";
    case LegendPosition::BOTTOM_RIGHT:
        return "lower right";
    case LegendPosition::CENTER_RIGHT:
        return "center right";
    case LegendPosition::OUTSIDE_RIGHT: // anchored beside the Axes (see emitMatplotlib())
        return "upper left";
    case LegendPosition::AUTO:
    case LegendPosition::FREEST: // FREEST is resolved before (PlotPad::legend_place)
        break;
    }
    return {};
}

/**
 * @brief The legend of a pad as the description lists it (scriptLegendEntries()), with samples made
 * from it: no artist that is not listed can enter, and a series whose artist cannot carry a legend
 * entry (a filled contour map) is listed all the same. The sample of a marker is the marker as
 * mplMarkers() drew it. Empty for a pad without a legend.
 * @param plot_pad The pad
 * @param three_d Whether its Axes are 3-d
 * @return The statements, which use the colours its series were drawn in (`_colours`)
 */
std::string mplLegend(const PlotPad &plot_pad, bool three_d) {
    GClassicStream result;
    if(const auto entries = scriptLegendEntries(plot_pad); not entries.empty()) {
        // The sample of a series whose markers have a colour apart from its line's is made
        // first, and its markers given their colour.
        const auto sample = [](const GLegendEntry &e) {
            return std::format(
                R"(_legend_sample(_colours[{}], "{}", {}, {}))",
                e.series,
                Gem::Common::enumName(e.sample),
                e.line_width,
                mplLineStyle(e.line_style)
            );
        };
        const auto own_marker = [](const GLegendEntry &e) {
            return not e.marker.has_value() and ownMarkerColour(
                                                    e.sample == LegendSample::LINE_AND_MARKER,
                                                    e.line_colour,
                                                    e.marker_colour
                                                );
        };
        for(const auto &e : entries | std::views::filter(own_marker)) {
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access) -- own_marker checked it
            const std::string_view marker = scriptColour(*e.marker_colour).hex;
            result << "_sample_" << e.series << " = " << sample(e) << '\n'
                   << "_sample_" << e.series << ".set_markerfacecolor(\"" << marker << "\")" << '\n'
                   << "_sample_" << e.series << ".set_markeredgecolor(\"" << marker << "\")"
                   << '\n';
        }
        result << "ax.legend(handles=[";
        for(const auto &[i, e] : Gem::Common::enumerate(entries)) {
            result << (i == 0 ? "" : ", ");
            if(e.marker.has_value()) {
                result << "_marker_" << *e.marker;
            }
            else {
                result << (own_marker(e) ? "_sample_" + std::to_string(e.series) : sample(e));
            }
        }
        result << "], labels=[";
        for(const auto &[i, e] : Gem::Common::enumerate(entries)) {
            result << (i == 0 ? "" : ", ") << "\"" << backslashEscape(e.label) << "\"";
        }
        result << "]";
        // AUTO on a 3-d Axes is the upper left: matplotlib's "best" place is computed in the
        // flat projection and put the legend over the box and the axis labels.
        std::string location{matplotlibLegendLocation(plot_pad.legend_place)};
        if(location.empty() and three_d) {
            location = "upper left";
        }
        if(not location.empty()) {
            result << ", loc=\"" << location << "\"";
        }
        if(plot_pad.legend_place == LegendPosition::OUTSIDE_RIGHT) {
            // Beside the Axes, its top level with theirs; tight_layout() narrows the Axes.
            result << ", bbox_to_anchor=(1.02, 1.0), borderaxespad=0.0";
        }
        result << ")" << '\n';
    }
    return result.str();
}

/**
 * @brief Emit the matplotlib plotting call(s) for ONE series into the named Axes `ax`. The data are
 * written as inline Python list literals; `ax` is a 2-d Axes for a 2-d graph or a histogram, a 3-d Axes
 * for a 3-d or 4-d graph. `fig` is the figure name (used for the colour bar of GRAPH_4D and HIST_2D). All statements are emitted at
 * column 0 -- Python is whitespace-sensitive, so no indentation is applied. @p place is the series'
 * place in a pad that holds several: 3-d points, which are red otherwise, then have its colour.
 */
std::string
// NOLINTNEXTLINE(readability-function-size) -- one switch over the plot kinds, each case the call that draws it
mplPlotCall(
    const PadSeries &p,
    PlotKind k,
    const std::string &ax,
    const std::string &fig,
    std::optional<std::size_t> exported,
    std::optional<std::size_t> place
) {
    GClassicStream call;
    const std::string label = backslashEscape(p.spec.name);
    // Columns in the order of the spec's columns; histogram bin counts come from the same spec. A
    // graph with errors stores (x, ex, y, ey) -> errorbar wants x, y with xerr/yerr.
    const auto &cols = p.columns;
    const GPlotSpec &spec = p.spec;
    // A column as the script holds it: a list literal, or the column of the series' exported array.
    const auto column = [&cols, exported](std::size_t c) {
        return exported.has_value() ? std::format(R"(_data["series_{}"][:, {}])", *exported, c)
                                    : bracketedRow(cols[c]);
    };
    // How the series is drawn: the one description its legend sample comes from as well.
    const GDrawStyle style = scriptStyle(p);
    switch(k) {
    case PlotKind::GRAPH_2D: {
        if(style.fill) {
            call << "_a = " << ax << ".fill_between(" << column(0) << ", " << column(1)
                 << ", label=\"" << label << "\")" << '\n'
                 << "_c = _a.get_facecolor()[0]" << '\n';
        }
        else {
            call << "_a = " << ax << ".plot(" << column(0) << ", " << column(1)
                 << mplLineAndMarker(style) << mplColourArguments(style) << ", label=\"" << label
                 << "\"" << lineWidthArgument(p) << ")" << '\n'
                 << "_c = _a[0].get_color()" << '\n';
        }
    } break;
    case PlotKind::GRAPH_2D_ERR: {
        // A format string cannot say every line style, and a style given twice draws a warning:
        // a dashed line is given by the keywords alone.
        const std::string format = (style.line and style.line_style != LineStyle::STRAIGHT)
                                     ? "\"\"" + mplLineAndMarker(style)
                                     : "\"" + std::string(mplFormat(style)) + "\"";
        call << "_a = " << ax << ".errorbar(" << column(0) << ", " << column(2)
             << ", xerr=" << column(1) << ", yerr=" << column(3) << ", fmt=" << format
             << mplColourArguments(style) << ", label=\"" << label << "\"" << lineWidthArgument(p)
             << ")" << '\n'
             << "_c = _a[0].get_color()" << '\n';
    } break;
    case PlotKind::GRAPH_3D: {
        if(const SurfaceProjection proj = projectionOf(p); proj != SurfaceProjection::NONE) {
            // A surface over the scattered (x, y) points, and the same colour map as filled
            // contours on the floor or ceiling of the box; the z range is pinned to the data so
            // the map lies exactly at its minimum or maximum.
            const auto [z_lo, z_hi] = surfaceRange(cols[2]);
            const double plane = (proj == SurfaceProjection::FLOOR) ? z_lo : z_hi;
            // matplotlib sorts 3-d artists by a computed depth, which puts a map and a path drawn
            // at the same height in arbitrary order; a fixed order is used instead: the map, then
            // the surface, then the pad's overlays (default zorder 2), which therefore stay visible.
            call << ax << ".computed_zorder = False" << '\n'
                 << "_x = " << column(0) << '\n'
                 << "_y = " << column(1) << '\n'
                 << "_z = " << column(2) << '\n';
            if(drawsSurface(p)) {
                call << "_surf = " << ax
                     << ".plot_trisurf(_x, _y, _z, cmap=\"viridis\", linewidth=0, alpha=0.85, "
                        "zorder=1, label=\""
                     << label << "\")" << '\n';
            }
            call << ax << ".tricontourf(_x, _y, _z, zdir=\"z\", offset=" << plane
                 << ", levels=20, cmap=\"viridis\", zorder=0)" << '\n'
                 << ax << ".set_zlim(" << z_lo << ", " << z_hi << ")" << '\n';
            if(drawsSurface(p)) {
                call << fig << ".colorbar(_surf, ax=" << ax << ", shrink=0.6)" << '\n';
            }
            call << "_c = matplotlib.colormaps[\"viridis\"](0.5)" << '\n';
        }
        else if(style.colour_map) {
            // A colour-mapped surface of its own drawing arguments (ROOT's SURF, COL, ...).
            call << "_surf = " << ax << ".plot_trisurf(" << column(0) << ", " << column(1) << ", "
                 << column(2) << ", cmap=\"viridis\", linewidth=0, alpha=0.85, zorder=1)" << '\n'
                 << fig << ".colorbar(_surf, ax=" << ax << ", shrink=0.6)" << '\n'
                 << "_c = matplotlib.colormaps[\"viridis\"](0.5)" << '\n';
        }
        else {
            if(castsFloorShadow(p)) {
                // The points' shadows on the floor, small and grey, drawn before the points.
                call << ax << ".scatter(" << column(0) << ", " << column(1) << ", zs=" << ax
                     << ".get_zlim()[0], s=2, c=\"0.6\", zorder=1)" << '\n';
            }
            // Points (in their own colour or that of their place, as ROOT draws them), a line through
            // them, or a line alone.
            std::string colour = mplColourArguments(style);
            if(colour.empty() and not style.line) {
                colour = std::format(R"(, color="{}")", placeColour(place.value_or(1)).script.hex);
            }
            call << "_a = " << ax << ".plot(" << column(0) << ", " << column(1) << ", " << column(2)
                 << mplLineAndMarker(style) << (style.markers ? ", markersize=3" : "") << colour
                 << lineWidthArgument(p) << ", label=\"" << label << "\", zorder=2)" << '\n'
                 << "_c = _a[0].get_color()" << '\n';
        }
    } break;
    case PlotKind::GRAPH_4D: {
        // 3-d scatter coloured by the w-component, with a colourbar.
        call << "_sc = " << ax << ".scatter(" << column(0) << ", " << column(1) << ", " << column(2)
             << ", c=" << column(3) << R"(, cmap="viridis", label=")" << label << "\")" << '\n'
             << fig << ".colorbar(_sc, ax=" << ax << ")" << '\n'
             << "_c = matplotlib.colormaps[\"viridis\"](0.5)" << '\n';
    } break;
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I: {
        // A 1-d histogram of the raw samples (whole numbers for HIST_1I); same matplotlib call.
        // A histogram spec always carries its bin counts; the fallback is unreachable
        call << "_a = " << ax << ".hist(" << column(0)
             << ", bins=" << spec.n_bins_x.value_or(DEFAULT_N_BINS) << rangeArgument(spec, false)
             << ", label=\"" << label << "\")" << '\n'
             << "_c = _a[2][0].get_facecolor()" << '\n';
    } break;
    case PlotKind::HIST_2D: {
        // A histogram spec always carries its bin counts; the fallbacks are unreachable
        call << "_h = " << ax << ".hist2d(" << column(0) << ", " << column(1) << ", bins=["
             << spec.n_bins_x.value_or(DEFAULT_N_BINS) << ", "
             << spec.n_bins_y.value_or(DEFAULT_N_BINS) << "]" << rangeArgument(spec, true) << ")"
             << '\n'
             << fig << ".colorbar(_h[3], ax=" << ax << ")" << '\n'
             << "_c = matplotlib.colormaps[\"viridis\"](0.5)" << '\n';
    } break;
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        break; // refused by scriptKindOf()
    }
    return call.str();
}

/**
 * @brief The statements that take from the arrays of an export, which hold every row, the points of best
 * w of each 4-d graph that asks for them (GPlotSpec::n_best), the best first, as drawable() does
 */
std::string mplBestRows(const PlotDocument &document) {
    GClassicStream out;
    for(const PlotPad &pad : document.pads) {
        for(const PadSeries &p : pad.series) {
            if(p.place.has_value() and p.spec.n_best.has_value()) {
                const std::string array = std::format(R"(_data["series_{}"])", *p.place);
                out << array << " = " << array << "[numpy.argsort("
                    << (p.spec.small_w_large_marker.value_or(true) ? "" : "-") << array
                    << "[:, 3], kind=\"stable\")[:" << *p.spec.n_best << "]]" << '\n';
            }
        }
    }
    return out.str();
}

} // anonymous namespace

/******************************************************************************/
/**
 * The script of a document (see the declaration): per pad an Axes (a 3-d Axes for the 3-d graphs),
 * its axis labels and title, and its series drawn into it. For a data export
 * (ScriptData::EXPORT) a series reads its columns from `_data["series_<k>"]`, k its
 * place in the document (PadSeries::place), so the script draws the export's arrays.
 */
// NOLINTNEXTLINE(readability-function-size) -- one script, emitted line by line in the order Python runs it
std::string emitMatplotlib(const PlotDocument &document, ScriptData data) {
    // The array of the export a series is read from; none for a script that holds its data
    const auto exported = [data](const PadSeries &s) {
        return data == ScriptData::EXPORT ? s.place : std::nullopt;
    };
    const std::size_t cols = document.canvas.x_div;
    const std::size_t rows = document.canvas.y_div;
    const std::size_t max_plots = cols * rows;

    GClassicStream result;

    // Validate ALL series (and their overlays) up front, so a partial script is never produced for
    // an unsupported kind; a 2-d and a 3-d series cannot share one pad (one is a flat Axes, the other an mplot3d Axes).
    validateScriptPads(document.pads, MATPLOTLIB_BACKEND);
    warnPadOverflow(
        MATPLOTLIB_BACKEND.where,
        document.canvas.label,
        document.pads.size(),
        max_plots
    );

    // NOTE: Python is whitespace-sensitive, so every statement below is emitted at column 0 (the
    // canvas's indentation does not apply to a Python script).

    // A pad is five inches wide, half as much again where a legend lies beside an Axes: there
    // tight_layout() narrows the Axes by the legend's width.
    const bool legend_beside = std::ranges::any_of(document.pads, [](const PlotPad &pad) {
        return pad.legend_place == LegendPosition::OUTSIDE_RIGHT and not pad.legend.empty();
    });
    const double pad_width = legend_beside ? 7.5 : 5.;

    // Script preamble: select the headless Agg backend BEFORE importing pyplot, then create the
    // figure. Pads are added individually via fig.add_subplot(rows, cols, idx[, projection='3d']) so a
    // 3-d pad gets an mplot3d Axes while 2-d pads stay flat -- a single plt.subplots() grid cannot mix
    // the two.
    if(data == ScriptData::EXPORT) {
        // The export holds every row, the figure only those that can be drawn (see drawable())
        result << "import numpy" << '\n'
               << "_data = {k: v[numpy.isfinite(v).all(axis=1)] for k, v in _data.items()"
                  " if k.startswith(\"series_\")}"
               << '\n';
        result << mplBestRows(document);
    }
    result << "import matplotlib" << '\n'
           << "matplotlib.use(\"Agg\")" << '\n'
           << "import matplotlib.pyplot as plt" << '\n'
           << "from matplotlib.lines import Line2D" << '\n'
           << "from matplotlib.patches import Patch" << '\n'
           << "from mpl_toolkits.mplot3d import Axes3D  # noqa: F401 (registers the 3d projection)"
           << '\n'
           << '\n'
           // A legend sample made from the pad's legend description: a line (in the series' width
           // and style), markers, both, or a filled box, in the colour its series is drawn in.
           << "def _legend_sample(colour, sample, width, style):" << '\n'
           << R"(    if sample in ("FILL", "COLOUR_MAP"):)" << '\n'
           << "        return Patch(facecolor=colour)" << '\n'
           << R"(    line = sample in ("LINE", "LINE_AND_MARKER"))" << '\n'
           << R"(    marker = sample in ("MARKER", "LINE_AND_MARKER"))" << '\n'
           << "    extra = {\"linewidth\": width} if width > 0 else {}" << '\n'
           << R"(    return Line2D([], [], color=colour, linestyle=style if line else "none",)"
           << R"( marker="o" if marker else "none", **extra))" << '\n'
           << '\n'
           << "fig = plt.figure(figsize=(" << (cols == 0 ? 1 : cols) * pad_width << ", "
           << (rows == 0 ? 1 : rows) * 4 << "))" << '\n';
    if(document.canvas.show_canvas_label) {
        result << "fig.suptitle(\"" << backslashEscape(document.canvas.label) << "\")" << '\n';
    }
    result << '\n';

    // Per pad: create the Axes with the right projection, set labels/title, then plot the pad's
    // series into it (the overlays on the same Axes).
    for(const auto &[idx, plot_pad] :
        Gem::Common::enumerate(document.pads) | std::views::take(max_plots)) {
        const PadSeries &p = plot_pad.primary();
        const std::size_t pad_idx =
            static_cast<std::size_t>(idx) + 1; // matplotlib subplot indices start at 1

        const PlotKind k = scriptKindOf(p, MATPLOTLIB_BACKEND);
        const bool three_d = isThreeDimensionalScript(k);

        result << "ax = fig.add_subplot(" << rows << ", " << cols << ", " << pad_idx
               << (three_d ? ", projection=\"3d\"" : "") << ")" << '\n';

        // Per-pad axis labels and title.
        result << "ax.set_xlabel(\"" << backslashEscape(p.spec.x_label) << "\")" << '\n'
               << "ax.set_ylabel(\"" << backslashEscape(p.spec.y_label) << "\")" << '\n';
        if(three_d) {
            result << "ax.set_zlabel(\"" << backslashEscape(p.spec.z_label) << "\")" << '\n';
        }
        // Logarithmic axes, for two-dimensional plots: matplotlib's 3-d axes do not support them.
        if(not three_d && p.spec.x_log) {
            result << "ax.set_xscale(\"log\")" << '\n';
        }
        if(not three_d && p.spec.y_log) {
            result << "ax.set_yscale(\"log\")" << '\n';
        }
        result << "ax.set_title(\"" << backslashEscape(padTitleOf(p)) << "\")" << '\n';

        // The primary series, then its overlays on the same Axes; the colour
        // each series is drawn in is kept for its legend sample.
        result << "_colours = []" << '\n';
        const bool shared = plot_pad.series.size() > 1;
        for(const auto &[pos, sp] : Gem::Common::enumerate(plot_pad.series)) {
            const auto place = shared ? std::optional(static_cast<std::size_t>(pos)) : std::nullopt;
            result << mplPlotCall(sp, k, "ax", "fig", exported(sp), place) << "_colours.append(_c)"
                   << '\n';
        }
        if(shared and k == PlotKind::HIST_2D) {
            // hist2d() sets the axes to the range of its own data: the last one's would remain
            const PadRange range = rangeOf(plot_pad);
            result << "ax.set_xlim(" << range.x.first << ", " << range.x.second << ")" << '\n'
                   << "ax.set_ylim(" << range.y.first << ", " << range.y.second << ")" << '\n';
        }
        result << mplMarkers(plot_pad, three_d);
        result << mplLegend(plot_pad, three_d);
        result << '\n';
    }

    result << "fig.tight_layout()" << '\n';

    return result.str();
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
