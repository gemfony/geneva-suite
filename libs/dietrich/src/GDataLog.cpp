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

#include "GPlotPad.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp" // replaceFileAtomically()
#include "dietrich/GPlotDesigner.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, makeMember, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
// GDataLog: the modern, plotter-object-free plot API (declare a GPlotSpec per series +
// push data; realize into a GPlotDesigner via makePlotter() + appendRow()).

/******************************************************************************/
/**
 * Constructs an empty log for the given canvas title and pad grid.
 *
 * @param canvas_label The canvas title
 * @param c_x_div The number of pad columns
 * @param c_y_div The number of pad rows
 */
GDataLog::GDataLog(std::string canvas_label, std::size_t c_x_div, std::size_t c_y_div)
  : canvas_label_(std::move(canvas_label))
  , c_x_div_(c_x_div)
  , c_y_div_(c_y_div) { /* nothing */
}

/******************************************************************************/
/**
 * Declares a primary series (its own pad) from its plot spec.
 *
 * @param spec The plot specification (kind, labels, columns, bins, plot mode)
 * @return The id of the new series
 */
GDataLog::SeriesId GDataLog::declareSeries(GPlotSpec spec) {
    series_.push_back(Series{.spec = std::move(spec), .rows = {}, .primary = std::nullopt});
    return series_.size() - 1;
}

/******************************************************************************/
/**
 * Declares an overlay series sharing an existing primary series' pad.
 *
 * @param primary The id of the primary series whose pad this overlays
 * @param spec The plot specification for the overlay
 * @return The id of the new overlay series
 */
GDataLog::SeriesId GDataLog::overlaySeries(SeriesId primary, GPlotSpec spec) {
    Gem::Common::checkThat(
        primary < series_.size() and not series_[primary].primary.has_value(),
        "primary id ",
        primary,
        " is not a valid primary series"
    );
    series_.push_back(Series{.spec = std::move(spec), .rows = {}, .primary = primary});
    return series_.size() - 1;
}

/******************************************************************************/
/**
 * Declares a histogram (HIST_1D) of one column of a series, in a pad of its own. It takes the values
 * the source holds when it is called; rows appended to the source later do not reach it. Its value
 * range comes from the data, its axis is labelled as the source labels the column, and it is named
 * after the source and the column ("<name> / y-projection").
 *
 * @param source The series whose column is counted
 * @param column The position of the column among the source's columns, in the order a row holds
 *        them (on a graph with errors, x ex y ey: the y values are column 2)
 * @param n_bins The number of bins
 * @return The id of the histogram
 * @throws GException for an unknown source, a function (which has no rows) and a column the
 *         source does not have
 */
GDataLog::SeriesId
GDataLog::declareProjection(SeriesId source, std::size_t column, std::size_t n_bins) {
    Gem::Common::checkThat(source < series_.size(), "series id ", source, " is out of range");
    const GPlotSpec &from = series_[source].spec;
    const std::vector<std::string> names = columnsOf(from.kind);
    Gem::Common::checkThat(
        column < names.size(),
        "series \"",
        from.name,
        "\" (kind ",
        Gem::Common::enumName(from.kind),
        ") has no column ",
        column,
        " to project"
    );
    const std::string &name = names[column];
    GPlotSpec spec(PlotKind::HIST_1D);
    spec.name = from.name + " / " + name + "-projection";
    // The axis label of the column, its name for a column without an axis (an error, w)
    spec.x_label = name;
    if(name == "x") {
        spec.x_label = from.x_label;
    }
    else if(name == "y") {
        spec.x_label = from.y_label;
    }
    else if(name == "z") {
        spec.x_label = from.z_label;
    }
    spec.y_label = "Number of entries";
    spec.n_bins_x = n_bins;

    std::vector<std::vector<double>> rows;
    rows.reserve(series_[source].rows.size());
    for(const auto &row : series_[source].rows) {
        Gem::Common::checkThat(
            column < row.size(),
            "a row of series \"",
            from.name,
            "\" has no column ",
            column
        );
        rows.push_back({row[column]});
    }
    series_.push_back(Series{.spec = std::move(spec), .rows = std::move(rows), .primary = {}});
    return series_.size() - 1;
}

