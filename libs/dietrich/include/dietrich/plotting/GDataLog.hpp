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

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "dietrich/plotting/GPlotEmitter.hpp" // PlotBackend
#include "dietrich/plotting/GPlotSpec.hpp"

namespace Gem::Dietrich {

class GPlotDesigner; // forward declaration

/******************************************************************************/
/**
 * The modern, plotter-object-free way to produce a plot: DECLARE what to draw (a
 * GPlotSpec per series) and PUSH the data, instead of building concrete plotter
 * objects (GGraph2D / GHistogram ...) and mutating them. It expresses INTENT (the
 * separated plot-choice value) decoupled from the rendering object model.
 *
 * A GDataLog carries the canvas (title + pad grid + optional pixel dimensions) and an
 * ordered list of series. A primary series occupies its own pad; an overlay series
 * shares a primary's pad. Data is appended row by row (one value per column). At the
 * end the log is realized into a GPlotDesigner (each series' plotter is built from its
 * spec via makePlotter() and filled via the generic appendRow()), which then renders
 * through any backend -- so the backend choice is orthogonal to the data collection.
 */
class GDataLog {
public:
    /** @brief Identifies a declared series within this log */
    using SeriesId = std::size_t;

    /***************************************************************************/
    /**
     * @brief Constructs an empty log for a canvas with the given title and pad grid
     */
    GDataLog(std::string canvas_label, std::size_t c_x_div, std::size_t c_y_div);

    /***************************************************************************/
    /**
     * @brief Declares a primary series (occupying its own pad) from its plot spec
     */
    SeriesId declareSeries(GPlotSpec spec);

    /**
     * @brief Declares an overlay series sharing an existing primary series' pad
     */
    SeriesId overlaySeries(SeriesId primary, GPlotSpec spec);

    /**
     * @brief Declares a histogram of one column of a series, in a pad of its own, from the rows
     * that series holds now
     */
    SeriesId declareProjection(SeriesId source, std::size_t column, std::size_t n_bins);

    /***************************************************************************/
    /**
     * @brief Appends one data row (one value per column, in column order) to a series
     */
    void append(SeriesId id, std::span<const double> row);
    /** @brief Convenience append for a 2-column (x, y) series */
    void append(SeriesId id, double x, double y);
    /** @brief Convenience append for a 3-column (x, y, z) series */
    void append(SeriesId id, double x, double y, double z);
    /** @brief Convenience append for a 4-column (x, y, z, w) series */
    void append(SeriesId id, double x, double y, double z, double w);
    /** @brief Convenience append for a 3-column series from an (x, y, z) tuple */
    void append(SeriesId id, const std::tuple<double, double, double> &row);
    /** @brief Convenience append for a 4-column series from an (x, y, z, w) tuple */
    void append(SeriesId id, const std::tuple<double, double, double, double> &row);

    /**
     * @brief Marks a series so its data is sorted by the first column before rendering
     * (the GDataLog equivalent of GGraph2D::sortX()).
     */
    void sortByFirstColumn(SeriesId id);

    /***************************************************************************/
    /** @brief Sets the canvas pixel dimensions (1024 x 768 unless set) */
    void setCanvasDimensions(std::uint32_t x_dim, std::uint32_t y_dim);
    /** @return The canvas pixel dimensions (width, height) */
    [[nodiscard]] std::tuple<std::uint32_t, std::uint32_t> canvasDimensions() const;

    /** @brief Sets whether a ROOT macro prints itself to a png file (not unless set) */
    void setAddPrintCommand(bool add_print_command);
    /** @return Whether a ROOT macro prints itself to a png file */
    [[nodiscard]] bool addPrintCommand() const;

    /** @brief Sets whether the canvas label is shown as the figure's title (it is unless set) */
    void setShowCanvasLabel(bool show_canvas_label);
    /** @return Whether the canvas label is shown as the figure's title */
    [[nodiscard]] bool showCanvasLabel() const;

    /** @return The canvas label */
    [[nodiscard]] std::string const &canvasLabel() const;
    /** @return The number of pad columns of the canvas */
    [[nodiscard]] std::size_t padColumns() const;
    /** @return The number of pad rows of the canvas */
    [[nodiscard]] std::size_t padRows() const;

    /***************************************************************************/
    /**
     * @brief Realizes the log into a GPlotDesigner: builds each series' plotter from its
     * spec (makePlotter) and fills it (appendRow), attaching overlays as secondary
     * plotters of their primary. The result renders through any backend.
     */
    [[nodiscard]] GPlotDesigner toDesigner() const;

    /**
     * @brief The document of the plot as the given backend writes it
     * @param backend The backend (DATA: the data as CSV)
     * @param plot_name The name of the file the document goes to; a ROOT macro that prints
     *        itself names its picture after it
     * @return The document (the text of a script, or the bytes of an export)
     */
    [[nodiscard]] std::string
    plot(PlotBackend backend, const std::filesystem::path &plot_name = {}) const;

    /**
     * @brief Writes the plot to a file through the given backend
     */
    void
    writeToFile(const std::filesystem::path &path, PlotBackend backend = PlotBackend::ROOT) const;

    /**
     * @brief The number of declared series (primaries + overlays)
     */
    [[nodiscard]] std::size_t nSeries() const;

    /** @brief The plot spec of a series */
    [[nodiscard]] GPlotSpec const &spec(SeriesId id) const;
    /**
     * @brief The plot spec of a series, to be changed before the log is realized (e.g. the bins
     * of a histogram fitted to its data); valid until the next series is declared
     */
    [[nodiscard]] GPlotSpec &spec(SeriesId id);
    /** @brief The rows appended to a series */
    [[nodiscard]] std::vector<std::vector<double>> const &rows(SeriesId id) const;
    /** @return The primary whose pad a series overlays; none for a primary */
    [[nodiscard]] std::optional<SeriesId> primaryOf(SeriesId id) const;
    /** @return Whether the rows of a series are sorted by their first value (sortByFirstColumn()) */
    [[nodiscard]] bool sortsByFirstColumn(SeriesId id) const;

private:
    /***************************************************************************/
    /**
     * @brief One declared series: its spec, its appended rows, and (for an overlay) the
     * primary whose pad it shares.
     */
    struct Series {
        GPlotSpec spec;                        ///< the plot-choice value for this series
        std::vector<std::vector<double>> rows; ///< appended data rows (one value per column)
        std::optional<SeriesId> primary;       ///< set if this series overlays a primary's pad
        bool sort_first_column = false;        ///< sort rows by the first column before rendering
    };

    std::string canvas_label_;                                 ///< the canvas title
    std::size_t c_x_div_;                                      ///< number of pad columns
    std::size_t c_y_div_;                                      ///< number of pad rows
    std::tuple<std::uint32_t, std::uint32_t> dims_{1024, 768}; ///< canvas pixel dimensions
    bool add_print_command_ = false; ///< whether a ROOT macro prints itself to a png file
    bool show_canvas_label_ = true;  ///< whether the canvas label is the figure's title
    std::vector<Series> series_;     ///< the declared series, in declaration order
};

/******************************************************************************/

} /* namespace Gem::Dietrich */
