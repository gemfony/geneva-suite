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

#include "dietrich/plotting/GBasePlotter.hpp" // GPlotColumn
#include "dietrich/plotting/GPlotEmitter.hpp" // DataFormat
#include "dietrich/plotting/GPlotEnums.hpp"
#include "dietrich/plotting/GPlotSpec.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace Gem::Dietrich {

class GDataLog;
class GPlotDesigner;

/******************************************************************************/
/**
 * One series of a pad as every backend draws it: its plot spec, its columns and how it is drawn.
 * The series owns its columns; `columns` views them in the order of `spec.columns`. A series is
 * moved, never copied, so that the views stay valid.
 */
struct PadSeries {
    GPlotSpec spec;                   ///< what to draw (see resolvedSpec())
    std::string ds_marker;            ///< a comment for the ROOT macro (plotter objects only)
    GDrawStyle style;                 ///< how it is drawn (drawStyleOf(spec))
    std::vector<GPlotColumn> columns; ///< its data, one view per column

    /// What the views of `columns` point into
    std::vector<std::variant<std::vector<double>, std::vector<std::int32_t>>> storage;

    PadSeries() = default;
    PadSeries(const PadSeries &) = delete;
    PadSeries &operator=(const PadSeries &) = delete;
    PadSeries(PadSeries &&) noexcept = default;
    PadSeries &operator=(PadSeries &&) noexcept = default;
    ~PadSeries() = default;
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
/** The canvas a document draws its pads on. */
struct PlotCanvas {
    std::string label;              ///< the canvas title
    std::size_t x_div = 1;          ///< pad columns
    std::size_t y_div = 1;          ///< pad rows
    std::uint32_t x_dim = 1024;     ///< width in pixels
    std::uint32_t y_dim = 768;      ///< height in pixels
    bool add_print_command = false; ///< whether a ROOT macro prints itself to a png
    bool show_canvas_label = true;  ///< whether the canvas label is the figure's title
    std::string indent = "   ";     ///< the indentation of a ROOT macro's or gnuplot script's lines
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
 * @brief The names of the columns of a plot kind, in the order a row holds them
 * @param kind The plot kind
 * @return The names; none for a function, which has no rows
 */
[[nodiscard]] std::vector<std::string> columnsOf(PlotKind kind);

/**
 * The document of a plot designer: one pad per registered plotter, in their order, with its
 * secondary plotters.
 *
 * @param gpd The designer (its canvas settings)
 * @param plotters Its plotters
 * @param x_div Its pad columns
 * @param y_div Its pad rows
 * @return Its document
 */
[[nodiscard]] PlotDocument documentOf(
    const GPlotDesigner &gpd,
    const std::vector<std::shared_ptr<GBasePlotter>> &plotters,
    std::size_t x_div,
    std::size_t y_div
);

/******************************************************************************/
// The backends: each writes the whole document.

/** @return The ROOT macro of @p document; @p plot_name names the picture it prints, if it does */
[[nodiscard]] std::string
emitRoot(const PlotDocument &document, const std::filesystem::path &plot_name);
/** @return The gnuplot script of @p document */
[[nodiscard]] std::string emitGnuplot(const PlotDocument &document);
/** How a matplotlib script holds its data: as literals, or read from a data export's arrays */
enum class ScriptData {
    LITERALS, ///< every column written into the script
    EXPORT    ///< column c of the k-th exported series read as `_data["series_<k>"][:, c]`
};
/** @return The matplotlib script of @p document, its data held as @p data says */
[[nodiscard]] std::string
emitMatplotlib(const PlotDocument &document, ScriptData data = ScriptData::LITERALS);
/** @return The Octave script of @p document */
[[nodiscard]] std::string emitOctave(const PlotDocument &document);
/** @return The data of @p document as CSV text or as the bytes of an .npz archive */
[[nodiscard]] std::string emitData(const PlotDocument &document, DataFormat format);

/******************************************************************************/
} /* namespace Gem::Dietrich */
