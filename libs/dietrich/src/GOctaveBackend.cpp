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
#include <algorithm>
#include <array>
#include <cmath>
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

/** @brief The Octave backend, as the shared script driver (GPlotDetail.hpp) needs it */
constexpr ScriptBackend OCTAVE_BACKEND{
    .with_histograms = true,
    .where = "the Octave backend",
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
 * @brief A colour as an Octave value: its red, green and blue in [0, 1], "[r g b]", each the
 * shortest text that reads back as its value, independent of the locale
 */
std::string octaveColour(Color c) {
    const auto [r, g, b] = scriptColour(c).rgb;
    return std::format("[{} {} {}]", r, g, b);
}

/**
 * @brief The markers of a pad (padMarkers()), drawn after its data, each a one-point plot without a
 * line, and a label beside its point; on a flat subplot without their heights. A marker the legend
 * names is kept as `m_<place>_`, the legend's sample.
 */
std::string octMarkers(const PlotPad &pad, bool three_d) {
    GClassicStream out;
    for(const auto &[pos, m] : Gem::Common::enumerate(padMarkers(pad))) {
        const std::string colour = octaveColour(m.colour);
        if(m.shape != Marker::NONE) {
            if(isLegendLabel(m.legend_label)) {
                out << "m_" << pos << "_ = ";
            }
            out << (three_d ? "plot3(" : "plot(") << markerCoordinates(m, three_d, ", ")
                << ", 'LineStyle', 'none', 'Marker', '" << octMarker(m.shape) << "', 'MarkerSize', "
                << 6. * m.size << ", 'Color', " << colour << ", 'MarkerFaceColor', "
                << (isOpenMarker(m.shape) ? std::string{"'none'"} : colour) << ");" << '\n';
        }
        if(not m.label.empty()) {
            // Octave has no offset for a text, so leading spaces keep it off the marker: two
            // per unit of the marker's size.
            const auto gap = static_cast<std::size_t>(2. * std::ceil(std::max(m.size, 1.)));
            out << "text(" << markerCoordinates(m, three_d, ", ") << ", '" << std::string(gap, ' ')
                << octaveEscape(m.label) << "', 'Color', " << colour << ");" << '\n';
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
    case LegendPosition::OUTSIDE_RIGHT:
        return "northeastoutside";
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
        GErrorStreamer() << "the Octave backend: Octave has no line style \""
                         << Gem::Common::enumName(line_style)
                         << "\" (its styles are STRAIGHT, SHORT_DASHED, DOTTED and SHORT_DASH_DOT)"
                         << '\n'
    );
}

/**
 * @brief Octave's line specification of a style: its line in its style ("-", "--", ...) with "o"
 * for markers, or "o" alone (also for a style of neither, whose markers octaveColourArguments()
 * switches off)
 */
std::string octaveFormat(const GDrawStyle &style) {
    if(style.line) {
        return std::string(octaveLineStyle(style.line_style)) + (style.markers ? "o" : "");
    }
    return "o";
}

/**
 * @brief The arguments of a series' colours of its own: the line's colour (or, without a line, the
 * markers') as the series' 'Color', and the markers' outline where it differs from the line's;
 * empty for a series drawn in the colour Octave gives it. A series of neither line nor markers (a pad
 * without a point to draw) gets no marker.
 */
std::string octaveColourArguments(const GDrawStyle &style) {
    std::string args = style.line or style.markers ? "" : ", 'Marker', 'none'";
    if(const auto colour = style.line ? style.line_colour : style.marker_colour;
       colour.has_value()) {
        args += ", 'Color', " + octaveColour(*colour);
    }
    if(ownMarkerColour(style.line and style.markers, style.line_colour, style.marker_colour)) {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) -- ownMarkerColour() checked it
        args += ", 'MarkerEdgeColor', " + octaveColour(*style.marker_colour);
    }
    return args;
}

/**
 * @brief The start of a linspace() call for a histogram's bin edges along one axis: over the
 * fixed range when the histogram has one, else from the smallest to the largest of its samples, or
 * around them if they are all equal (opened()); the caller appends the number of edges and the
 * closing parenthesis.
 */
std::string octaveEdges(
    const std::optional<std::tuple<double, double>> &range,
    const std::vector<double> &samples
) {
    const auto [lo, hi] = range.has_value()
                            ? PadRange::Span{std::get<0>(*range), std::get<1>(*range)}
                            : opened(columnRange(samples));
    GClassicStream out;
    out << "linspace(" << lo << ", " << hi << ", ";
    return out.str();
}

/**
 * @brief Emit the Octave plotting call(s) for ONE series into the current subplot (a
 * `hold on` is already in effect, so overlays lie over the primary). Data are written as inline
 * row-vector literals; bin counts come from the plot spec. The calls end with `c_`, the colour
 * the series is drawn in, for its legend sample. The plotted objects carry no name: the legend
 * is built from samples of its own (with the gnuplot toolkit a named object would enter the
 * key a second time). @p place is the series' place in a pad that holds several: 3-d points and
 * 1-d histograms, which Octave draws in one colour, then have its colour.
 */
// NOLINTNEXTLINE(readability-function-size) -- one switch over the plot kinds, each case the call that draws it
std::string octPlotCall(const PadSeries &p, PlotKind k, std::optional<std::size_t> place) {
    GClassicStream call;
    // Columns in the order of the spec's columns; a graph with errors stores (x, ex, y, ey).
    const auto &cols = p.columns;
    const GPlotSpec &spec = p.spec;
    const auto place_colour = [](std::size_t at) {
        const auto [r, g, b] = placeColour(at).script.rgb;
        return std::format("[{} {} {}]", r, g, b);
    };
    // How the series is drawn: the one description its legend sample comes from as well.
    const GDrawStyle style = scriptStyle(p);
    switch(k) {
    case PlotKind::GRAPH_2D: {
        if(style.fill) {
            call << "h_ = area(" << bracketedRow(cols[0]) << ", " << bracketedRow(cols[1]) << ");"
                 << '\n'
                 << "c_ = get(h_, 'FaceColor');" << '\n'
                 << "if ischar(c_), co_ = get(gca, 'ColorOrder'); c_ = co_(1, :); end" << '\n';
        }
        else {
            call << "h_ = plot(" << bracketedRow(cols[0]) << ", " << bracketedRow(cols[1]) << ", '"
                 << octaveFormat(style) << "'" << lineWidthArgument(p)
                 << octaveColourArguments(style) << ");" << '\n'
                 << "c_ = get(h_, 'Color');" << '\n';
        }
    } break;
    case PlotKind::GRAPH_2D_ERR: {
        // A single errorbar() carrying both x- and y-error is not portable across base Octave and
        // MATLAB, so the x errors are lines of their own, one per point (a column of each matrix),
        // without caps.
        call << "h_ = errorbar(" << bracketedRow(cols[0]) << ", " << bracketedRow(cols[2]) << ", "
             << bracketedRow(cols[3]) << ", '" << octaveFormat(style) << "'" << lineWidthArgument(p)
             << octaveColourArguments(style) << ");" << '\n'
             << "c_ = get(h_, 'Color');" << '\n'
             << "x_ = " << bracketedRow(cols[0]) << "; dx_ = " << bracketedRow(cols[1])
             << "; y_ = " << bracketedRow(cols[2]) << ";" << '\n'
             << "plot([x_ - dx_; x_ + dx_], [y_; y_], '-', 'Color', c_" << lineWidthArgument(p)
             << ");" << '\n';
    } break;
    case PlotKind::GRAPH_3D: {
        if(const SurfaceProjection proj = projectionOf(p); proj != SurfaceProjection::NONE) {
            // A triangulated surface over the scattered (x, y) points, and the same colour map
            // as a flat triangulation at the floor or ceiling of the box (coloured by z); the z
            // range is pinned to the data so the map lies exactly at its minimum or maximum.
            const auto [z_lo, z_hi] = surfaceRange(cols[2]);
            const double plane = (proj == SurfaceProjection::FLOOR) ? z_lo : z_hi;
            call << "x_ = " << bracketedRow(cols[0]) << ";" << '\n'
                 << "y_ = " << bracketedRow(cols[1]) << ";" << '\n'
                 << "z_ = " << bracketedRow(cols[2]) << ";" << '\n'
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
            call << "x_ = " << bracketedRow(cols[0]) << ";" << '\n'
                 << "y_ = " << bracketedRow(cols[1]) << ";" << '\n'
                 << "z_ = " << bracketedRow(cols[2]) << ";" << '\n'
                 << "trisurf(delaunay(x_, y_), x_, y_, z_, 'EdgeColor', 'none');" << '\n'
                 << "colorbar;" << '\n'
                 << "view(3);" << '\n'
                 << "cm_ = colormap(); c_ = cm_(round(end / 2), :);" << '\n';
        }
        else {
            if(castsFloorShadow(p)) {
                // The points' shadows on the floor, small and grey, drawn before the points.
                call << "xs_ = " << bracketedRow(cols[0]) << ";" << '\n'
                     << "ys_ = " << bracketedRow(cols[1]) << ";" << '\n'
                     << "zl_ = zlim();" << '\n'
                     << "plot3(xs_, ys_, zl_(1) * ones(size(xs_)), '.', 'Color', [0.6 0.6 0.6], "
                        "'MarkerSize', 4);"
                     << '\n';
            }
            // Points (in their own colour or that of their place, as ROOT draws them), a line through
            // them, or a line alone.
            std::string colour = octaveColourArguments(style);
            if(colour.empty() and not style.line) {
                colour = ", 'Color', " + place_colour(place.value_or(1));
            }
            call << "h_ = plot3(" << bracketedRow(cols[0]) << ", " << bracketedRow(cols[1]) << ", "
                 << bracketedRow(cols[2]) << ", '" << octaveFormat(style) << "'" << colour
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
        // 3-d scatter coloured by the w-component, with a colourbar. The w values are a column (the
        // transpose '): of three values in a row Octave and MATLAB make one RGB colour.
        call << "scatter3(" << bracketedRow(cols[0]) << ", " << bracketedRow(cols[1]) << ", "
             << bracketedRow(cols[2]) << ", 36, " << bracketedRow(cols[3]) << "', 'filled');"
             << '\n'
             << "colorbar;" << '\n'
             << "cm_ = colormap(); c_ = cm_(round(end / 2), :);" << '\n';
    } break;
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I: {
        // A 1-d histogram of the raw samples (whole numbers for HIST_1I); same base call.
        // A histogram spec always carries its bin counts; the fallback is unreachable
        if(spec.range_x.has_value()) {
            // Binned over the fixed range: hist() takes the bin centres, and the samples outside
            // the range are left out (hist() would count them into the outermost bins).
            call << "e_ = " << octaveEdges(spec.range_x, cols[0])
                 << spec.n_bins_x.value_or(DEFAULT_N_BINS) + 1 << ");" << '\n'
                 << "d_ = " << bracketedRow(cols[0]) << "; d_ = d_(d_ >= e_(1) & d_ <= e_(end));"
                 << '\n'
                 << "hist(d_, (e_(1:end - 1) + e_(2:end)) / 2);" << '\n';
        }
        else {
            call << "hist(" << bracketedRow(cols[0]) << ", "
                 << spec.n_bins_x.value_or(DEFAULT_N_BINS) << ");" << '\n';
        }
        call << "b_ = findobj(gca, 'Type', 'patch'); ";
        if(place.has_value()) {
            call << "set(b_(1), 'FaceColor', " << place_colour(*place) << "); ";
        }
        call << "c_ = get(b_(1), 'FaceColor');"
             << '\n'
             // bars coloured from the colour map name no colour of their own
             << "if ischar(c_), cm_ = colormap(); c_ = cm_(round(end / 2), :); end" << '\n';
    } break;
    case PlotKind::HIST_2D: {
        // A base-only 2-d histogram: bin x and y with histc over linspace edges, sum
        // the counts with accumarray, and draw the grid with imagesc (hist3 is avoided
        // -- it needs the statistics toolbox / package).
        call << "hx_ = " << bracketedRow(cols[0]) << "; hy_ = " << bracketedRow(cols[1]) << ";"
             << '\n'
             << "nbx_ = " << spec.n_bins_x.value_or(DEFAULT_N_BINS)
             << "; nby_ = " << spec.n_bins_y.value_or(DEFAULT_N_BINS) << ";" << '\n'
             << "ex_ = " << octaveEdges(spec.range_x, cols[0]) << "nbx_ + 1); "
             << "ey_ = " << octaveEdges(spec.range_y, cols[1]) << "nby_ + 1);"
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
 * The script of a document (see the declaration): per pad a `subplot`, its axis labels and title,
 * and its series drawn into it (with `hold on`).
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one script, emitted line by line in the order Octave runs it
std::string emitOctave(const PlotDocument &document) {
    const std::size_t cols = document.canvas.x_div;
    const std::size_t rows = document.canvas.y_div;
    const std::size_t max_plots = cols * rows;

    GClassicStream result;

    // Validate ALL series (and their overlays) up front, so a partial script is never produced for
    // an unsupported kind; a 2-d and a 3-d series cannot share one pad.
    validateScriptPads(document.pads, OCTAVE_BACKEND);
    warnPadOverflow(OCTAVE_BACKEND.where, document.canvas.label, document.pads.size(), max_plots);

    // Preamble: the canvas title as a leading comment (sgtitle is version-fragile, so it is
    // not emitted as a call; a figure that leaves the title out therefore looks the same), then
    // the figure.
    result << "% Canvas: " << octaveEscape(document.canvas.label) << '\n'
           << "figure();" << '\n'
           << '\n';

    // Per pad: select the subplot, set labels/title, then plot the pad's series into it (the
    // overlays lie over the primary via the active `hold on`).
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

        // The primary series, then its overlays in the same pad; the colour
        // each series is drawn in is kept for its legend sample.
        result << "cs_ = {};" << '\n';
        for(const auto &[pos, sp] : Gem::Common::enumerate(plot_pad.series)) {
            const auto place = plot_pad.series.size() > 1
                                 ? std::optional(static_cast<std::size_t>(pos))
                                 : std::nullopt;
            result << octPlotCall(sp, k, place) << "cs_{end + 1} = c_;" << '\n';
        }
        result << octMarkers(plot_pad, three_d);
        // The legend the description lists (scriptLegendEntries()). Its samples are line objects
        // of their own, drawn at no point (NaN) in the series' colour as the description says --
        // a line, markers, both, or a filled square for a fill or a colour map -- and handed to
        // legend() with the texts, so that no object that is not listed can enter and a series whose own object
        // carries no name (a map, a histogram) is listed all the same. The sample of a marker is the
        // marker as octMarkers() drew it.
        if(const auto entries = scriptLegendEntries(plot_pad); not entries.empty()) {
            result << "s_ = [];" << '\n';
            for(const auto &e : entries) {
                if(e.marker.has_value()) {
                    result << "s_(end + 1) = m_" << *e.marker << "_;" << '\n';
                    continue;
                }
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
                                                : std::string{});
                    if(ownMarkerColour(line and marker, e.line_colour, e.marker_colour)) {
                        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) -- checked by ownMarkerColour()
                        result << ", 'MarkerEdgeColor', " << octaveColour(*e.marker_colour);
                    }
                    result << ");" << '\n';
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
