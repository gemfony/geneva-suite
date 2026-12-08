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

#include "GPlotPad.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp" // narrow()
#include "common/GEnumerate.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "dietrich/plotting/GGraphPlots.hpp" // makePlotter()
#include "dietrich/plotting/GPlotDesigner.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace Gem::Dietrich {

namespace {

/******************************************************************************/
/**
 * Points the column views of a series at its storage; called once the storage is complete.
 *
 * @param s The series
 */
void viewColumns(PadSeries &s) {
    s.columns.clear();
    for(const auto &column : s.storage) {
        std::visit([&s](const auto &values) { s.columns.emplace_back(&values); }, column);
    }
}

/******************************************************************************/
/**
 * A series of a data log as the backends draw it: its spec as a plotter of its kind reports it
 * (the defaults and the fixed column names of the kind applied), and its rows as columns, sorted by
 * the first column where the log asks for it. An integer histogram holds its values as int32.
 *
 * @param spec The series' spec
 * @param rows Its rows
 * @param sorted Whether its rows are sorted by their first value
 * @return The series
 */
PadSeries seriesOf(const GPlotSpec &spec, std::vector<std::vector<double>> rows, bool sorted) {
    PadSeries s;
    const auto plotter = makePlotter(spec);
    s.spec = plotter->plotSpec();
    s.spec.markers = spec.markers; // a plotter does not hold markers
    s.plotter_name = plotter->plotterName();
    s.style = drawStyleOf(s.spec);

    const std::size_t n_columns = s.spec.columns.size();
    Gem::Common::checkThat(
        n_columns > 0 or rows.empty(),
        s.plotter_name,
        " does not support generic row append."
    );
    for(const auto &row : rows) {
        Gem::Common::checkThat(
            row.size() == n_columns,
            "row size ",
            row.size(),
            " != axis count ",
            n_columns
        );
    }
    if(sorted) {
        std::ranges::stable_sort(rows, {}, [](const std::vector<double> &row) {
            return row.front();
        });
    }
    for(std::size_t c = 0; c < n_columns; ++c) {
        if(s.spec.kind == PlotKind::HIST_1I) {
            std::vector<std::int32_t> values;
            values.reserve(rows.size());
            for(const auto &row : rows) {
                values.push_back(Gem::Common::narrow<std::int32_t>(row[c]));
            }
            s.storage.emplace_back(std::move(values));
        }
        else {
            std::vector<double> values;
            values.reserve(rows.size());
            for(const auto &row : rows) {
                values.push_back(row[c]);
            }
            s.storage.emplace_back(std::move(values));
        }
    }
    viewColumns(s);
    return s;
}

/******************************************************************************/
/**
 * A plotter's series as the backends draw it: what the plotter reports, its columns copied.
 *
 * @param p The plotter
 * @return The series
 */
PadSeries seriesOf(const GBasePlotter &p) {
    PadSeries s;
    s.spec = p.plotSpec();
    s.plotter_name = p.plotterName();
    s.ds_marker = p.dsMarker();
    s.style = drawStyleOf(s.spec);
    for(const auto &column : p.dataColumns()) {
        std::visit([&s](const auto *values) { s.storage.emplace_back(*values); }, column);
    }
    viewColumns(s);
    return s;
}

/******************************************************************************/
/**
 * The legend of a pad, in the one form every backend draws it. A legend names series, so it lists
 * the series of the pad that carry a label, the primary first and then the overlays in their
 * order; a label of white space only names nothing. Each entry's sample shows how its series is
 * drawn (legendSampleOf()). A pad with a single series shows its label as the pad's title and gets
 * no legend, and so does a pad none of whose series is labelled -- in 2-d and 3-d alike.
 *
 * @param series The series of the pad
 * @return The entries; empty: the pad has no legend
 */
std::vector<GLegendEntry> legendOf(const std::vector<PadSeries> &series) {
    std::vector<GLegendEntry> entries;
    if(series.size() < 2) {
        return entries;
    }
    for(const auto &[pos, s] : Gem::Common::enumerate(series)) {
        if(isLegendLabel(s.spec.name)) {
            entries.push_back(
                {.series = static_cast<std::size_t>(pos),
                 .label = s.spec.name,
                 .sample = legendSampleOf(s.style),
                 .line_width = s.style.line_width,
                 .line_style = s.style.line_style}
            );
        }
    }
    return entries;
}

/******************************************************************************/
/**
 * Where the legend of a pad lies, as the backends place it: the primary's choice, with FREEST
 * resolved from the data of the pad's series -- those drawn with a line as curves, the others as
 * points, each by its x and y values -- into the corner that covers the fewest of them; on a 3-d
 * pad it is AUTO.
 *
 * @param series The series of the pad
 * @param legend The pad's legend (legendOf())
 * @return The legend position, never FREEST
 */
LegendPosition
legendPlaceOf(const std::vector<PadSeries> &series, const std::vector<GLegendEntry> &legend) {
    const GPlotSpec &primary = series.front().spec;
    const LegendPosition position = primary.legend.value_or(LegendPosition::AUTO);
    if(position != LegendPosition::FREEST) {
        return position;
    }
    if(isThreeDimensional(primary)) {
        return LegendPosition::AUTO;
    }
    std::vector<std::vector<std::pair<double, double>>> curves;
    std::vector<std::vector<std::pair<double, double>>> points;
    const auto value = [](const GPlotColumn &c, std::size_t i) {
        return std::visit([i](const auto *v) { return static_cast<double>((*v)[i]); }, c);
    };
    for(const auto &s : series) {
        if(s.columns.size() < 2) {
            continue; // nothing to place (a 1-d histogram, a function)
        }
        // x and y: a graph with errors stores (x, ex, y, ey)
        const std::size_t y_col = s.spec.kind == PlotKind::GRAPH_2D_ERR ? 2 : 1;
        const std::size_t n = std::visit([](const auto *v) { return v->size(); }, s.columns[0]);
        std::vector<std::pair<double, double>> xy;
        xy.reserve(n);
        for(std::size_t i = 0; i < n; ++i) {
            xy.emplace_back(value(s.columns[0], i), value(s.columns[y_col], i));
        }
        (s.style.line ? curves : points).push_back(std::move(xy));
    }
    // The width the legend's box will take: a label too long for the box at the smallest text size
    // widens it. Estimated from the longest label, at an average width of a character of 0.55 of
    // the text's height and a pad four parts wide to three high, plus the samples; a little more
    // than ROOT measures, so that the estimate errs to the free side.
    std::size_t longest = 0;
    for(const auto &e : legend) {
        longest = std::max(longest, e.label.size());
    }
    const double width =
        (static_cast<double>(longest) * 0.55 * LEGEND_MIN_TEXT_SIZE * 0.75 / 0.95) + 0.08;
    return freestLegendCorner(
        curves,
        points,
        std::max<std::size_t>(1, legend.size()),
        primary.x_log,
        primary.y_log,
        width
    );
}

/******************************************************************************/
/**
 * Refuses the markers a pad cannot draw: any marker on a 3-d pad (not drawn yet), and a marker with
 * a height on a 2-d pad.
 *
 * @param series The series of the pad
 */
void checkMarkers(const std::vector<PadSeries> &series) {
    const bool three_d = isThreeDimensional(series.front().spec);
    for(const auto &s : series) {
        for(const auto &[pos, marker] : Gem::Common::enumerate(s.spec.markers)) {
            Gem::Common::checkThat(
                not three_d,
                "markers on a 3-d pad are not drawn yet (marker ",
                pos,
                " of series \"",
                s.spec.name,
                "\")"
            );
            Gem::Common::checkThat(
                not marker.z.has_value(),
                "marker ",
                pos,
                " of series \"",
                s.spec.name,
                "\" has a z value, but its pad is 2-d"
            );
        }
    }
}

/******************************************************************************/
/**
 * A pad of the given series, with its legend.
 *
 * @param series The primary, then its overlays
 * @return The pad
 */
PlotPad padOf(std::vector<PadSeries> series) {
    checkMarkers(series);
    PlotPad pad;
    pad.series = std::move(series);
    pad.legend = legendOf(pad.series);
    pad.legend_place = legendPlaceOf(pad.series, pad.legend);
    return pad;
}

} // anonymous namespace

