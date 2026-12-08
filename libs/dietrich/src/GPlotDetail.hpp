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

#include "dietrich/plotting/GBasePlotter.hpp" // GPlotColumn

#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <locale>
#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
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
/**
 * @brief The number of elements in a column (visits whichever value vector it holds). Shared by the
 * gnuplot and DATA backends, so it lives here rather than in one backend's translation unit.
 */
inline std::size_t columnSize(const GPlotColumn &c) {
    return std::visit([](const auto *v) { return v->size(); }, c);
}

/******************************************************************************/
// The shared driver of the script backends (gnuplot / matplotlib / Octave). The three emitters used
// to carry a private copy of this whole skeleton each (kind enum, classification, the up-front pad
// validation, the pad-overflow warning, the column literal); only the per-kind plotting calls are
// genuinely backend-specific and stay in the emitters.

/**
 * @brief The plotter kinds the script backends understand. gnuplot supports only the graph kinds;
 * matplotlib and Octave additionally support the histograms.
 */
enum class ScriptKind : std::uint8_t {
    G2D,
    G2ED,
    G3D,
    G4D,
    HIST1D,
    HIST1I,
    HIST2D
};

/**
 * @brief Classify a plotter for a script backend by its reported plotSpec().kind
 *
 * Throws for a plotter kind outside the backend's support set, directing the caller to the ROOT
 * backend (which supports every plotter type).
 *
 * @param p The plotter to classify
 * @param with_histograms Whether the backend supports the histogram kinds (false for gnuplot)
 * @param where The backend function reported in the error text (e.g. "GMatplotlibEmitter::emitDocument()")
 * @param backend_name The backend noun reported in the error text (e.g. "matplotlib")
 * @return The backend-level kind of the plotter
 */
inline ScriptKind classifyForScript(
    const GBasePlotter &p,
    bool with_histograms,
    std::string_view where,
    std::string_view backend_name
) {
    switch(p.plotSpec().kind) {
    case PlotKind::GRAPH_2D:
        return ScriptKind::G2D;
    case PlotKind::GRAPH_2D_ERR:
        return ScriptKind::G2ED;
    case PlotKind::GRAPH_3D:
        return ScriptKind::G3D;
    case PlotKind::GRAPH_4D:
        return ScriptKind::G4D;
    case PlotKind::HIST_2D:
        if(with_histograms) {
            return ScriptKind::HIST2D;
        }
        break;
    case PlotKind::HIST_1D:
        if(with_histograms) {
            return ScriptKind::HIST1D;
        }
        break;
    case PlotKind::HIST_1I:
        if(with_histograms) {
            return ScriptKind::HIST1I;
        }
        break;
    default:
        break;
    }
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer() << "In " << where << ": Error!" << '\n'
                                      << "the " << backend_name << " backend does not support "
                                      << p.plotterName() << "; use the ROOT backend for it" << '\n'
    );
}

/** @brief Whether a plotter of the given kind is drawn into a 3-d pad. */
inline bool isThreeDimensionalScript(ScriptKind k) {
    return k == ScriptKind::G3D || k == ScriptKind::G4D;
}

/**
 * @brief Up-front validation of every registered plotter (and its secondaries) for a script backend
 *
 * Ensures every plotter is classifiable (so a partial script is never produced for an unsupported
 * plotter type) and that a 2-d and a 3-d plotter do not share one pad (one is a flat pad, the other
 * a 3-d pad).
 *
 * @param plotters The designer's registered plotters
 * @param with_histograms Whether the backend supports the histogram kinds (false for gnuplot)
 * @param where The backend function reported in error texts
 * @param backend_name The backend noun reported in error texts
 */
inline void validateScriptPads(
    const std::vector<std::shared_ptr<GBasePlotter>> &plotters,
    bool with_histograms,
    std::string_view where,
    std::string_view backend_name
) {
    for(const auto &p : plotters) {
        const ScriptKind k = classifyForScript(*p, with_histograms, where, backend_name);
        for(const auto &sp : p->secondaryPlotters()) {
            const ScriptKind sk = classifyForScript(*sp, with_histograms, where, backend_name);
            if(sp->plotSpec().projection.value_or(SurfaceProjection::NONE) !=
               SurfaceProjection::NONE) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "In " << where << ": Error!" << '\n'
                    << "an overlay (" << sp->plotterName() << ") requests a surface projection -- "
                    << "only the primary plot of a pad can be drawn as a projected surface" << '\n'
                );
            }
            if(isThreeDimensionalScript(k) != isThreeDimensionalScript(sk)) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "In " << where << ": Error!" << '\n'
                    << "a 2-d and a 3-d graph cannot share a single " << backend_name << " pad ("
                    << p->plotterName() << " vs. " << sp->plotterName() << ")" << '\n'
                );
            }
        }
    }
}

