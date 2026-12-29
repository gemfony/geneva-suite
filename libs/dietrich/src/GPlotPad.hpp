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

#pragma once

/**
 * @file GPlotPad.hpp
 * @brief What every backend draws: the canvas and its pads, each pad its series (the primary first,
 * then its overlays) with their plot specs and columns, and the pad's legend. The backends write
 * their documents from this alone. The header is private to the library's sources and is not
 * installed.
 */

#include "dietrich/plotting/GPlotEnums.hpp"
#include "dietrich/plotting/GPlotSpec.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

class GDataLog;

/******************************************************************************/
/**
 * One series of a pad as every backend draws it: its plot spec, its columns and how it is drawn.
 */
struct PadSeries {
    GPlotSpec spec;                           ///< what to draw (see resolvedSpec())
    GDrawStyle style;                         ///< how it is drawn (drawStyleOf(spec))
    std::vector<std::vector<double>> columns; ///< its data, in the order of `spec.columns`
    /**
     * its place among all series of the document, by which a data export names its array; none for a
     * series that is no data (the frame of a pad without any)
     */
    std::optional<std::size_t> place;
    /**
     * the lowest and highest w of all points of a 4-d graph of which only the best are drawn
     * (GPlotSpec::n_best): the scale of its markers; none for any other series
     */
    std::optional<std::pair<double, double>> w_range;
};

/******************************************************************************/
/** One pad: its series, the primary first, and its legend as every backend draws it. */
struct PlotPad {
    std::vector<PadSeries> series;    ///< the primary, then its overlays in their order
    std::vector<GLegendEntry> legend; ///< the legend's entries; empty: no legend
    LegendPosition legend_place = LegendPosition::AUTO; ///< where it lies, never FREEST

    /** @return The pad's primary series */
    [[nodiscard]] const PadSeries &primary() const {
        return series.front();
    }
};

/******************************************************************************/
/**
 * What a pad has to show along its axes, so that all of its series and markers lie in one frame. An
 * axis without anything to show has an empty span (infinity, -infinity).
 */
struct PadRange {
    /** the lowest and the highest value along an axis */
    using Span = std::pair<double, double>;
    static constexpr Span NOTHING{
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()
    };
    Span x = NOTHING; ///< along x
    Span y = NOTHING; ///< along y (a 1-d histogram: its bin contents)
    Span z = NOTHING; ///< along z, of 3-d and 4-d graphs
    /** whether a logarithmic axis leaves out a value at or below 0 */
    bool leaves_out = false;

    bool operator==(const PadRange &) const = default;
};

/**
 * @brief The range of a pad: the points of its graphs with their error bars, the bins of its
 * histograms and, of a 1-d histogram, their contents from 0, the ranges of its functions (the values
 * of a 1-d function are not known here: its plotting program computes them), and its markers; on a
 * logarithmic axis of a 2-d pad nothing at or below 0. An axis on which everything lies at one value
 * gets a span around it.
 *
 * @param pad The pad
 * @param whole false: of its primary series alone, without markers
 * @return The range
 */
[[nodiscard]] PadRange rangeOf(const PlotPad &pad, bool whole = true);

/**
 * @brief The span itself, or one around its value if it is empty
 * @param span The lowest and the highest value
 * @param log Whether the axis is logarithmic
 * @return A span whose upper end lies above its lower end, in a distance a plotting program can draw
 */
[[nodiscard]] PadRange::Span opened(PadRange::Span span, bool log = false);

/**
 * @brief The range of a histogram's axis as ROOT needs it: its fixed range, or that of its data from the
 * smallest value to one bin width above the largest, since ROOT's upper edge is exclusive -- a range
 * that ended at the largest value would put every entry equal to it into the overflow bin, which is
 * not drawn. One value alone gets a range around it (opened()).
 *
 * @param s The histogram, with data
 * @param y Whether the y axis of a 2-d histogram is asked for
 * @return The lower and the upper edge
 */
[[nodiscard]] PadRange::Span binnedRange(const PadSeries &s, bool y = false);

/******************************************************************************/
/** @brief The indentation of a ROOT macro's or gnuplot script's lines */
inline constexpr std::string_view SCRIPT_INDENT = "   ";

/** The canvas a document draws its pads on. */
struct PlotCanvas {
    std::string label;              ///< the canvas title
    std::size_t x_div = 1;          ///< pad columns
    std::size_t y_div = 1;          ///< pad rows
    std::uint32_t x_dim = 1024;     ///< width in pixels
    std::uint32_t y_dim = 768;      ///< height in pixels
    bool add_print_command = false; ///< whether a ROOT macro prints itself to a png
    bool show_canvas_label = true;  ///< whether the canvas label is the figure's title
};

/******************************************************************************/
/** A whole plot: the canvas and its pads, in their order (more pads than the grid holds may come). */
struct PlotDocument {
    PlotCanvas canvas;
    std::vector<PlotPad> pads;
};

/******************************************************************************/
/**
 * The document of a data log: one pad per primary series, in their order, with its overlays.
 *
 * @param log The log
 * @return Its document
 * @throws GException for a row whose length is not the series' number of columns, a row of a
 *         function, a value an integer histogram cannot hold, an overlay of another kind, a
 *         marker with a height on a 2-d pad or one without a height on a 3-d pad
 */
[[nodiscard]] PlotDocument documentOf(const GDataLog &log);