/******************************************************************************/
/*
 * The document of a data log (see the declaration).
 */
PlotDocument documentOf(const GDataLog &log) {
    PlotDocument document;
    document.canvas.label = log.canvasLabel();
    document.canvas.x_div = log.padColumns();
    document.canvas.y_div = log.padRows();
    std::tie(document.canvas.x_dim, document.canvas.y_dim) = log.canvasDimensions();
    document.canvas.add_print_command = log.addPrintCommand();
    document.canvas.show_canvas_label = log.showCanvasLabel();

    // The pads in the order of their primaries, then the overlays in their order
    std::vector<std::vector<PadSeries>> pads;
    std::vector<std::optional<std::size_t>> pad_of_primary(log.nSeries());
    for(GDataLog::SeriesId id = 0; id < log.nSeries(); ++id) {
        if(not log.primaryOf(id).has_value()) {
            pad_of_primary[id] = pads.size();
            pads.emplace_back();
            pads.back().push_back(seriesOf(log.spec(id), log.rows(id), log.sortsByFirstColumn(id)));
        }
    }
    for(GDataLog::SeriesId id = 0; id < log.nSeries(); ++id) {
        if(const auto primary = log.primaryOf(id); primary.has_value()) {
            auto &pad = pads.at(pad_of_primary.at(*primary).value());
            PadSeries s = seriesOf(log.spec(id), log.rows(id), log.sortsByFirstColumn(id));
            Gem::Common::checkThat(
                s.plotter_name == pad.front().plotter_name,
                "Received incompatible secondary plotter\n",
                s.plotter_name,
                " in plotter ",
                pad.front().plotter_name
            );
            pad.push_back(std::move(s));
        }
    }
    for(auto &series : pads) {
        document.pads.push_back(padOf(std::move(series)));
    }
    return document;
}

/******************************************************************************/
/*
 * The document of a plot designer (see the declaration).
 */
PlotDocument documentOf(
    const GPlotDesigner &gpd,
    const std::vector<std::shared_ptr<GBasePlotter>> &plotters,
    std::size_t x_div,
    std::size_t y_div
) {
    PlotDocument document;
    document.canvas.label = gpd.canvasLabel();
    document.canvas.x_div = x_div;
    document.canvas.y_div = y_div;
    std::tie(document.canvas.x_dim, document.canvas.y_dim) = gpd.canvasDimensions();
    document.canvas.add_print_command = gpd.addPrintCommand();
    document.canvas.show_canvas_label = gpd.showCanvasLabel();
    document.canvas.indent = gpd.indent();
    for(const auto &p : plotters) {
        std::vector<PadSeries> series;
        series.push_back(seriesOf(*p));
        for(const auto &overlay : p->secondaryPlotters()) {
            series.push_back(seriesOf(*overlay));
        }
        document.pads.push_back(padOf(std::move(series)));
    }
    return document;
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
