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

#include "dietrich/plotting/GPlotSink.hpp"

// Standard header files go here
#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <utility>

// Geneva header files go here
#include "common/GCommonHelperFunctions.hpp" // backupExistingFile()
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/record/GCsvSink.hpp"
#include "dietrich/plotting/GPlotDesigner.hpp"
#include <cstddef>
#include <span>
#include <vector>

namespace Gem::Dietrich {

using Gem::Common::Record::asNumber;
using Gem::Common::Record::ColumnType;
using Gem::Common::Record::GRow;
using Gem::Common::Record::GStreamInfo;

namespace {

/******************************************************************************/
/**
 * @brief The number of distinct values of one column of a series' rows
 * @param rows The rows
 * @param column The column
 * @return The number, at least 1
 */
std::size_t distinctValues(std::vector<std::vector<double>> const &rows, std::size_t column) {
    std::set<double> values;
    for(auto const &row : rows) {
        if(column < row.size()) {
            values.insert(row[column]);
        }
    }
    return std::max<std::size_t>(values.size(), 1);
}

} /* namespace */

/******************************************************************************/
/**
 * A sink that writes the given plot through the given backend.
 *
 * @param layout The canvas and the series (their GPlotSpec::columns name stream columns), without data
 * @param backend The backend the plot is written through; not DATA (refused: the stream's data
 *        are written by its GCsvSink or GJsonLinesSink)
 */
GPlotSink::GPlotSink(GDataLog layout, PlotBackend backend)
  : log_(std::move(layout))
  , backend_(backend) {
    if(backend_ == PlotBackend::DATA) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The DATA backend writes the data, not a plot: the data of a stream are written by "
               "its GCsvSink or GJsonLinesSink (whose file a DATA plot would also take)"
            << '\n'
        );
    }
}

/******************************************************************************/
/**
 * Matches each series to the stream's columns and fixes the file.
 *
 * @param info The stream
 */
void GPlotSink::open(GStreamInfo const &info) {
    path_ = info.directory / (info.name + makeEmitter(backend_)->fileExtension());
    feeds_.assign(log_.nSeries(), {});
    for(std::size_t id = 0; id < log_.nSeries(); ++id) {
        auto const &wanted = log_.spec(id).columns;
        for(auto const &name : wanted) {
            const auto it =
                std::ranges::find(info.columns, name, &Gem::Common::Record::GColumn::name);
            if(it == info.columns.end()) {
                continue;
            }
            if(it->type == ColumnType::TEXT) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "The column \"" << name << "\" of the stream \"" << info.name
                    << "\" holds text, which cannot be plotted" << '\n'
                );
            }
            feeds_[id].push_back(static_cast<std::size_t>(it - info.columns.begin()));
        }
        if(not feeds_[id].empty() && feeds_[id].size() != wanted.size()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "The series \"" << log_.spec(id).name << "\" of the plot of the stream \""
                << info.name << "\" names " << wanted.size() << " columns, of which only "
                << feeds_[id].size() << " are columns of the stream" << '\n'
            );
        }
    }
    if(info.resume && not info.csv_file.empty()) {
        this->plotEarlierRows_(info);
    }
    opened_ = true; // a refused stream writes no plot
}

/******************************************************************************/
/**
 * Adds the earlier rows of a resumed stream: those of the stream's CSV file (if it was written
 * for the same columns) up to the resume value, the rows the CSV sink keeps when it cuts the file
 * back. A row that cannot be read is left out.
 *
 * @param info The stream
 */
void GPlotSink::plotEarlierRows_(GStreamInfo const &info) {
    const auto rows = Gem::Common::Record::GCsvSink::readValues(info.csv_file, info.columns);
    if(not rows) {
        return;
    }
    std::optional<std::size_t> resume_column;
    if(not info.resume_column.empty()) {
        const auto it = std::ranges::find(
            info.columns,
            info.resume_column,
            &Gem::Common::Record::GColumn::name
        );
        resume_column = static_cast<std::size_t>(it - info.columns.begin());
    }
    for(auto const &row : *rows) {
        if(resume_column && asNumber(row[*resume_column]) > info.resume_after) {
            continue;
        }
        GPlotSink::write(std::span<GRow const>(&row, 1));
    }
}

/******************************************************************************/
/**
 * Adds each row to every series drawn from the stream.
 *
 * @param rows The rows
 */
void GPlotSink::write(std::span<GRow const> rows) {
    std::vector<double> values;
    for(auto const &row : rows) {
        for(std::size_t id = 0; id < feeds_.size(); ++id) {
            if(feeds_[id].empty()) {
                continue;
            }
            values.clear();
            for(std::size_t const column : feeds_[id]) {
                values.push_back(asNumber(row.at(column)));
            }
            log_.append(id, values);
        }
    }
}

/******************************************************************************/
/**
 * Completes the plot (bins of histograms, then completeLog_()) and writes it, backing up an
 * existing file first. A sink whose open() failed writes nothing.
 */
void GPlotSink::close() {
    if(not opened_) {
        return;
    }
    for(std::size_t id = 0; id < log_.nSeries(); ++id) {
        GPlotSpec &spec = log_.spec(id);
        if(spec.kind != PlotKind::HIST_1D && spec.kind != PlotKind::HIST_2D) {
            continue;
        }
        if(not spec.n_bins_x) {
            spec.n_bins_x = distinctValues(log_.rows(id), 0);
        }
        if(spec.kind == PlotKind::HIST_2D && not spec.n_bins_y) {
            spec.n_bins_y = distinctValues(log_.rows(id), 1);
        }
    }
    this->completeLog_(log_);

    Gem::Common::backupExistingFile(path_.string(), "GPlotSink::close(): Warning!");
    GPlotDesigner designer = log_.toDesigner();
    designer.setEmitter(makeEmitter(backend_));
    designer.writeToFile(path_);
}

/******************************************************************************/
/**
 * The file of the plot.
 *
 * @return Its path, once the sink is open
 */
std::filesystem::path const &GPlotSink::path() const {
    return path_;
}

/******************************************************************************/
/**
 * Called at the end, before the plot is written. The default does nothing.
 *
 * @param log The plot, with its data
 */
void GPlotSink::completeLog_([[maybe_unused]] GDataLog &log) { /* nothing */
}

/******************************************************************************/

} /* namespace Gem::Dietrich */
