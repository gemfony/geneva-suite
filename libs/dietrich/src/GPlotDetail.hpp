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
 * NOTE THAT THE LICENSE MENTIONED ABOVE APPLIES TO THIS FILE ONLY, and not to
 * any other files in this repository, unless explicitly stated otherwise.
 *
 * For further information on Gemfony scientific, see http://www.gemfony.eu .
 *
 * The majority of files in Geneva was released under the Apache license v2.0
 * in February 2020, with copyright by Gemfony scientific.
 *
 ********************************************************************************/

#pragma once

/**
 * @file GPlotDetail.hpp
 * @brief Helpers that the script backends (gnuplot, matplotlib, Octave) and the data export share,
 * and the column helpers the ROOT backend uses as well. The header is private to the library's
 * sources and is not installed.
 */

#include "GPlotPad.hpp"

#include "common/GClassicStream.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

#include "common/GChecks.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <locale>
#include <memory>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

/******************************************************************************/
/**
 * Escape a user-supplied string for safe inclusion inside a DOUBLE-quoted string
 * literal that interprets C-style backslash escapes (`\"` `\\` `\n` `\t` `\r`). Both gnuplot
 * and Python double-quoted literals share exactly this contract, so the gnuplot and
 * matplotlib backends use this one function. It is deliberately not the ROOT backend's escape
 * (which targets a ROOT C-string literal and drops bare CRs). The
 * result is always inserted between two `"` delimiters.
 */
