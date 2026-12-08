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
#include "common/GEnumerate.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numeric>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, makeMember, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

/******************************************************************************/
/**
 * The gnuplot-script file extension.
 *
 * @return The string ".gp"
 */
std::string GGnuplotEmitter::fileExtension() const {
    return {".gp"};
}

namespace {

/** @brief The gnuplot backend, as the shared script driver (GPlotDetail.hpp) needs it */
constexpr ScriptBackend GNUPLOT_BACKEND{
    .with_histograms = false,
    .where = "GGnuplotEmitter::emitDocument()",
    .name = "gnuplot"
};

/**
 * Grid nodes per axis onto which a projected surface's scattered points are interpolated, unless
 * the spec sets a resolution of its own (GPlotSpec::n_bins_x, GPlotSpec::n_bins_y).
 */
constexpr int GNUPLOT_SURFACE_GRID = 50;

// How dgrid3d weighs the scattered points of a surface: by the inverse 8th power of their distance.
// Its default (the first power) averages over far points and leaves a spike at every data point;
// "splines" draws through the points but solves one linear system over all of them (about a minute
// for 5000 points), the weighting takes grid points times data points.
constexpr std::string_view GNUPLOT_SURFACE_WEIGHTING = "qnorm 8";

/******************************************************************************/
// Reading a GPlotColumn (the type-tagged float64 / int32 view a plotter exposes via
// dataColumns()); gnuplot draws the graph plotters, whose columns are float64.

/**
 * @brief The double-typed value vector behind a column. Only valid for a column known
 * to be float64 (the graph plotters, whose axes are always double); throws otherwise.
 */
const std::vector<double> &asDoubleColumn(const GPlotColumn &c) {
    return *std::get<const std::vector<double> *>(c);
}

/******************************************************************************/
// Helpers backing the gnuplot backend. A "dataset" is one plotter's data, written as a `$Dn`
// datablock; a "spec" is the `with <style> title "..."` fragment that draws that dataset inside a
// (s)plot command.

/**
 * @brief gnuplot's dash pattern of a line style ("-" a short dash, "_" a long one, "." a dot);
 * empty for a solid line
 */
std::string_view gnuplotDashType(LineStyle line_style) {
    // In the order of LineStyle's values, STRAIGHT (1) to LONG_DASHED (7)
    static constexpr std::array<std::string_view, 7> DASHES{"", "-", ".", "-.", "_.", "_..", "_"};
    return DASHES.at(static_cast<std::size_t>(line_style) - 1);
}

/**
 * @brief The `with <style> ...` spec for a plotter's dataset (the dataset source -- a named
 * datablock -- is prepended by the caller). gnuplot cannot read inline `'-'` data inside a
 * `set multiplot` block, so each dataset is emitted as a `$Dn` datablock and referenced here.
 * @p title is the dataset's key clause: `title "..."` for a series the pad's legend lists,
 * `notitle` for any other (see keyClause()).
 */
std::string datasetSpec(const PadSeries &p, PlotKind k, const std::string &title) {
    GClassicStream spec;
    // How the series is drawn (PadSeries::style); gnuplot's key draws its sample from it.
    const GDrawStyle &style = p.style;
    const std::string lines_points = [&style] -> std::string {
        if(not style.line) {
            return "points pointtype 7";
        }
        return style.markers ? "linespoints" : "lines";
    }();
    switch(k) {
    case PlotKind::GRAPH_2D:
        spec << "with " << (style.fill ? "filledcurves y1=0" : lines_points) << " " << title;
        break;
    case PlotKind::GRAPH_2D_ERR:
        spec << "with " << (style.line ? "xyerrorlines" : "xyerrorbars") << " " << title;
        break;
    case PlotKind::GRAPH_3D:
        // A colour map of the graph's own drawing arguments is drawn as its points: gnuplot's
        // pm3d needs gridded data (a projection gives it).
        spec << "with " << (style.colour_map ? "points pointtype 7" : lines_points) << " " << title;
        break;
    case PlotKind::GRAPH_4D:
        spec << "using 1:2:3:4 with points palette pointtype 7 " << title;
        break;
    default: // unreachable: validateScriptPads rejected the histogram kinds up front
        break;
    }
    const std::uint32_t width = p.spec.line_width.value_or(0);
    if(width > 0 && (k == PlotKind::GRAPH_2D || k == PlotKind::GRAPH_2D_ERR)) {
        spec << " linewidth " << width;
    }
    if(const auto dashes = gnuplotDashType(style.line_style); not dashes.empty()) {
        spec << " dashtype \"" << dashes << "\"";
    }
    return spec.str();
}

/**
 * @brief The key clause of the pad's series @p series: `title "<label>"` if the pad's legend
 * (PlotPad::legend) lists it, otherwise `notitle`, so that the key names exactly
 * the series the description names, in its order (the order of the datasets).
 */
std::string keyClause(const std::vector<GLegendEntry> &entries, std::size_t series) {
    for(const auto &e : entries) {
        if(e.series == series) {
            return "title \"" + backslashEscape(e.label) + "\"";
        }
    }
    return "notitle";
}

/** @brief gnuplot's name of a legend corner ("bottom right", ...); AUTO has none */
std::string_view gnuplotKeyPosition(LegendPosition position) {
    switch(position) {
    case LegendPosition::TOP_LEFT:
        return "top left";
    case LegendPosition::TOP_RIGHT:
        return "top right";
    case LegendPosition::BOTTOM_LEFT:
        return "bottom left";
    case LegendPosition::BOTTOM_RIGHT:
        return "bottom right";
    case LegendPosition::CENTER_RIGHT:
        return "right center";
    case LegendPosition::AUTO:
    case LegendPosition::FREEST: // FREEST is resolved before (PlotPad::legend_place)
        break;
    }
    return {};
}

/**
 * @brief A plotter's data rows (one point per line). Used as the body of a gnuplot `$Dn << EOD`
 * datablock, so it carries no `e`/`EOD` terminator -- the caller adds it. The columns are written
 * in storage order (see the spec's columns), except for a graph with errors, whose stored
 * (x, ex, y, ey) becomes the `x y xdelta ydelta` that gnuplot's xyerrorbars style expects. The
 * graph plotters store doubles only.
 */
std::string datasetRows(const PadSeries &p, PlotKind k, const std::string &indent) {
    GClassicStream rows;
    const auto &cols = p.columns;
    std::vector<std::size_t> order(cols.size());
    std::ranges::iota(order, std::size_t{0});
    if(k == PlotKind::GRAPH_2D_ERR) {
        order = {0, 2, 1, 3};
    }
    const std::size_t n = cols.empty() ? 0 : asDoubleColumn(cols[0]).size();
    for(std::size_t i = 0; i < n; ++i) {
        rows << indent;
        for(const auto &[pos, c] : Gem::Common::enumerate(order)) {
            rows << (pos == 0 ? "" : " ") << asDoubleColumn(cols[c])[i];
        }
        rows << '\n';
    }
    return rows.str();
}

/******************************************************************************/
/**
 * @brief gnuplot's point type for a marker shape: circle 6 / 7, triangle 8 / 9 (open / closed),
 * and its star (3) for both stars
 */
int gnuplotPointType(Marker m) {
    switch(m) {
    case Marker::OPEN_CIRCLE:
        return 6;
    case Marker::CLOSED_CIRCLE:
        return 7;
    case Marker::OPEN_TRIANGLE:
        return 8;
    case Marker::CLOSED_TRIANGLE:
        return 9;
    case Marker::OPEN_STAR:
    case Marker::CLOSED_STAR:
        return 3;
    case Marker::NONE:
        break;
    }
    return 0;
}

/******************************************************************************/
/**
 * @brief Emits the `$Dn` datablocks -- one per primary-or-secondary graph, in plot order -- up front.
 *
 * gnuplot cannot read an inline `'-'` dataset from inside a `set multiplot` block (it warns "Reading from
 * '-' inside a multiplot not supported" and renders nothing), so every dataset is emitted here as a named
 * `$Dn` datablock and referenced from the plot commands later. The datablock counter advances in the SAME
 * order emitMultiplot() references it, so `$Dn` lines up with its data.
 *
 * @param result The script stream to append to
 * @param pads The pads of the document
 * @param max_plots The pad-grid capacity; pads beyond it are skipped
 */
void emitDatablocks(
    GClassicStream &result,
    const std::vector<PlotPad> &pads,
    std::size_t max_plots
) {
    std::size_t db_idx = 0;
    for(const auto &[pad_idx, pad] : Gem::Common::enumerate(pads) | std::views::take(max_plots)) {
        // The pad's markers, one row each, drawn point by point (emitMultiplot()).
        if(const auto markers = padMarkers(pad); not markers.empty()) {
            result << "$M" << pad_idx << " << EOD" << '\n';
            for(const auto &m : markers) {
                result << markerCoordinates(m, " ") << '\n';
            }
            result << "EOD" << '\n';
        }
        for(const auto &dp : pad.series) {
            result << "$D" << db_idx << " << EOD" << '\n'
                   << datasetRows(dp, scriptKindOf(dp, GNUPLOT_BACKEND), "") << "EOD" << '\n';
            // A projected surface is drawn with pm3d, which needs gridded data: the scattered points
            // are interpolated onto a regular grid ONCE, into $Gn, and the gridding is switched off
            // again so that the pad's overlays keep their own points.
            if(projectionOf(dp) != SurfaceProjection::NONE) {
                const GPlotSpec &spec = dp.spec;
                // gnuplot's "rows" run along x, its "columns" along y.
                result << "set dgrid3d " << spec.n_bins_x.value_or(GNUPLOT_SURFACE_GRID) << ","
                       << spec.n_bins_y.value_or(GNUPLOT_SURFACE_GRID) << " "
                       << GNUPLOT_SURFACE_WEIGHTING << '\n'
                       << "set table $G" << db_idx << '\n'
                       << "splot $D" << db_idx << " using 1:2:3" << '\n'
                       << "unset table" << '\n'
                       << "unset dgrid3d" << '\n';
            }
            ++db_idx;
        }
    }
}

/******************************************************************************/
/**
 * @brief Emits the `set multiplot` grid: the layout header, then per pad the axis labels / title and a
 * `plot`/`splot` referencing the datablocks emitted by emitDatablocks(), then `unset multiplot`.
 *
 * The datablock reference counter advances in the SAME order as emitDatablocks(), so `$Dn` lines up with
 * its data.
 *
 * @param result The script stream to append to
 * @param pads The pads of the document
 * @param max_plots The pad-grid capacity; pads beyond it are skipped
 * @param rows The number of pad rows (c_y_div)
 * @param cols The number of pad columns (c_x_div)
 * @param canvas_label The overall canvas title
 * @param show_canvas_label Whether the canvas title is shown
 * @param indent The per-line indentation string
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one pass over the pads; its datablock counter must advance as emitDatablocks()'s does
void emitMultiplot(
    GClassicStream &result,
    const std::vector<PlotPad> &pads,
    std::size_t max_plots,
    std::size_t rows,
    std::size_t cols,
    const std::string &canvas_label,
    bool show_canvas_label,
    const std::string &indent
) {
    // The multiplot grid (rows = c_y_div, cols = c_x_div), with the canvas label as its title
    // unless the figure leaves it out.
    result << "set multiplot layout " << rows << "," << cols;
    if(show_canvas_label) {
        result << " title \"" << backslashEscape(canvas_label) << "\"";
    }
    result << '\n' << '\n';

    // Per pad: axis labels / title, then a plot/splot referencing the datablocks. The datablock counter
    // advances in the SAME order as emitDatablocks(), so $Dn lines up with its data.
    std::size_t db_ref = 0;
    // A logarithmic scale stays in force from one pad of a multiplot to the next, so the emitter
    // keeps track of it and switches it off again for a pad that wants a linear axis.
    bool log_x_in_force = false;
    bool log_y_in_force = false;
    for(const auto &[pad_idx, plot_pad] :
        Gem::Common::enumerate(pads) | std::views::take(max_plots)) {
        const PadSeries &p = plot_pad.primary();
        const PlotKind k = scriptKindOf(p, GNUPLOT_BACKEND);
        const bool three_d = isThreeDimensionalScript(k);

        // Per-pad axis labels and title.
        result << indent << "set xlabel \"" << backslashEscape(p.spec.x_label) << "\"" << '\n'
               << indent << "set ylabel \"" << backslashEscape(p.spec.y_label) << "\"" << '\n';
        if(three_d) {
            result << indent << "set zlabel \"" << backslashEscape(p.spec.z_label) << "\"" << '\n';
        }
        result << indent << "set title \"" << backslashEscape(padTitleOf(p)) << "\"" << '\n';
        // The pad's legend, as the description lists it: none at all (gnuplot would show a key for
        // a single series), or in a chosen corner. The default is restored after the pad's plot
        // command.
        const auto &entries = plot_pad.legend;
        // AUTO on a 3-d pad is the upper left, as in the other backends.
        std::string key_position{gnuplotKeyPosition(plot_pad.legend_place)};
        if(key_position.empty() and three_d) {
            key_position = "top left";
        }
        if(entries.empty()) {
            result << indent << "unset key" << '\n';
        }
        else if(not key_position.empty()) {
            result << indent << "set key " << key_position << '\n';
        }
        if(p.spec.x_log != log_x_in_force) {
            log_x_in_force = p.spec.x_log;
            result << indent << (log_x_in_force ? "set" : "unset") << " logscale x" << '\n';
        }
        if(p.spec.y_log != log_y_in_force) {
            log_y_in_force = p.spec.y_log;
            result << indent << (log_y_in_force ? "set" : "unset") << " logscale y" << '\n';
        }

        // GGraph4D maps its w-component to a colour palette.
        if(k == PlotKind::GRAPH_4D) {
            result << indent << "set palette" << '\n';
        }

        // This pad's datasets (primary first, then its overlays).
        const auto &pad = plot_pad.series;

        // The (s)plot command: one `$Dn <style>` reference per dataset, comma-separated.
        // A projected surface: pm3d draws the gridded data as a coloured surface (s) and its colour
        // map on the base (b) or top (t) of the box. The z range is pinned to the data and the base
        // plane put at its minimum, so the map lies exactly at the data's minimum or maximum.
        const SurfaceProjection proj = projectionOf(p);
        // The floor of the box, where shadows are drawn: the projected surface's minimum, else the
        // lowest z of the pad's 3-d data (gnuplot's autoscaled floor lies at or below it).
        double z_floor = 0.;
        if(three_d) {
            bool first = true;
            for(const auto &dp : pad) {
                if(dp.columns.size() >= 3) {
                    const double lo = columnRange(dp.columns[2]).first;
                    z_floor = first ? lo : std::min(z_floor, lo);
                    first = false;
                }
            }
        }
        if(proj != SurfaceProjection::NONE) {
            auto [z_lo, z_hi] = columnRange(p.columns[2]);
            if(not(z_hi > z_lo)) {
                z_hi = z_lo + 1.;
            }
            z_floor = z_lo;
            const char *where = (proj == SurfaceProjection::FLOOR) ? "b" : "t";
            result << indent << "set pm3d at " << where << (drawsSurface(p) ? "s" : "") << '\n'
                   << indent << "set zrange [" << z_lo << ":" << z_hi << "]" << '\n'
                   << indent << "set xyplane at " << z_lo << '\n';
        }

        // The labels of the pad's markers, beside their points; removed again after the plot.
        const auto markers = padMarkers(plot_pad);
        bool labelled = false;
        for(const auto &[pos, m] : Gem::Common::enumerate(markers)) {
            if(not m.label.empty()) {
                result << indent << "set label " << pos + 1 << " \"" << backslashEscape(m.label)
                       << "\" at " << markerCoordinates(m, ",")
                       << " offset character 1,0 textcolor rgb \"" << scriptColour(m.colour).hex
                       << "\" front" << '\n';
                labelled = true;
            }
        }

        result << indent << (three_d ? "splot " : "plot ");
        for(std::size_t i = 0; i < pad.size(); ++i) {
            result << (i == 0 ? "" : ", ");
            if(i == 0 && proj != SurfaceProjection::NONE) {
                result << "$G" << db_ref << " with pm3d " << keyClause(entries, i);
            }
            else {
                if(three_d && castsFloorShadow(pad[i])) {
                    // The points' shadows on the floor, small and grey, drawn before the points.
                    result << "$D" << db_ref << " using 1:2:(" << z_floor
                           << ") with points pointtype 7 pointsize 0.3 linecolor rgb \"gray60\" "
                              "notitle, ";
                }
                result << "$D" << db_ref << ' '
                       << datasetSpec(
                              pad[i],
                              scriptKindOf(pad[i], GNUPLOT_BACKEND),
                              keyClause(entries, i)
                          );
            }
            ++db_ref;
        }
        // The markers, each a point of the pad's marker datablock.
        for(const auto &[pos, m] : Gem::Common::enumerate(markers)) {
            if(m.shape != Marker::NONE) {
                result << ", $M" << pad_idx << " every ::" << pos << "::" << pos
                       << " with points pointtype " << gnuplotPointType(m.shape) << " pointsize "
                       << m.size << " linecolor rgb \"" << scriptColour(m.colour).hex
                       << "\" notitle";
            }
        }
        result << '\n' << '\n';
        if(labelled) {
            result << indent << "unset label" << '\n';
        }
        if(entries.empty() or not key_position.empty()) {
            result << indent << "set key default" << '\n';
        }

        if(proj != SurfaceProjection::NONE) {
            // Restore the defaults for the next pad of the multiplot.
            result << indent << "unset pm3d" << '\n'
                   << indent << "set autoscale z" << '\n'
                   << indent << "set xyplane relative 0.5" << '\n';
        }
    }

    result << "unset multiplot" << '\n';
}

} // anonymous namespace

/******************************************************************************/
/**
 * Emits a gnuplot script for the graph plotters (GGraph2D / GGraph2ED / GGraph3D /
 * GGraph4D). Any other plotter type triggers a clear GException. The script
 * is terminal-agnostic (the caller / validity harness prepends `set terminal` and
 * `set output`): it lays the pads out as a `set multiplot` grid and, per pad, sets
 * the axis labels and title and emits a `plot`/`splot` that draws the datablock of each
 * primary-or-secondary plotter sharing that pad.
 *
 * The key follows the pad's legend description (PlotPad::legend): the datasets of
 * the series it lists carry their label as title, every other dataset `notitle`, and a pad whose
 * legend is empty -- a single series, or none labelled -- has no key. Its limitation is stated
 * with the class (GPlotEmitter.hpp).
 *
 * @param gpd The designer holding the graph plotters and canvas configuration
 * @return The complete gnuplot script as a string
 */
std::string GGnuplotEmitter::emitDocument(const GPlotDesigner &gpd) const {
    return emitGnuplot(documentOf(gpd, gpd.plotters_cnt_, gpd.c_x_div_, gpd.c_y_div_));
}

/******************************************************************************/
/**
 * The gnuplot script of a document (see GGnuplotEmitter::emitDocument()).
 *
 * @param document The document
 * @return The script
 */
std::string emitGnuplot(const PlotDocument &document) {
    const std::size_t cols = document.canvas.x_div;
    const std::size_t rows = document.canvas.y_div;
    const std::size_t max_plots = cols * rows;

    GClassicStream result;

    // Validate ALL pads up front, so a partial script is never produced for an unsupported plot
    // kind (the gnuplot backend draws only the graphs); a 2-d and a 3-d graph cannot share one pad.
    validateScriptPads(document.pads, GNUPLOT_BACKEND);
    warnPadOverflow(GNUPLOT_BACKEND.where, document.canvas.label, document.pads.size(), max_plots);

    // gnuplot cannot read an inline `'-'` dataset from inside a `set multiplot` block, so every dataset
    // is emitted up front as a named `$Dn` datablock (pass 1) and referenced from the plot commands in
    // the multiplot grid (pass 2). Both passes walk the pads in the same order, so `$Dn` lines up.
    emitDatablocks(result, document.pads, max_plots);
    result << '\n';
    emitMultiplot(
        result,
        document.pads,
        max_plots,
        rows,
        cols,
        document.canvas.label,
        document.canvas.show_canvas_label,
        document.canvas.indent
    );

    return result.str();
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