/******************************************************************************/
/**
 * Appends one data row (one value per column) to a series.
 *
 * @param id The series to append to
 * @param row One value per column (size must match the series' column count)
 */
void GDataLog::append(SeriesId id, std::span<const double> row) {
    Gem::Common::checkThat(id < series_.size(), "series id ", id, " is out of range");
    series_[id].rows.emplace_back(row.begin(), row.end());
}

/******************************************************************************/
/** @brief Convenience append for a 2-column (x, y) series */
void GDataLog::append(SeriesId id, double x, double y) {
    const double row[] = {x, y};
    this->append(id, std::span<const double>(row));
}

/******************************************************************************/
/** @brief Convenience append for a 3-column (x, y, z) series */
void GDataLog::append(SeriesId id, double x, double y, double z) {
    const double row[] = {x, y, z};
    this->append(id, std::span<const double>(row));
}

/******************************************************************************/
/** @brief Convenience append for a 4-column (x, y, z, w) series */
void GDataLog::append(SeriesId id, double x, double y, double z, double w) {
    const double row[] = {x, y, z, w};
    this->append(id, std::span<const double>(row));
}

/******************************************************************************/
/** @brief Convenience append for a 3-column series from an (x, y, z) tuple */
void GDataLog::append(SeriesId id, const std::tuple<double, double, double> &row) {
    this->append(id, std::get<0>(row), std::get<1>(row), std::get<2>(row));
}

/******************************************************************************/
/** @brief Convenience append for a 4-column series from an (x, y, z, w) tuple */
void GDataLog::append(SeriesId id, const std::tuple<double, double, double, double> &row) {
    this->append(id, std::get<0>(row), std::get<1>(row), std::get<2>(row), std::get<3>(row));
}

/******************************************************************************/
/**
 * Sets the canvas pixel dimensions.
 *
 * @param x_dim The canvas width in pixels
 * @param y_dim The canvas height in pixels
 */
void GDataLog::setCanvasDimensions(std::uint32_t x_dim, std::uint32_t y_dim) {
    dims_ = std::make_tuple(x_dim, y_dim);
}

/******************************************************************************/
/**
 * Marks a series so its rows are sorted by the first column before rendering.
 *
 * @param id The series to sort
 */
void GDataLog::sortByFirstColumn(SeriesId id) {
    Gem::Common::checkThat(id < series_.size(), "series id ", id, " is out of range");
    series_[id].sort_first_column = true;
}

/******************************************************************************/
/**
 * Sets whether a ROOT macro prints itself to a png file.
 *
 * @param add_print_command Whether to add the print command
 */
void GDataLog::setAddPrintCommand(bool add_print_command) {
    add_print_command_ = add_print_command;
}

/******************************************************************************/
/**
 * Sets whether the canvas label is shown as the figure's title.
 *
 * @param show_canvas_label Whether to show the canvas label
 */
void GDataLog::setShowCanvasLabel(bool show_canvas_label) {
    show_canvas_label_ = show_canvas_label;
}

/******************************************************************************/
/**
 * Realizes the log into a populated GPlotDesigner: each series' plotter is built from
 * its spec (makePlotter) and filled (appendRow); an overlay is attached as a secondary
 * plotter of its primary. Primaries are registered in declaration order, so the emitted
 * output matches an equivalent hand-built designer.
 *
 * @return The populated GPlotDesigner
 */
GPlotDesigner GDataLog::toDesigner() const {
    GPlotDesigner gpd(canvas_label_, c_x_div_, c_y_div_);
    gpd.setCanvasDimensions(dims_);
    gpd.setAddPrintCommand(add_print_command_);
    gpd.setShowCanvasLabel(show_canvas_label_);

    // Build every series' plotter (primary or overlay) from its spec + rows, sorting
    // by the first column where requested.
    std::vector<std::shared_ptr<GBasePlotter>> built(series_.size());
    for(auto &&[s, p] : std::views::zip(series_, built)) {
        p = makePlotter(s.spec);
        for(const auto &row : s.rows) {
            p->appendRow(row);
        }
        if(s.sort_first_column) {
            p->sortByFirstColumn();
        }
    }

    // Attach overlays to their primary.
    for(std::size_t i = 0; i < series_.size(); ++i) {
        if(const auto &primary = series_[i].primary; primary.has_value()) {
            built[*primary]->registerSecondaryPlotter(built[i]);
        }
    }

    // Register the primaries in declaration order.
    for(std::size_t i = 0; i < series_.size(); ++i) {
        if(not series_[i].primary.has_value()) {
            gpd.registerPlotter(built[i]);
        }
    }
    return gpd;
}