inline std::string backslashEscape(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for(char const c : in) {
        switch(c) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

/******************************************************************************/
// The shared driver of the script backends (gnuplot / matplotlib / Octave): what each supports, the
// up-front pad validation and the pad-overflow warning; only the per-kind plotting calls are
// backend-specific and stay in the backends.

/**
 * @brief A script backend as the shared driver needs it: what it draws, and how its error texts
 * name it
 */
struct ScriptBackend {
    bool with_histograms = false; ///< whether it draws the histogram kinds (gnuplot does not)
    std::string_view where;       ///< what its error texts report as the place of the error
    std::string_view name;        ///< its name in error texts
};

/**
 * @brief The kind of a series, as a script backend draws it
 *
 * Throws for a kind outside the backend's support set, directing the caller to the ROOT backend
 * (which draws every kind).
 *
 * @param p The series
 * @param backend The backend the script is written for
 * @return The series' kind: a graph, or a histogram where the backend draws histograms
 */
inline PlotKind scriptKindOf(const PadSeries &p, const ScriptBackend &backend) {
    const PlotKind kind = p.spec.kind;
    switch(kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::GRAPH_2D_ERR:
    case PlotKind::GRAPH_3D:
    case PlotKind::GRAPH_4D:
        return kind;
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
    case PlotKind::HIST_2D:
        if(backend.with_histograms) {
            return kind;
        }
        break;
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        break;
    }
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << "In " << backend.where << ": Error!" << '\n'
        << "the " << backend.name << " backend does not support "
        << Gem::Common::enumName(p.spec.kind) << "; use the ROOT backend for it" << '\n'
    );
}

/** @brief Whether a series of the given kind is drawn into a 3-d pad. */
inline bool isThreeDimensionalScript(PlotKind k) {
    return k == PlotKind::GRAPH_3D || k == PlotKind::GRAPH_4D;
}

/**
 * @brief Up-front validation of every series (and its overlays) for a script backend
 *
 * Ensures every series is drawn by the backend (so a partial script is never produced for an
 * unsupported kind) and that a 2-d and a 3-d series do not share one pad (one is a flat pad, the
 * other a 3-d pad).
 *
 * @param pads The pads of the document
 * @param backend The backend the script is written for
 */
inline void validateScriptPads(const std::vector<PlotPad> &pads, const ScriptBackend &backend) {
    for(const auto &pad : pads) {
        const PadSeries &p = pad.primary();
        const PlotKind k = scriptKindOf(p, backend);
        for(const auto &sp : pad.series | std::views::drop(1)) {
            const PlotKind sk = scriptKindOf(sp, backend);
            Gem::Common::checkThat(
                sp.spec.projection.value_or(SurfaceProjection::NONE) == SurfaceProjection::NONE,
                "In ",
                backend.where,
                ": Error!\n",
                "an overlay (",
                Gem::Common::enumName(sp.spec.kind),
                ") requests a surface projection -- only the primary plot of a pad can be drawn ",
                "as a projected surface"
            );
            Gem::Common::checkThat(
                isThreeDimensionalScript(k) == isThreeDimensionalScript(sk),
                "In ",
                backend.where,
                ": Error!\n",
                "a 2-d and a 3-d graph cannot share a single ",
                backend.name,
                " pad (",
                Gem::Common::enumName(p.spec.kind),
                " vs. ",
                Gem::Common::enumName(sp.spec.kind),
                ")"
            );
        }
    }
}

/**
 * @brief Warns (once per emission) when more plots are registered than the canvas has pads
 *
 * @param where The backend function reported in the warning text
 * @param canvas_label The canvas label
 * @param n_pads The number of pads the document has
 * @param max_plots The number of pads (columns x rows)
 */
inline void warnPadOverflow(
    std::string_view where,
    const std::string &canvas_label,
    std::size_t n_pads,
    std::size_t max_plots
) {
    if(n_pads > max_plots) {
        GEM_LOGGER << "In " << where << " (Canvas label = \"" << canvas_label << "\":" << '\n'
                   << "Warning! Found more plots than pads (" << n_pads << " vs. " << max_plots
                   << ")" << '\n'
                   << "Some of the plots will be ignored" << '\n'
                   << GEM_WARNING;
    }
}

/**
 * @brief Emit one numeric column as a bracketed, comma-separated list literal `[v0, v1, ...]` --
 * the shared shape of a Python list and an Octave row vector. It is how std::format writes a range:
 * a floating-point value as the shortest text that reads back as the same value, independent of
 * the locale; a whole number (the values of an integer histogram) without a decimal point, but for
 * one beyond 64 bits: Python would read it as an integer of its own that numpy has no number type for.
 */
inline std::string bracketedRow(const std::vector<double> &col) {
    std::string out = "[";
    for(const double v : col) {
        const std::string text = std::format("{}", v);
        out += out.size() > 1 ? ", " : "";
        out += text;
        out += std::abs(v) >= 0x1p63 and text.find_first_of(".e") == std::string::npos ? ".0" : "";
    }
    return out + "]";
}

/**
 * @brief The smallest and largest value of a (non-empty) column, as doubles
 * @param c The column
 * @return (minimum, maximum); (0, 0) for an empty column
 */
inline std::pair<double, double> columnRange(const std::vector<double> &c) {
    if(c.empty()) {
        return {0., 0.};
    }
    const auto [lo, hi] = std::ranges::minmax_element(c);
    return {*lo, *hi};
}

/**
 * @brief The z range a surface is drawn in: that of its data. A flat surface still needs a range to be
 * drawn in, which is 1 wide.
 * @param z The surface's z values
 * @return (minimum, maximum)
 */
inline std::pair<double, double> surfaceRange(const std::vector<double> &z) {
    auto [lo, hi] = columnRange(z);
    if(not(hi > lo)) {
        hi = lo + 1.;
    }
    return {lo, hi};
}

/**
 * @brief Where a series' surface shows its colour map (NONE for anything that is not projected)
 * @param p The series
 * @return The series' surface projection
 */
inline SurfaceProjection projectionOf(const PadSeries &p) {
    return p.spec.projection.value_or(SurfaceProjection::NONE);
}

/**
 * @brief Whether a projected 3-d graph draws its surface as well as its colour map.
 * @param p The series
 * @return false if only the map is to be drawn
 */
inline bool drawsSurface(const PadSeries &p) {
    return p.spec.surface.value_or(true);
}

/**
 * @brief The markers of the series of a pad, the primary's first, each series' in its order
 * @param series The series
 * @return The markers; a legend entry names one by its place among them (GLegendEntry::marker)
 */
inline std::vector<PlotMarker> markersOf(const std::vector<PadSeries> &series) {
    std::vector<PlotMarker> markers;
    for(const auto &s : series) {
        markers.insert(markers.end(), s.spec.markers.begin(), s.spec.markers.end());
    }
    return markers;
}

/**
 * @brief The markers of a pad (markersOf() its series)
 * @param pad The pad
 * @return The markers
 */
inline std::vector<PlotMarker> padMarkers(const PlotPad &pad) {
    return markersOf(pad.series);
}

/**
 * @brief The coordinates of a marker, x, y and (where the pad is drawn in 3-d) z, each as a stream
 * writes it
 * @param m The marker
 * @param three_d Whether the pad is drawn in 3-d: a 2-d histogram that ROOT draws as a surface is
 *        drawn flat by the script backends, and its markers' heights are left out there
 * @param separator What stands between two of them
 * @param open What stands before each (a list's bracket, say)
 * @param close What stands after each
 * @return The text
 */
inline std::string markerCoordinates(
    const PlotMarker &m,
    bool three_d,
    std::string_view separator,
    std::string_view open = "",
    std::string_view close = ""
) {
    Gem::Common::GClassicStream out;
    out << open << m.x << close << separator << open << m.y << close;
    if(three_d and m.z.has_value()) {
        out << separator << open << *m.z << close;
    }
    return out.str();
}

/** @brief A colour as the script backends write it: as "#rrggbb" and as red, green, blue in [0, 1] */
struct ScriptColour {
    std::string_view hex;      ///< "#rrggbb"
    std::array<double, 3> rgb; ///< red, green, blue
};

/**
 * @brief The colour of ROOT's palette that a Color names (TColor of its index), for the script
 * backends
 * @param c The colour
 * @return Its values
 */
inline ScriptColour scriptColour(Color c) {
    switch(c) {
    case Color::WHITE:
        return {.hex = "#ffffff", .rgb = {1., 1., 1.}};
    case Color::BLACK:
        return {.hex = "#000000", .rgb = {0., 0., 0.}};
    case Color::RED:
        return {.hex = "#ff0000", .rgb = {1., 0., 0.}};
    case Color::GREEN:
        return {.hex = "#00ff00", .rgb = {0., 1., 0.}};
    case Color::BLUE:
        return {.hex = "#0000ff", .rgb = {0., 0., 1.}};
    case Color::MAGENTA:
        return {.hex = "#ff00ff", .rgb = {1., 0., 1.}};
    case Color::CYAN:
        return {.hex = "#00ffff", .rgb = {0., 1., 1.}};
    case Color::GREY:
        return {.hex = "#7f7f7f", .rgb = {.5, .5, .5}};
    case Color::DARK_GREEN:
        return {.hex = "#009900", .rgb = {0., .6, 0.}};
    case Color::BROWN:
        return {.hex = "#663300", .rgb = {.4, .2, 0.}};
    case Color::ORANGE:
        return {.hex = "#ff6600", .rgb = {1., .4, 0.}};
    case Color::VIOLET:
        return {.hex = "#6600cc", .rgb = {.4, 0., .8}};
    }
    return {.hex = "#000000", .rgb = {0., 0., 0.}};
}

/** @brief The colour of a place in a pad, for ROOT and for the script backends */
struct PlaceColour {
    int root = 0;          ///< ROOT's colour index
    ScriptColour script{}; ///< the same colour for the script backends
};

/**
 * @brief The colour of the n-th series of a pad that holds several: the primary series is series 0, its
 * overlays follow. ROOT draws every series of a kind in one colour unless it is told otherwise; the
 * script backends use it for what their programs draw in one colour (3-d points, Octave's histograms).
 *
 * @param place The position of the series in its pad
 * @return The colour
 */
inline const PlaceColour &placeColour(std::size_t place) {
    static constexpr std::array<PlaceColour, 8> COLOURS{{
        {.root = 4, .script = {.hex = "#0000ff", .rgb = {0., 0., 1.}}},
        {.root = 2, .script = {.hex = "#ff0000", .rgb = {1., 0., 0.}}},
        {.root = 8, .script = {.hex = "#59d354", .rgb = {.35, .83, .33}}},
        {.root = 6, .script = {.hex = "#ff00ff", .rgb = {1., 0., 1.}}},
        {.root = 7, .script = {.hex = "#00ffff", .rgb = {0., 1., 1.}}},
        {.root = 9, .script = {.hex = "#5954d8", .rgb = {.35, .33, .85}}},
        {.root = 28, .script = {.hex = "#876656", .rgb = {.53, .4, .34}}},
        {.root = 1, .script = {.hex = "#000000", .rgb = {0., 0., 0.}}},
    }};
    return COLOURS.at(place % COLOURS.size());
}

/**
 * @brief Whether a series' markers are drawn in a colour of their own, apart from its line's (the
 * script backends draw a series in one colour otherwise)
 * @param line_and_markers Whether the series, or its legend sample, shows a line through markers
 * @param line The colour of its line (absent: the colour of its place)
 * @param marker The colour of its markers (absent: the colour of its place)
 * @return true for a line through markers whose marker colour is set and is not the line's
 */
inline bool
ownMarkerColour(bool line_and_markers, std::optional<Color> line, std::optional<Color> marker) {
    return line_and_markers and marker.has_value() and marker != line;
}

/**
 * @brief Whether a marker shape is drawn open (its outline only)
 * @param m The shape
 * @return true for an open shape
 */
inline bool isOpenMarker(Marker m) {
    return m == Marker::OPEN_CIRCLE or m == Marker::OPEN_TRIANGLE or m == Marker::OPEN_STAR;
}

/**
 * @brief The title a pad shows: its primary's pad title if one was set, otherwise its label
 * @param p The pad's primary series
 * @return The title
 */
inline std::string padTitleOf(const PadSeries &p) {
    return p.spec.pad_title.empty() ? p.spec.name : p.spec.pad_title;
}

/**
 * @brief Whether a 3-d graph draws its points' shadows on the floor of the plot box.
 * @param p The series
 * @return true if the shadows are to be drawn
 */
inline bool castsFloorShadow(const PadSeries &p) {
    return p.spec.floor_shadow.value_or(false);
}

/**
 * @brief How the script backends (matplotlib, Octave, and the external renderer of the data
 * export) draw a series: its draw style (PadSeries::style), as far as they can draw it.
 * They draw a 1-d histogram always as bars and a 2-d histogram always as a colour map, whatever
 * ROOT draw option it carries; everything else as the draw style says. Their drawing and their
 * legend samples both come from this.
 * @param p The series
 * @return How the script backends draw the series
 */
inline GDrawStyle scriptStyle(const PadSeries &p) {
    GDrawStyle style = p.style;
    const PlotKind kind = p.spec.kind;
    if(kind == PlotKind::HIST_1D or kind == PlotKind::HIST_1I) {
        style = GDrawStyle{.fill = true, .line_width = style.line_width};
    }
    else if(kind == PlotKind::HIST_2D) {
        style = GDrawStyle{.colour_map = true, .line_width = style.line_width};
    }
    return style;
}

/**
 * @brief The legend of a pad as the script backends draw it: the pad's description
 * (PlotPad::legend) with the sample of each series taken from scriptStyle(), so that it shows what
 * these backends draw.
 * @param pad The pad
 * @return The entries; empty: the pad has no legend
 */
inline std::vector<GLegendEntry> scriptLegendEntries(const PlotPad &pad) {
    auto entries = pad.legend;
    for(auto &e : entries) {
        if(not e.marker.has_value()) {
            e.sample = legendSampleOf(scriptStyle(pad.series.at(e.series)));
        }
    }
    return entries;
}

/******************************************************************************/

} /* namespace Gem::Dietrich */
