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

#include "common/GClassicStream.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include "dietrich/plotting/detail/GPlotDetail.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <ios>
#include <istream>
#include <limits>
#include <locale>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <sstream>
#include <tuple>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, make_member, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

/******************************************************************************/
/**
 * The gnuplot-script file extension.
 *
 * @return The string ".gp"
 */
std::string GnuplotEmitter::fileExtension() const {
    return {".gp"};
}

namespace {

/**
 * Grid nodes per axis onto which a projected surface's scattered points are interpolated, unless
 * the graph sets a resolution of its own (GGraph3D::setSurfaceResolution()).
 */
constexpr int GNUPLOT_SURFACE_GRID = 50;

/******************************************************************************/
// Shared helpers for reading a GPlotColumn (the type-tagged float64 / int32 view a
// plotter exposes via dataColumns()). These let every non-ROOT backend consume a
// column generically; an int32 column streams as integers and exports as a real
// int32 numpy array, while a double column is unchanged. Declared first so the
// gnuplot, matplotlib and data sections below can all use them.

/**
 * @brief The double-typed value vector behind a column. Only valid for a column known
 * to be float64 (the graph plotters, whose axes are always double); throws otherwise.
 */
const std::vector<double> &asDoubleColumn(const GPlotColumn &c) {
    return *std::get<const std::vector<double> *>(c);
}

/******************************************************************************/
// Helpers backing the gnuplot backend. A "dataset" is one plotter's inline data
// block (`x y ...` rows terminated by `e`); a "spec" is the leading
// `'-' with <style> title "..."` fragment naming that dataset inside a (s)plot
// command. The graph plotters expose their columns via the public const
// column<I>() accessor added to GDataCollectorT.

/**
 * @brief gnuplot's dash pattern of a line style ("-" a short dash, "_" a long one, "." a dot);
 * empty for a solid line
 */
std::string_view gnuplotDashType(gLineStyle line_style) {
    // In the order of gLineStyle's values, straight (1) to longdashed (7)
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
std::string datasetSpec(const GBasePlotter &p, ScriptKind k, const std::string &title) {
    GClassicStream spec;
    // How the series is drawn (GBasePlotter::drawStyle()); gnuplot's key draws its sample from it.
    const GDrawStyle style = p.drawStyle();
    const std::string lines_points = [&style] -> std::string {
        if(not style.line) {
            return "points pointtype 7";
        }
        return style.markers ? "linespoints" : "lines";
    }();
    switch(k) {
    case ScriptKind::G2D:
        spec << "with " << (style.fill ? "filledcurves y1=0" : lines_points) << " " << title;
        break;
    case ScriptKind::G2ED:
        spec << "with " << (style.line ? "xyerrorlines" : "xyerrorbars") << " " << title;
        break;
    case ScriptKind::G3D:
        // A colour map of the graph's own drawing arguments is drawn as its points: gnuplot's
        // pm3d needs gridded data (a projection gives it).
        spec << "with " << (style.colour_map ? "points pointtype 7" : lines_points) << " " << title;
        break;
    case ScriptKind::G4D:
        spec << "using 1:2:3:4 with points palette pointtype 7 " << title;
        break;
    default: // unreachable: validateScriptPads rejected the histogram kinds up front
        break;
    }
    if(p.lineWidth() > 0 && (k == ScriptKind::G2D || k == ScriptKind::G2ED)) {
        spec << " linewidth " << p.lineWidth();
    }
    if(const auto dashes = gnuplotDashType(style.line_style); not dashes.empty()) {
        spec << " dashtype \"" << dashes << "\"";
    }
    return spec.str();
}

/**
 * @brief The key clause of the pad's series @p series: `title "<label>"` if the pad's legend
 * (GBasePlotter::legendEntries()) lists it, otherwise `notitle`, so that the key names exactly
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
std::string_view gnuplotKeyPosition(legendPosition position) {
    switch(position) {
    case legendPosition::TOP_LEFT:
        return "top left";
    case legendPosition::TOP_RIGHT:
        return "top right";
    case legendPosition::BOTTOM_LEFT:
        return "bottom left";
    case legendPosition::BOTTOM_RIGHT:
        return "bottom right";
    case legendPosition::CENTER_RIGHT:
        return "right center";
    case legendPosition::AUTO:
    case legendPosition::FREEST: // FREEST is resolved before (GBasePlotter::legendPlace())
        break;
    }
    return {};
}

/**
 * @brief A plotter's data rows (one point per line). Used as the body of a gnuplot `$Dn << EOD`
 * datablock, so it carries no `e`/`EOD` terminator -- the caller adds it.
 */
std::string datasetRows(const GBasePlotter &p, ScriptKind k, const std::string &indent) {
    GClassicStream rows;
    // Columns come back in storage order (see plotSpec().columns); the gnuplot row
    // layout is the same EXCEPT GGraph2ED, whose stored (x, ex, y, ey) is re-ordered
    // to the `x y xdelta ydelta` that the xyerrorbars style expects.
    // Graph plotters are always float64, so each column is read as a double vector.
    const auto cols = p.dataColumns();
    switch(k) {
    case ScriptKind::G2D: {
        const auto &x = asDoubleColumn(cols[0]);
        const auto &y = asDoubleColumn(cols[1]);
        for(std::size_t i = 0; i < x.size(); ++i) {
            rows << indent << x[i] << ' ' << y[i] << '\n';
        }
    } break;
    case ScriptKind::G2ED: {
        const auto &x = asDoubleColumn(cols[0]);
        const auto &ex = asDoubleColumn(cols[1]);
        const auto &y = asDoubleColumn(cols[2]);
        const auto &ey = asDoubleColumn(cols[3]);
        for(std::size_t i = 0; i < x.size(); ++i) {
            rows << indent << x[i] << ' ' << y[i] << ' ' << ex[i] << ' ' << ey[i] << '\n';
        }
    } break;
    case ScriptKind::G3D: {
        const auto &x = asDoubleColumn(cols[0]);
        const auto &y = asDoubleColumn(cols[1]);
        const auto &z = asDoubleColumn(cols[2]);
        for(std::size_t i = 0; i < x.size(); ++i) {
            rows << indent << x[i] << ' ' << y[i] << ' ' << z[i] << '\n';
        }
    } break;
    case ScriptKind::G4D: {
        const auto &x = asDoubleColumn(cols[0]);
        const auto &y = asDoubleColumn(cols[1]);
        const auto &z = asDoubleColumn(cols[2]);
        const auto &w = asDoubleColumn(cols[3]);
        for(std::size_t i = 0; i < x.size(); ++i) {
            rows << indent << x[i] << ' ' << y[i] << ' ' << z[i] << ' ' << w[i] << '\n';
        }
    } break;
    default: // unreachable: validateScriptPads rejected the histogram kinds up front
        break;
    }
    return rows.str();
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
 * @param plotters The designer's plotters (primary graphs; each may carry secondary plotters)
 * @param max_plots The pad-grid capacity; plotters beyond it are skipped
 */
void emitDatablocks(
    GClassicStream &result,
    const std::vector<std::shared_ptr<GBasePlotter>> &plotters,
    std::size_t max_plots
) {
    std::size_t db_idx = 0;
    std::size_t n_plots = 0;
    for(const auto &p : plotters) {
        if(n_plots++ >= max_plots) {
            break;
        }
        std::vector<const GBasePlotter *> pad;
        pad.push_back(p.get());
        for(const auto &sp : p->secondaryPlotters()) {
            pad.push_back(sp.get());
        }
        for(const auto *dp : pad) {
            result
                << "$D" << db_idx << " << EOD" << '\n'
                << datasetRows(
                       *dp,
                       classifyForScript(*dp, false, "GnuplotEmitter::emitDocument()", "gnuplot"),
                       ""
                   )
                << "EOD" << '\n';
            // A projected surface is drawn with pm3d, which needs gridded data: the scattered points
            // are interpolated onto a regular grid ONCE, into $Gn, and the gridding is switched off
            // again so that the pad's overlays keep their own points.
            if(projectionOf(*dp) != surfaceProjection::NONE) {
                const GPlotSpec spec = dp->plotSpec();
                // gnuplot's "rows" run along x, its "columns" along y.
                result << "set dgrid3d " << spec.n_bins_x.value_or(GNUPLOT_SURFACE_GRID) << ","
                       << spec.n_bins_y.value_or(GNUPLOT_SURFACE_GRID) << '\n'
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
 * @param plotters The designer's plotters (primary graphs; each may carry secondary plotters)
 * @param max_plots The pad-grid capacity; plotters beyond it are skipped
 * @param rows The number of pad rows (c_y_div)
 * @param cols The number of pad columns (c_x_div)
 * @param canvas_label The overall canvas title
 * @param show_canvas_label Whether the canvas title is shown
 * @param indent The per-line indentation string
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one pass over the pads; its datablock counter must advance as emitDatablocks()'s does
void emitMultiplot(
    GClassicStream &result,
    const std::vector<std::shared_ptr<GBasePlotter>> &plotters,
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
    std::size_t n_plots = 0;
    // A logarithmic scale stays in force from one pad of a multiplot to the next, so the emitter
    // keeps track of it and switches it off again for a pad that wants a linear axis.
    bool log_x_in_force = false;
    bool log_y_in_force = false;
    for(const auto &p : plotters) {
        if(n_plots++ >= max_plots) {
            break;
        }

        const ScriptKind k =
            classifyForScript(*p, false, "GnuplotEmitter::emitDocument()", "gnuplot");
        const bool three_d = isThreeDimensionalScript(k);

        // Per-pad axis labels and title.
        result << indent << "set xlabel \"" << backslashEscape(p->xAxisLabel()) << "\"" << '\n'
               << indent << "set ylabel \"" << backslashEscape(p->yAxisLabel()) << "\"" << '\n';
        if(three_d) {
            result << indent << "set zlabel \"" << backslashEscape(p->zAxisLabel()) << "\"" << '\n';
        }
        result << indent << "set title \"" << backslashEscape(p->padTitleOrLabel()) << "\"" << '\n';
        // The pad's legend, as the description lists it: none at all (gnuplot would show a key for
        // a single series), or in a chosen corner. The default is restored after the pad's plot
        // command.
        const auto entries = p->legendEntries();
        // AUTO on a 3-d pad is the upper left, as in the other backends.
        std::string key_position{gnuplotKeyPosition(p->legendPlace())};
        if(key_position.empty() and three_d) {
            key_position = "top left";
        }
        if(entries.empty()) {
            result << indent << "unset key" << '\n';
        }
        else if(not key_position.empty()) {
            result << indent << "set key " << key_position << '\n';
        }
        if(p->xAxisLogarithmic() != log_x_in_force) {
            log_x_in_force = p->xAxisLogarithmic();
            result << indent << (log_x_in_force ? "set" : "unset") << " logscale x" << '\n';
        }
        if(p->yAxisLogarithmic() != log_y_in_force) {
            log_y_in_force = p->yAxisLogarithmic();
            result << indent << (log_y_in_force ? "set" : "unset") << " logscale y" << '\n';
        }

        // GGraph4D maps its w-component to a colour palette.
        if(k == ScriptKind::G4D) {
            result << indent << "set palette" << '\n';
        }

        // Collect this pad's datasets (primary first, then any secondary plotters).
        std::vector<const GBasePlotter *> pad;
        pad.push_back(p.get());
        for(const auto &sp : p->secondaryPlotters()) {
            pad.push_back(sp.get());
        }

        // The (s)plot command: one `$Dn <style>` reference per dataset, comma-separated.
        // A projected surface: pm3d draws the gridded data as a coloured surface (s) and its colour
        // map on the base (b) or top (t) of the box. The z range is pinned to the data and the base
        // plane put at its minimum, so the map lies exactly at the data's minimum or maximum.
        const surfaceProjection proj = projectionOf(*p);
        // The floor of the box, where shadows are drawn: the projected surface's minimum, else the
        // lowest z of the pad's 3-d data (gnuplot's autoscaled floor lies at or below it).
        double z_floor = 0.;
        if(three_d) {
            bool first = true;
            for(const auto *dp : pad) {
                if(dp->dataColumns().size() >= 3) {
                    const double lo = columnRange(dp->dataColumns()[2]).first;
                    z_floor = first ? lo : std::min(z_floor, lo);
                    first = false;
                }
            }
        }
        if(proj != surfaceProjection::NONE) {
            auto [z_lo, z_hi] = columnRange(p->dataColumns()[2]);
            if(not(z_hi > z_lo)) {
                z_hi = z_lo + 1.;
            }
            z_floor = z_lo;
            const char *where = (proj == surfaceProjection::FLOOR) ? "b" : "t";
            result << indent << "set pm3d at " << where << (drawsSurface(*p) ? "s" : "") << '\n'
                   << indent << "set zrange [" << z_lo << ":" << z_hi << "]" << '\n'
                   << indent << "set xyplane at " << z_lo << '\n';
        }

        result << indent << (three_d ? "splot " : "plot ");
        for(std::size_t i = 0; i < pad.size(); ++i) {
            result << (i == 0 ? "" : ", ");
            if(i == 0 && proj != surfaceProjection::NONE) {
                result << "$G" << db_ref << " with pm3d " << keyClause(entries, i);
            }
            else {
                if(three_d && castsFloorShadow(*pad[i])) {
                    // The points' shadows on the floor, small and grey, drawn before the points.
                    result << "$D" << db_ref << " using 1:2:(" << z_floor
                           << ") with points pointtype 7 pointsize 0.3 linecolor rgb \"gray60\" "
                              "notitle, ";
                }
                result << "$D" << db_ref << ' '
                       << datasetSpec(
                              *pad[i],
                              classifyForScript(
                                  *pad[i],
                                  false,
                                  "GnuplotEmitter::emitDocument()",
                                  "gnuplot"
                              ),
                              keyClause(entries, i)
                          );
            }
            ++db_ref;
        }
        result << '\n' << '\n';
        if(entries.empty() or not key_position.empty()) {
            result << indent << "set key default" << '\n';
        }

        if(proj != surfaceProjection::NONE) {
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
 * GGraph4D). Any other plotter type triggers a clear gem_exception. The script
 * is terminal-agnostic (the caller / validity harness prepends `set terminal` and
 * `set output`): it lays the pads out as a `set multiplot` grid and, per pad, sets
 * the axis labels and title and emits a `plot`/`splot` with one inline dataset per
 * primary-or-secondary plotter sharing that pad.
 *
 * The key follows the pad's legend description (GBasePlotter::legendEntries()): the datasets of
 * the series it lists carry their label as title, every other dataset `notitle`, and a pad whose
 * legend is empty -- a single series, or none labelled -- has no key. Its limitation is stated
 * with the class (GPlotEmitter.hpp).
 *
 * @param gpd The designer holding the graph plotters and canvas configuration
 * @return The complete gnuplot script as a string
 */
std::string GnuplotEmitter::emitDocument(const GPlotDesigner &gpd) const {
    const std::size_t cols = gpd.c_x_div_;
    const std::size_t rows = gpd.c_y_div_;
    const std::size_t max_plots = cols * rows;

    GClassicStream result;

    // Validate ALL plotters (and their secondaries) up front, so a partial script is
    // never produced for an unsupported plotter type (the gnuplot backend supports only
    // the graph plotters); a 2-d and a 3-d graph cannot share one pad.
    validateScriptPads(gpd.plotters_cnt_, false, "GnuplotEmitter::emitDocument()", "gnuplot");
    warnPadOverflow(
        "GnuplotEmitter::emitDocument()",
        gpd.getCanvasLabel(),
        gpd.plotters_cnt_.size(),
        max_plots
    );

    // gnuplot cannot read an inline `'-'` dataset from inside a `set multiplot` block, so every dataset
    // is emitted up front as a named `$Dn` datablock (pass 1) and referenced from the plot commands in
    // the multiplot grid (pass 2). Both passes walk the plotters in the same order, so `$Dn` lines up.
    emitDatablocks(result, gpd.plotters_cnt_, max_plots);
    result << '\n';
    emitMultiplot(
        result,
        gpd.plotters_cnt_,
        max_plots,
        rows,
        cols,
        gpd.getCanvasLabel(),
        gpd.getShowCanvasLabel(),
        gpd.indent()
    );

    return result.str();
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