/**
 * @brief Warns (once per emission) when more plots are registered than the canvas has pads
 *
 * @param where The backend function reported in the warning text
 * @param canvas_label The designer's canvas label
 * @param n_plotters The number of registered plotters
 * @param max_plots The number of pads (columns x rows)
 */
inline void warnPadOverflow(
    std::string_view where,
    const std::string &canvas_label,
    std::size_t n_plotters,
    std::size_t max_plots
) {
    if(n_plotters > max_plots) {
        GEM_LOGGER << "In " << where << " (Canvas label = \"" << canvas_label << "\":" << '\n'
                   << "Warning! Found more plots than pads (" << n_plotters << " vs. " << max_plots
                   << ")" << '\n'
                   << "Some of the plots will be ignored" << '\n'
                   << GEM_WARNING;
    }
}

/**
 * @brief Emit one numeric column as a bracketed, comma-separated list literal `[v0, v1, ...]` --
 * the shared shape of a Python list and an Octave row vector. It is how std::format writes a range:
 * a floating-point value as the shortest text that reads back as the same value, independent of
 * the locale. Works for both float64 and int32 element types (an int column emits integer
 * literals).
 */
template <typename T>
std::string bracketedRow(const std::vector<T> &col) {
    return std::format("{}", col);
}

/** @brief Emit a type-tagged column (float64 or int32) as a bracketed list literal. */
inline std::string bracketedRowCol(const GPlotColumn &c) {
    return std::visit([](const auto *v) { return bracketedRow(*v); }, c);
}

/**
 * @brief The smallest and largest value of a (non-empty) column, as doubles
 * @param c The column
 * @return (minimum, maximum); (0, 0) for an empty column
 */
inline std::pair<double, double> columnRange(const GPlotColumn &c) {
    return std::visit(
        [](const auto *v) -> std::pair<double, double> {
            if(v->empty()) {
                return {0., 0.};
            }
            const auto [lo, hi] = std::ranges::minmax_element(*v);
            return {static_cast<double>(*lo), static_cast<double>(*hi)};
        },
        c
    );
}

/**
 * @brief Where a plotter's surface shows its colour map (NONE for anything that is not projected)
 * @param p The plotter
 * @return The plotter's surface projection
 */
inline SurfaceProjection projectionOf(const GBasePlotter &p) {
    return p.plotSpec().projection.value_or(SurfaceProjection::NONE);
}

/**
 * @brief Whether a projected 3-d graph draws its surface as well as its colour map.
 * @param p The plotter
 * @return false if only the map is to be drawn
 */
inline bool drawsSurface(const GBasePlotter &p) {
    return p.plotSpec().surface.value_or(true);
}

/**
 * @brief Whether a 3-d graph draws its points' shadows on the floor of the plot box.
 * @param p The plotter
 * @return true if the shadows are to be drawn
 */
inline bool castsFloorShadow(const GBasePlotter &p) {
    return p.plotSpec().floor_shadow.value_or(false);
}

/**
 * @brief How the script backends (matplotlib, Octave, and the external renderer of the data
 * export) draw a series: its draw style (GBasePlotter::drawStyle()), as far as they can draw it.
 * They draw a 1-d histogram always as bars and a 2-d histogram always as a colour map, whatever
 * ROOT draw option it carries; everything else as the draw style says. Their drawing and their
 * legend samples both come from this.
 * @param p The plotter
 * @return How the script backends draw the series
 */
inline GDrawStyle scriptStyle(const GBasePlotter &p) {
    GDrawStyle style = p.drawStyle();
    const PlotKind kind = p.plotSpec().kind;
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
 * (GBasePlotter::legendEntries()) with each sample taken from scriptStyle(), so that it shows
 * what these backends draw.
 * @param primary The pad's primary plotter
 * @return The entries; empty: the pad has no legend
 */
inline std::vector<GLegendEntry> scriptLegendEntries(const GBasePlotter &primary) {
    auto entries = primary.legendEntries();
    for(auto &e : entries) {
        const GBasePlotter &series =
            e.series == 0 ? primary : *primary.secondaryPlotters()[e.series - 1];
        e.sample = legendSampleOf(scriptStyle(series));
    }
    return entries;
}

/******************************************************************************/

} /* namespace Gem::Dietrich */