/******************************************************************************/
/*
 * The document of the plot as the given backend writes it, from the log's document (documentOf()).
 */
std::string GDataLog::plot(PlotBackend backend, const std::filesystem::path &plot_name) const {
    const PlotDocument document = documentOf(*this);
    switch(backend) {
    case PlotBackend::ROOT:
        break;
    case PlotBackend::GNUPLOT:
        return emitGnuplot(document);
    case PlotBackend::MATPLOTLIB:
        return emitMatplotlib(document);
    case PlotBackend::OCTAVE:
        return emitOctave(document);
    case PlotBackend::CSV:
        return emitData(document, DataFormat::CSV);
    case PlotBackend::NPZ:
        return emitData(document, DataFormat::NPZ);
    }
    return emitRoot(document, plot_name);
}

/******************************************************************************/
/**
 * Writes the plot to a file through the given backend. The document is written as it is, byte for
 * byte (an export may be binary), and replaces the file only once it is complete.
 *
 * @param path The output file path
 * @param backend The rendering backend (defaults to ROOT)
 */
void GDataLog::writeToFile(const std::filesystem::path &path, PlotBackend backend) const {
    const std::string document = this->plot(backend, path);
    Gem::Common::replaceFileAtomically(
        path,
        [&document](std::ostream &out) {
            out.write(document.data(), static_cast<std::streamsize>(document.size()));
        },
        "GDataLog::writeToFile(\"" + path.string() + "\")"
    );
}

/******************************************************************************/
/**
 * @return The canvas pixel dimensions
 */
std::tuple<std::uint32_t, std::uint32_t> GDataLog::canvasDimensions() const {
    return dims_;
}

/** @return Whether a ROOT macro prints itself to a png file */
bool GDataLog::addPrintCommand() const {
    return add_print_command_;
}

/** @return Whether the canvas label is shown as the figure's title */
bool GDataLog::showCanvasLabel() const {
    return show_canvas_label_;
}

/** @return The canvas label */
std::string const &GDataLog::canvasLabel() const {
    return canvas_label_;
}

/** @return The number of pad columns */
std::size_t GDataLog::padColumns() const {
    return c_x_div_;
}

/** @return The number of pad rows */
std::size_t GDataLog::padRows() const {
    return c_y_div_;
}

/**
 * @param id A series
 * @return The primary whose pad it overlays; none for a primary
 */
std::optional<GDataLog::SeriesId> GDataLog::primaryOf(SeriesId id) const {
    return series_.at(id).primary;
}

/**
 * @param id A series
 * @return Whether its rows are sorted by their first value
 */
bool GDataLog::sortsByFirstColumn(SeriesId id) const {
    return series_.at(id).sort_first_column;
}

/******************************************************************************/
/**
 * The number of declared series (primaries + overlays).
 *
 * @return The series count
 */
std::size_t GDataLog::nSeries() const {
    return series_.size();
}

/******************************************************************************/
/**
 * The plot spec of a series.
 *
 * @param id The series
 * @return Its spec
 */
GPlotSpec const &GDataLog::spec(SeriesId id) const {
    return series_.at(id).spec;
}

/******************************************************************************/
/**
 * The plot spec of a series, to be changed before the log is realized.
 *
 * @param id The series
 * @return Its spec; valid until the next series is declared
 */
GPlotSpec &GDataLog::spec(SeriesId id) {
    return series_.at(id).spec;
}

/******************************************************************************/
/**
 * The rows appended to a series.
 *
 * @param id The series
 * @return Its rows, one value per column each
 */
std::vector<std::vector<double>> const &GDataLog::rows(SeriesId id) const {
    return series_.at(id).rows;
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
