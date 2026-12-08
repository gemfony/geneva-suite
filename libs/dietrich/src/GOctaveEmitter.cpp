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
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <ostream>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, makeMember, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

/******************************************************************************/
/**
 * The Octave / MATLAB script file extension.
 *
 * @return The string ".m"
 */
std::string GOctaveEmitter::fileExtension() const {
    return {".m"};
}

namespace {

/** @brief The Octave backend, as the shared script driver (GPlotDetail.hpp) needs it */
constexpr ScriptBackend OCTAVE_BACKEND{
    .with_histograms = true,
    .where = "GOctaveEmitter::emitDocument()",
    .name = "Octave"
};

/******************************************************************************/
// Helpers backing the Octave / MATLAB backend. The classification / validation /
// column-literal skeleton is the shared script-backend driver in GPlotDetail.hpp;
// only the Octave-specific escaping and plotting calls live here. Everything emitted
// stays inside the Octave-and-MATLAB COMMON CORE (base functions only -- no toolboxes /
// packages), so a plain `octave` can run the script.

/**
 * @brief Escape a user string for a single-quoted Octave / MATLAB string literal: a
 * literal apostrophe doubles to '', and embedded newlines (which cannot appear inside a
 * single-line literal) become spaces. The result is always inserted between two `'`.
 */
std::string octaveEscape(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for(char const c : in) {
        switch(c) {
        case '\'':
            out += "''";
            break;
        case '\n':
        case '\r':
            out += ' ';
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

/** @brief Octave's marker for a marker shape (its pentagram stands for a star) */
std::string_view octMarker(Marker m) {
    switch(m) {
    case Marker::OPEN_CIRCLE:
    case Marker::CLOSED_CIRCLE:
        return "o";
    case Marker::OPEN_TRIANGLE:
    case Marker::CLOSED_TRIANGLE:
        return "^";
    case Marker::OPEN_STAR:
    case Marker::CLOSED_STAR:
        return "p";
    case Marker::NONE:
        break;
    }
    return "none";
}

/**
 * @brief The markers of a pad (padMarkers()), drawn after its data and outside its legend, each a
 * one-point plot without a line, and a label beside its point
 */
std::string octMarkers(const PlotPad &pad) {
    GClassicStream out;
    for(const auto &m : padMarkers(pad)) {
        const auto [r, g, b] = scriptColour(m.colour).rgb;
        GClassicStream colour;
        colour << "[" << r << " " << g << " " << b << "]";
        if(m.shape != Marker::NONE) {
            out << (m.z.has_value() ? "plot3(" : "plot(") << markerCoordinates(m, ", ")
                << ", 'LineStyle', 'none', 'Marker', '" << octMarker(m.shape) << "', 'MarkerSize', "
                << 6. * m.size << ", 'Color', " << colour.str() << ", 'MarkerFaceColor', "
                << (isOpenMarker(m.shape) ? std::string{"'none'"} : colour.str()) << ");" << '\n';
        }
        if(not m.label.empty()) {
            // Octave has no offset for a text, so leading spaces keep it off the marker: two
            // per unit of the marker's size.
            const auto gap = static_cast<std::size_t>(2. * std::ceil(std::max(m.size, 1.)));
            out << "text(" << markerCoordinates(m, ", ") << ", '" << std::string(gap, ' ')
                << octaveEscape(m.label) << "', 'Color', " << colour.str() << ");" << '\n';
        }
    }
    return out.str();
}

/** @brief The property for a line width that was set (", 'LineWidth', N"), or nothing */
std::string lineWidthArgument(const PadSeries &p) {
    const std::uint32_t width = p.spec.line_width.value_or(0);
    return width > 0 ? ", 'LineWidth', " + std::to_string(width) : std::string{};
}

/** @brief Octave's name of a legend corner ('southeast', ...); AUTO has none */
std::string_view octaveLegendLocation(LegendPosition position) {
    switch(position) {
    case LegendPosition::TOP_LEFT:
        return "northwest";
    case LegendPosition::TOP_RIGHT:
        return "northeast";
    case LegendPosition::BOTTOM_LEFT:
        return "southwest";
    case LegendPosition::BOTTOM_RIGHT:
        return "southeast";
    case LegendPosition::CENTER_RIGHT:
        return "east";
    case LegendPosition::AUTO:
    case LegendPosition::FREEST: // FREEST is resolved before (PlotPad::legend_place)
        break;
    }
    return {};
}

/**
 * @brief Octave's line style of a LineStyle: "-", "--", ":" or "-.". Octave has no long dashes,
 * so a long-dashed style is refused rather than drawn as a short one.
 */
std::string_view octaveLineStyle(LineStyle line_style) {
    // In the order of LineStyle's values, STRAIGHT (1) to LONG_DASHED (7); empty: none in Octave
    static constexpr std::array<std::string_view, 7> STYLES{"-", "--", ":", "-.", "", "", ""};
    if(const auto style = STYLES.at(static_cast<std::size_t>(line_style) - 1); not style.empty()) {
        return style;
    }
    throw GException(
        GErrorStreamer() << "GOctaveEmitter: Octave has no line style \""
                         << Gem::Common::enumName(line_style)
                         << "\" (its styles are STRAIGHT, SHORT_DASHED, DOTTED and SHORT_DASH_DOT)"
                         << '\n'
    );
}

/**
 * @brief Octave's line specification of a style: its line in its style ("-", "--", ...) with "o"
 * for markers, or "o" alone (also for a style of neither, which no plotter reports)
 */
std::string octaveFormat(const GDrawStyle &style) {
    if(style.line) {
        return std::string(octaveLineStyle(style.line_style)) + (style.markers ? "o" : "");
    }
    return "o";
}

/**
 * @brief The start of a linspace() call for a histogram's bin edges along one axis: over the
 * fixed range when the histogram has one, else from the smallest to the largest of the samples
 * held in @p samples; the caller appends the number of edges and the closing parenthesis.
 */
std::string
octaveEdges(const std::optional<std::tuple<double, double>> &range, const std::string &samples) {
    GClassicStream out;
    if(range.has_value()) {
        out << "linspace(" << std::get<0>(*range) << ", " << std::get<1>(*range) << ", ";
    }
    else {
        out << "linspace(min(" << samples << "), max(" << samples << "), ";
    }
    return out.str();
}

/**
 * @brief Emit the Octave plotting call(s) for ONE plotter into the current subplot (a
 * `hold on` is already in effect, so secondaries overlay). Data are written as inline
 * row-vector literals; bin counts come from the plot spec. The calls end with `c_`, the colour
 * the series is drawn in, for its legend sample. The plotted objects carry no name: the legend
 * is built from samples of its own (with the gnuplot toolkit a named object would enter the
 * key a second time).
 */
// NOLINTNEXTLINE(readability-function-size) -- one switch over the plot kinds, each case the call that draws it
std::string octPlotCall(const PadSeries &p, PlotKind k) {
    GClassicStream call;
    // Columns in storage order (see plotSpec().columns). GGraph2ED's stored order is
    // (x, ex, y, ey).
    const auto &cols = p.columns;
    const GPlotSpec &spec = p.spec;
    // How the series is drawn: the one description its legend sample comes from as well.
    const GDrawStyle style = scriptStyle(p);
    switch(k) {
    case PlotKind::GRAPH_2D: {
        if(style.fill) {
            call << "h_ = area(" << bracketedRowCol(cols[0]) << ", " << bracketedRowCol(cols[1])
                 << ");" << '\n'
                 << "c_ = get(h_, 'FaceColor');" << '\n'
                 << "if ischar(c_), co_ = get(gca, 'ColorOrder'); c_ = co_(1, :); end" << '\n';
        }
        else {
            call << "h_ = plot(" << bracketedRowCol(cols[0]) << ", " << bracketedRowCol(cols[1])
                 << ", '" << octaveFormat(style) << "'" << lineWidthArgument(p) << ");" << '\n'
                 << "c_ = get(h_, 'Color');" << '\n';
        }
    } break;
    case PlotKind::GRAPH_2D_ERR: {
        // Y-error bars only: a single errorbar() carrying BOTH x- and y-error is not
        // portable across base Octave and MATLAB, so the x-error column is omitted here.
        call << "h_ = errorbar(" << bracketedRowCol(cols[0]) << ", " << bracketedRowCol(cols[2])
             << ", " << bracketedRowCol(cols[3]) << ", '" << octaveFormat(style) << "'"
             << lineWidthArgument(p) << ");" << '\n'
             << "c_ = get(h_, 'Color');" << '\n';
    } break;
    case PlotKind::GRAPH_3D: {
        if(const SurfaceProjection proj = projectionOf(p); proj != SurfaceProjection::NONE) {
            // A triangulated surface over the scattered (x, y) points, and the same colour map
            // as a flat triangulation at the floor or ceiling of the box (coloured by z); the z
            // range is pinned to the data so the map lies exactly at its minimum or maximum.
            auto [z_lo, z_hi] = columnRange(cols[2]);
            if(not(z_hi > z_lo)) {
                z_hi = z_lo + 1.; // a flat surface still needs a z range to be drawn in
            }
            const double plane = (proj == SurfaceProjection::FLOOR) ? z_lo : z_hi;
            call << "x_ = " << bracketedRowCol(cols[0]) << ";" << '\n'
                 << "y_ = " << bracketedRowCol(cols[1]) << ";" << '\n'
                 << "z_ = " << bracketedRowCol(cols[2]) << ";" << '\n'
                 << "t_ = delaunay(x_, y_);" << '\n';
            if(drawsSurface(p)) {
                call << "trisurf(t_, x_, y_, z_, 'EdgeColor', 'none');" << '\n';
            }
            call << "trisurf(t_, x_, y_, " << plane
                 << " * ones(size(z_)), z_, 'EdgeColor', 'none');" << '\n'
                 << "zlim([" << z_lo << " " << z_hi << "]);" << '\n';
            if(drawsSurface(p)) {
                call << "colorbar;" << '\n';
            }
            call << "view(3);" << '\n' << "cm_ = colormap(); c_ = cm_(round(end / 2), :);" << '\n';
        }
        else if(style.colour_map) {
            // A colour-mapped surface of its own drawing arguments (ROOT's SURF, COL, ...).
            call << "x_ = " << bracketedRowCol(cols[0]) << ";" << '\n'
                 << "y_ = " << bracketedRowCol(cols[1]) << ";" << '\n'
                 << "z_ = " << bracketedRowCol(cols[2]) << ";" << '\n'
                 << "trisurf(delaunay(x_, y_), x_, y_, z_, 'EdgeColor', 'none');" << '\n'
                 << "colorbar;" << '\n'
                 << "view(3);" << '\n'
                 << "cm_ = colormap(); c_ = cm_(round(end / 2), :);" << '\n';
        }
        else {
            if(castsFloorShadow(p)) {
                // The points' shadows on the floor, small and grey, drawn before the points.
                call << "xs_ = " << bracketedRowCol(cols[0]) << ";" << '\n'
                     << "ys_ = " << bracketedRowCol(cols[1]) << ";" << '\n'
                     << "zl_ = zlim();" << '\n'
                     << "plot3(xs_, ys_, zl_(1) * ones(size(xs_)), '.', 'Color', [0.6 0.6 0.6], "
                        "'MarkerSize', 4);"
                     << '\n';
            }
            // Points (red, as ROOT draws them), a line through them, or a line alone.
            call << "h_ = plot3(" << bracketedRowCol(cols[0]) << ", " << bracketedRowCol(cols[1])
                 << ", " << bracketedRowCol(cols[2]) << ", '" << octaveFormat(style) << "'"
                 << (style.line ? "" : ", 'Color', 'r'")
                 << (style.markers ? ", 'MarkerSize', 3" : "") << lineWidthArgument(p) << ");"
                 << '\n'
                 << "c_ = get(h_, 'Color');"
                 << '\n'
                 // With `hold on` already in effect Octave keeps the flat 2-d view, so a 3-d
                 // curve would be drawn as its x-y shadow; the 3-d view is requested explicitly.
                 << "view(3);" << '\n';
        }
    } break;
    case PlotKind::GRAPH_4D: {
        // 3-d scatter coloured by the w-component, with a colourbar.
        call << "scatter3(" << bracketedRowCol(cols[0]) << ", " << bracketedRowCol(cols[1]) << ", "
             << bracketedRowCol(cols[2]) << ", 36, " << bracketedRowCol(cols[3]) << ", 'filled');"
             << '\n'
             << "colorbar;" << '\n'
             << "cm_ = colormap(); c_ = cm_(round(end / 2), :);" << '\n';
    } break;
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I: {
        // A 1-d histogram of the raw samples (float64 or int32); same base call.
        // A histogram spec always carries its bin counts; the fallback is unreachable
        if(spec.range_x.has_value()) {
            // Binned over the fixed range: hist() takes the bin centres, and the samples outside
            // the range are left out (hist() would count them into the outermost bins).
            call << "e_ = " << octaveEdges(spec.range_x, "")
                 << spec.n_bins_x.value_or(DEFAULT_N_BINS) + 1 << ");" << '\n'
                 << "d_ = " << bracketedRowCol(cols[0]) << "; d_ = d_(d_ >= e_(1) & d_ <= e_(end));"
                 << '\n'
                 << "hist(d_, (e_(1:end - 1) + e_(2:end)) / 2);" << '\n';
        }
        else {
            call << "hist(" << bracketedRowCol(cols[0]) << ", "
                 << spec.n_bins_x.value_or(DEFAULT_N_BINS) << ");" << '\n';
        }
        call << "b_ = findobj(gca, 'Type', 'patch'); c_ = get(b_(1), 'FaceColor');"
             << '\n'
             // bars coloured from the colour map name no colour of their own
             << "if ischar(c_), cm_ = colormap(); c_ = cm_(round(end / 2), :); end" << '\n';
    } break;
    case PlotKind::HIST_2D: {
        // A base-only 2-d histogram: bin x and y with histc over linspace edges, sum
        // the counts with accumarray, and draw the grid with imagesc (hist3 is avoided
        // -- it needs the statistics toolbox / package).
        call << "hx_ = " << bracketedRowCol(cols[0]) << "; hy_ = " << bracketedRowCol(cols[1])
             << ";" << '\n'
             << "nbx_ = " << spec.n_bins_x.value_or(DEFAULT_N_BINS)
             << "; nby_ = " << spec.n_bins_y.value_or(DEFAULT_N_BINS) << ";" << '\n'
             << "ex_ = " << octaveEdges(spec.range_x, "hx_") << "nbx_ + 1); "
             << "ey_ = " << octaveEdges(spec.range_y, "hy_") << "nby_ + 1);"
             << '\n'
             // Samples outside a fixed range are left out, as ROOT leaves them out.
             << "in_ = hx_ >= ex_(1) & hx_ <= ex_(end) & hy_ >= ey_(1) & hy_ <= ey_(end); "
             << "hx_ = hx_(in_); hy_ = hy_(in_);" << '\n'
             << "[~, bx_] = histc(hx_, ex_); [~, by_] = histc(hy_, ey_);" << '\n'
             << "bx_ = min(max(bx_, 1), nbx_); by_ = min(max(by_, 1), nby_);" << '\n'
             << "cnt_ = accumarray([bx_(:), by_(:)], 1, [nbx_, nby_]);" << '\n'
             << "imagesc([ex_(1) ex_(end)], [ey_(1) ey_(end)], cnt_'); axis xy; colorbar;" << '\n'
             << "cm_ = colormap(); c_ = cm_(round(end / 2), :);" << '\n';
    } break;
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        break; // refused by scriptKindOf()
    }
    return call.str();
}

} // anonymous namespace

/******************************************************************************/
/**
 * Emits a self-contained Octave / MATLAB (.m) script for the graph plotters (GGraph2D /
 * GGraph2ED / GGraph3D / GGraph4D) and the histogram plotters (GHistogram1D /
 * GHistogram1I / GHistogram2D). Any other plotter type (e.g. a function plotter) triggers a clear
 * GException. The script creates a figure and one `subplot` per pad, sets each
 * pad's axis labels and title and plots the pad's primary-and-secondary plotters into it
 * (with `hold on`). Only base Octave-and-MATLAB functions are used. It deliberately ends
 * WITHOUT a `print` / `saveas`, so it is terminal-agnostic: a validity harness (or the
 * caller) appends its own `print('-dpng', 'out.png')`.
 *
 * @param gpd The designer holding the plotters and canvas configuration
 * @return The complete Octave / MATLAB script as a string
 */
std::string GOctaveEmitter::emitDocument(const GPlotDesigner &gpd) const {
    return emitOctave(documentOf(gpd, gpd.plotters_cnt_, gpd.c_x_div_, gpd.c_y_div_));
}

/******************************************************************************/
/**
 * The script of a document (see GOctaveEmitter::emitDocument()).
 *
 * @param document The document
 * @return The script
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one script, emitted line by line in the order Octave runs it
std::string emitOctave(const PlotDocument &document) {
    const std::size_t cols = document.canvas.x_div;
    const std::size_t rows = document.canvas.y_div;
    const std::size_t max_plots = cols * rows;

    GClassicStream result;

    // Validate ALL plotters (and their secondaries) up front, so a partial script is
    // never produced for an unsupported plotter type; a 2-d and a 3-d plotter cannot
    // share one pad.
    validateScriptPads(document.pads, OCTAVE_BACKEND);
    warnPadOverflow(OCTAVE_BACKEND.where, document.canvas.label, document.pads.size(), max_plots);

    // Preamble: the canvas title as a leading comment (sgtitle is version-fragile, so it is
    // not emitted as a call; a figure that leaves the title out therefore looks the same), then
    // the figure.
    result << "% Canvas: " << octaveEscape(document.canvas.label) << '\n'
           << "figure();" << '\n'
           << '\n';

    // Per pad: select the subplot, set labels/title, then plot the pad's primary-and-
    // secondary plotters into it (secondaries overlay via the active `hold on`).
    for(const auto &[idx, plot_pad] :
        Gem::Common::enumerate(document.pads) | std::views::take(max_plots)) {
        const PadSeries &p = plot_pad.primary();
        const std::size_t pad_idx = static_cast<std::size_t>(idx) + 1; // subplot indices start at 1

        const PlotKind k = scriptKindOf(p, OCTAVE_BACKEND);
        const bool three_d = isThreeDimensionalScript(k);

        result << "subplot(" << rows << ", " << cols << ", " << pad_idx << "); hold on;" << '\n';

        // Per-pad axis labels and title.
        result << "xlabel('" << octaveEscape(p.spec.x_label) << "');" << '\n'
               << "ylabel('" << octaveEscape(p.spec.y_label) << "');" << '\n';
        if(three_d) {
            result << "zlabel('" << octaveEscape(p.spec.z_label) << "');" << '\n';
        }
        if(p.spec.x_log) {
            result << "set(gca, 'XScale', 'log');" << '\n';
        }
        if(p.spec.y_log) {
            result << "set(gca, 'YScale', 'log');" << '\n';
        }
        result << "title('" << octaveEscape(padTitleOf(p)) << "');" << '\n';

        // The primary plotter, then any secondary plotters overlaid in the same pad; the colour
        // each series is drawn in is kept for its legend sample.
        result << "cs_ = {};" << '\n' << octPlotCall(p, k) << "cs_{end + 1} = c_;" << '\n';
        for(const auto &sp : plot_pad.series | std::views::drop(1)) {
            result << octPlotCall(sp, scriptKindOf(sp, OCTAVE_BACKEND)) << "cs_{end + 1} = c_;"
                   << '\n';
        }
        result << octMarkers(plot_pad);
        // The legend the description lists (scriptLegendEntries()). Its samples are line objects
        // of their own, drawn at no point (NaN) in the series' colour as the description says --
        // a line, markers, both, or a filled square for a fill or a colour map -- and handed to
        // legend() with the texts, so that no object that is not listed can enter and a series whose own object
        // carries no name (a map, a histogram) is listed all the same.
        if(const auto entries = scriptLegendEntries(plot_pad); not entries.empty()) {
            result << "s_ = [];" << '\n';
            for(const auto &e : entries) {
                const std::string colour = "cs_{" + std::to_string(e.series + 1) + "}";
                if(e.sample == LegendSample::FILL or e.sample == LegendSample::COLOUR_MAP) {
                    // A filled square marker: with the gnuplot toolkit (the suite's and the manual's
                    // renderer) a patch without data never reaches the key, a line object does.
                    result << "s_(end + 1) = "
                           << (three_d ? "plot3(NaN, NaN, NaN" : "plot(NaN, NaN")
                           << ", 'LineStyle', 'none', 'Marker', 's', 'MarkerSize', 10, "
                              "'MarkerFaceColor', "
                           << colour << ", 'MarkerEdgeColor', " << colour << ");" << '\n';
                }
                else {
                    const bool line = e.sample != LegendSample::MARKER;
                    const bool marker = e.sample != LegendSample::LINE;
                    result << "s_(end + 1) = "
                           << (three_d ? "plot3(NaN, NaN, NaN" : "plot(NaN, NaN")
                           << ", 'LineStyle', '" << (line ? octaveLineStyle(e.line_style) : "none")
                           << "', 'Marker', '" << (marker ? "o" : "none") << "', 'Color', "
                           << colour
                           << (e.line_width > 0 ? ", 'LineWidth', " + std::to_string(e.line_width)
                                                : std::string{})
                           << ");" << '\n';
                }
            }
            result << "legend(s_, {";
            for(const auto &[i, e] : Gem::Common::enumerate(entries)) {
                result << (i == 0 ? "" : ", ") << "'" << octaveEscape(e.label) << "'";
            }
            result << "});" << '\n';
            // AUTO on a 3-d pad is the upper left, as in the other backends (Octave's default, the
            // upper right, lies over the box).
            std::string location{octaveLegendLocation(plot_pad.legend_place)};
            if(location.empty() and three_d) {
                location = "northwest";
            }
            if(not location.empty()) {
                result << "legend('location', '" << location << "');" << '\n';
            }
        }
        result << '\n';
    }

    return result.str();
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