/**
 * @brief What a figure draws of a document: no rows and markers that hold NaN or infinity, of a 4-d
 * graph only the points of best w it asks for (GPlotSpec::n_best), and no series with too few rows
 * for its kind; a warning names each series that loses something, but for n_best.
 *
 * No plotting program draws such a point, and most fail on it: its number is no literal of a ROOT
 * macro or a Python script, a range or a triangulation that holds it is refused, and ROOT paints lines
 * and areas to a NaN across the canvas. A data export keeps every row.
 *
 * @param document The document
 * @return The document of the points that can be drawn; a line joins the neighbours of one left out. A
 *         series with too few rows for its kind (none, for a 2-d graph none with a place on a
 *         logarithmic axis, for a surface no three that form a triangle) is left out as a whole,
 *         whether it lost them or never had them, and a pad left without a series is an empty frame
 *         that says so, or shows the pad's markers
 */
[[nodiscard]] PlotDocument drawable(PlotDocument document);

/**
 * @brief The names of the columns of a plot kind, in the order a row holds them
 * @param kind The plot kind
 * @return The names; none for a function, which has no rows
 */
[[nodiscard]] std::vector<std::string> columnsOf(PlotKind kind);

/******************************************************************************/
// The backends: each writes the whole document, every series as its draw style says.

/**
 * The ROOT macro of a document: a TCanvas, a TPaveLabel title, a Divide()'d TPad and, for every pad,
 * the declarations of its series' data, the data and the drawing. It draws every plot kind.
 *
 * @param document The document
 * @param plot_name The name of the macro's file; a macro that prints itself names its picture after it
 * @return The macro
 */
[[nodiscard]] std::string
emitRoot(const PlotDocument &document, const std::filesystem::path &plot_name);

/**
 * The gnuplot script of a document. It draws the graphs only (GRAPH_2D, GRAPH_2D_ERR, GRAPH_3D,
 * GRAPH_4D); any other kind is refused, naming the ROOT backend. The script is terminal-agnostic (a
 * caller prepends its own `set terminal` / `set output`), laid out as a `set multiplot` grid.
 *
 * The key names the series the pad's legend lists; a pad without a legend has no key. Limitation:
 * gnuplot draws a key sample from its dataset's own style, not from a sample of its own -- so it
 * shows the draw style as far as gnuplot draws it: a 3-d graph with ROOT's colour-map arguments is
 * drawn as points (gnuplot's pm3d needs gridded data, which a projection gives), and a projected
 * surface or map shows gnuplot's own pm3d sample. A dataset has one colour, so a line through
 * markers draws its markers in the line's colour, also where the series names a marker colour of
 * its own.
 *
 * @param document The document
 * @return The script
 */
[[nodiscard]] std::string emitGnuplot(const PlotDocument &document);
/** How a matplotlib script holds its data: as literals, or read from a data export's arrays */
enum class ScriptData {
    LITERALS, ///< every column written into the script
    EXPORT    ///< column c of the k-th exported series read as `_data["series_<k>"][:, c]`
};
/**
 * The matplotlib script of a document. It draws the graphs and the histograms; a function is
 * refused, naming the ROOT backend. The script is a self-contained Python program that selects the
 * headless Agg backend and builds a `fig` with one Axes per pad, and ends without
 * `fig.savefig(...)`: a caller appends its own.
 *
 * Each series is drawn, and its legend sample made, from its draw style as far as matplotlib draws
 * it (scriptStyle()): a 1-d histogram always as bars and a 2-d histogram always as a colour map,
 * whatever ROOT draw option it carries.
 *
 * @param document The document
 * @param data Whether the script holds its data as literals or reads it from a data export
 * @return The script
 */
[[nodiscard]] std::string
emitMatplotlib(const PlotDocument &document, ScriptData data = ScriptData::LITERALS);

/**
 * The Octave / MATLAB script of a document. It draws the graphs and the histograms; a function is
 * refused, naming the ROOT backend. The script is a self-contained `.m` program that uses only what
 * Octave and MATLAB have in common (base functions, no toolboxes or packages): a `figure()` with
 * one `subplot` per pad. It ends without a `print` / `saveas`: a caller appends its own.
 *
 * Each series is drawn, and its legend sample made, from its draw style as far as Octave draws it
 * (scriptStyle()): a 1-d histogram always as bars and a 2-d histogram always as a colour map. The
 * legend's samples are line objects without data, which the gnuplot toolkit keys (a patch without
 * data it does not; other toolkits were not tried); the plotted objects carry no name.
 *
 * @param document The document
 * @return The script
 */
[[nodiscard]] std::string emitOctave(const PlotDocument &document);

/**
 * The data of a document -- not a rendered plot. The graphs and histograms export their columns; a
 * function has no rows and exports none.
 *   - CSV: one text file: the manifest as its first line, `# manifest.json: {...}`, then one
 *     section per series, separated by a blank line, each a column-name row and the data rows
 *     (independent of the locale, at full precision).
 *   - NPZ: one numpy `.npz` archive (an uncompressed ZIP of `.npy` members `series_0`,
 *     `series_1`, ... -- float64, an integer histogram int32 -- and the manifest as
 *     `manifest.json`), as numpy.load() reads it; the bytes are returned as a string and written in
 *     binary.
 *
 * The manifest is the same in both: the canvas, each series' plot spec and place, and the script
 * the matplotlib backend writes for the figure, reading its columns from the export
 * (`scripts/gem_plot_render.py` writes it beside the export, and runs it with `--run-script`).
 *
 * @param document The document
 * @param backend CSV or NPZ
 * @return The export
 */
[[nodiscard]] std::string emitData(const PlotDocument &document, PlotBackend backend);

/******************************************************************************/
} /* namespace Gem::Dietrich */
