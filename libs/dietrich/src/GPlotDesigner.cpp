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

#include "dietrich/GPlotDesigner.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "dietrich/plotting/detail/GPlotDetail.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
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

GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GMarker<short>)                        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GMarker<std::int32_t>)                 // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GMarker<std::uint32_t>)                // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GMarker<float>)                        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GMarker<double>)                       // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_2D<short>)         // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_2D<std::int32_t>)  // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_2D<std::uint32_t>) // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_2D<float>)         // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_2D<double>)        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_3D<short>)         // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_3D<std::int32_t>)  // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_3D<std::uint32_t>) // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_3D<float>)         // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GDecoratorContainer_3D<double>)        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GHistogram1D)                          // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GHistogram1I)                          // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GHistogram2D)                          // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GGraph2D)                              // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GGraph2ED)                             // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GGraph3D)                              // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GGraph4D)                              // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GFunctionPlotter1D)                    // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GFunctionPlotter2D)                    // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Dietrich::GPlotDesigner)                         // NOLINT

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, make_member, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
// The plotting enums' stream operators are supplied by the shared machinery
// declared in GCommonEnums.hpp, which takes their values from their name tables
// in GPlotEnums.hpp.

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The copy constructor. The members are copied through localMembers_(), the list serialize(), load_() and
 * compare_() use; the secondary plotters are deep-cloned.
 *
 * @param cp A copy of another GBasePlotter object
 */
GBasePlotter::GBasePlotter(const GBasePlotter &cp)
  : Gem::Common::
        GReflectiveInterfaceBaseT<GBasePlotter, Gem::Common::GCommonInterfaceT<GBasePlotter>>(cp) {
    Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * Assignment operator. The class is abstract, so it cannot copy-construct a temporary; it assigns the
 * base and copies the members through localMembers_(), as the copy constructor does.
 *
 * @param cp A constant reference to another GBasePlotter object to copy from
 * @return A reference to this object, to allow chaining
 */
GBasePlotter &GBasePlotter::operator=(GBasePlotter const &cp) {
    if(this != &cp) {
        GCommonInterfaceT<GBasePlotter>::operator=(cp);
        Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
    }
    return *this;
}

/******************************************************************************/
/**
 * Allows to set the drawing arguments for this plot
 *
 * @param drawing_arguments The drawing arguments for this plot
 */
void GBasePlotter::setDrawingArguments(std::string drawing_arguments) {
    drawing_arguments_ = std::move(drawing_arguments);
}

/******************************************************************************/
/**
 * Sets the label for the x-axis
 *
 * @param x_axis_label The label to be assigned to the x-axis
 * */
void GBasePlotter::setXAxisLabel(std::string x_axis_label) {
    x_axis_label_ = std::move(x_axis_label);
}

/******************************************************************************/
/**
 * Retrieve the x-axis label
 *
 * @return The label currently assigned to the x-axis
 */
std::string GBasePlotter::xAxisLabel() const {
    return x_axis_label_;
}

/******************************************************************************/
/**
 * Sets the label for the y-axis
 *
 * @param y_axis_label The label to be assigned to the y-axis
 */
void GBasePlotter::setYAxisLabel(std::string y_axis_label) {
    y_axis_label_ = std::move(y_axis_label);
}

/******************************************************************************/
/**
 * Retrieve the y-axis label
 *
 * @return The label currently assigned to the y-axis
 */
std::string GBasePlotter::yAxisLabel() const {
    return y_axis_label_;
}

/******************************************************************************/
/**
 * Chooses a logarithmic or a linear scale for the x-axis of this plot's pad
 *
 * @param logarithmic true for a logarithmic x-axis, false for a linear one
 */
void GBasePlotter::setXAxisLogarithmic(bool logarithmic) {
    x_axis_logarithmic_ = logarithmic;
}

/******************************************************************************/
/**
 * Whether the x-axis is logarithmic
 *
 * @return true if the x-axis of this plot's pad is drawn with a logarithmic scale
 */
bool GBasePlotter::xAxisLogarithmic() const {
    return x_axis_logarithmic_;
}

/******************************************************************************/
/**
 * Chooses a logarithmic or a linear scale for the y-axis of this plot's pad
 *
 * @param logarithmic true for a logarithmic y-axis, false for a linear one
 */
void GBasePlotter::setYAxisLogarithmic(bool logarithmic) {
    y_axis_logarithmic_ = logarithmic;
}

/******************************************************************************/
/**
 * Whether the y-axis is logarithmic
 *
 * @return true if the y-axis of this plot's pad is drawn with a logarithmic scale
 */
bool GBasePlotter::yAxisLogarithmic() const {
    return y_axis_logarithmic_;
}

/******************************************************************************/
/**
 * Sets the label for the z-axis
 *
 * @param z_axis_label The label to be assigned to the z-axis
 */
void GBasePlotter::setZAxisLabel(std::string z_axis_label) {
    z_axis_label_ = std::move(z_axis_label);
}

/******************************************************************************/
/**
 * Retrieve the z-axis label
 *
 * @return The label currently assigned to the z-axis
 */
std::string GBasePlotter::zAxisLabel() const {
    return z_axis_label_;
}

/******************************************************************************/
/**
 * Allows to assign a label to the entire plot
 *
 * @param p_l A label to be assigned to the entire plot
 */
void GBasePlotter::setPlotLabel(std::string p_l) {
    plot_label_ = std::move(p_l);
}

/******************************************************************************/
/**
 * Allows to retrieve the plot label
 *
 * @return The label that has been assigned to the plot
 */
std::string GBasePlotter::plotLabel() const {
    return plot_label_;
}

/******************************************************************************/
/**
 * Sets the title of the pad this (primary) plotter draws into, apart from its plot label.
 *
 * @param pad_title The title of the pad (empty: the plot label is the title, as before)
 */
void GBasePlotter::setPadTitle(std::string pad_title) {
    pad_title_ = std::move(pad_title);
}

/**
 * @return The pad title set apart from the plot label, empty if none was set
 */
std::string GBasePlotter::padTitle() const {
    return pad_title_;
}

/**
 * @return The title the pad shows: the pad title if one was set, otherwise the plot label
 */
std::string GBasePlotter::padTitleOrLabel() const {
    return pad_title_.empty() ? plot_label_ : pad_title_;
}

/**
 * Sets where the legend of this (primary) plotter's pad lies, if the pad holds several series.
 *
 * @param position A corner, or AUTO (the backend's own choice)
 */
void GBasePlotter::setLegendPosition(legendPosition position) {
    legend_position_ = position;
}

/**
 * @return Where the legend of this plotter's pad lies
 */
legendPosition GBasePlotter::getLegendPosition() const {
    return legend_position_;
}

/**
 * Where the legend of this pad lies, as the backends place it: FREEST is resolved from the data of
 * the pad's series -- those drawn with a line as curves, the others as points, each by its x and y
 * values -- into the corner that covers the fewest of them; on a 3-d pad it is AUTO.
 *
 * @return The legend position, never FREEST
 */
legendPosition GBasePlotter::legendPlace() const {
    if(legend_position_ != legendPosition::FREEST) {
        return legend_position_;
    }
    if(isThreeDimensional(this->plotSpec())) {
        return legendPosition::AUTO;
    }
    std::vector<std::vector<std::pair<double, double>>> curves;
    std::vector<std::vector<std::pair<double, double>>> points;
    const auto value = [](const GPlotColumn &c, std::size_t i) {
        return std::visit([i](const auto *v) { return static_cast<double>((*v)[i]); }, c);
    };
    const auto add = [&](const GBasePlotter &p) {
        const auto cols = p.dataColumns();
        if(cols.size() < 2) {
            return; // nothing to place (a 1-d histogram, a function)
        }
        // x and y: a graph with errors stores (x, ex, y, ey)
        const std::size_t y_col = p.plotSpec().kind == plotKind::graph_2d_err ? 2 : 1;
        const std::size_t n = std::visit([](const auto *v) { return v->size(); }, cols[0]);
        std::vector<std::pair<double, double>> series;
        series.reserve(n);
        for(std::size_t i = 0; i < n; ++i) {
            series.emplace_back(value(cols[0], i), value(cols[y_col], i));
        }
        (p.drawStyle().line ? curves : points).push_back(std::move(series));
    };
    add(*this);
    for(const auto &sp : secondary_plotter_) {
        add(*sp);
    }
    // The width the legend's box will take: a label too long for the box at the smallest text size
    // widens it (see setLegendPosition()). Estimated from the longest label, at an average width of
    // a character of 0.55 of the text's height and a pad four parts wide to three high, plus the
    // samples; a little more than ROOT measures, so that the estimate errs to the free side.
    const auto entries = legendEntries();
    std::size_t longest = 0;
    for(const auto &e : entries) {
        longest = std::max(longest, e.label.size());
    }
    const double width =
        (static_cast<double>(longest) * 0.55 * LEGENDMINTEXTSIZE * 0.75 / 0.95) + 0.08;
    return freestLegendCorner(
        curves,
        points,
        std::max<std::size_t>(1, entries.size()),
        x_axis_logarithmic_,
        y_axis_logarithmic_,
        width
    );
}

/**
 * Makes room for the legend of this pad: the frame leaves it a band of its own below or above the
 * data (see the declaration).
 *
 * @param legend_room true: leave the legend a band of its own
 */
void GBasePlotter::setLegendRoom(bool legend_room) {
    legend_room_ = legend_room;
}

/**
 * @return Whether the frame of this plotter's pad leaves the legend a band of its own
 */
bool GBasePlotter::legendRoom() const {
    return legend_room_;
}

/**
 * Sets the width of the line this plotter draws (2-d graphs); its legend sample follows it.
 *
 * @param line_width The width in the backend's units (0: the backend's default)
 */
void GBasePlotter::setLineWidth(std::uint32_t line_width) {
    line_width_ = line_width;
}

/**
 * @return The width of the line this plotter draws, 0 for the backend's default
 */
std::uint32_t GBasePlotter::lineWidth() const {
    return line_width_;
}

/**
 * Sets the style of the line this plotter draws, where it draws one through the points of a 2-d
 * graph or along a 1-d function; its legend sample follows it.
 *
 * @param line_style The style (gLineStyle::straight: a solid line, the default)
 */
void GBasePlotter::setLineStyle(gLineStyle line_style) {
    line_style_ = line_style;
}

/**
 * @return The style of the line this plotter draws
 */
gLineStyle GBasePlotter::lineStyle() const {
    return line_style_;
}

/******************************************************************************/
/**
 * Reports this plotter's choice as a GPlotSpec value. The base fills the common
 * fields (name, labels, drawing args) and a default kind; concrete plotters override
 * this to set their kind, their column names and (for histograms) the bin counts.
 * This is a pure const reporter and does not touch serialize()/load_()/compare_().
 *
 * @return A GPlotSpec describing this plotter
 */
GPlotSpec GBasePlotter::plotSpec() const {
    GPlotSpec spec; // kind defaults to graph_2d, role defaulted from it
    spec.name = plot_label_;
    spec.x_label = x_axis_label_;
    spec.y_label = y_axis_label_;
    spec.z_label = z_axis_label_;
    spec.x_log = x_axis_logarithmic_;
    spec.y_log = y_axis_logarithmic_;
    spec.drawing_args = drawing_arguments_;
    spec.pad_title = pad_title_;
    if(legend_position_ != legendPosition::AUTO) {
        spec.legend = legend_position_;
    }
    if(line_width_ > 0) {
        spec.line_width = line_width_;
    }
    if(line_style_ != gLineStyle::straight) {
        spec.line_style = line_style_;
    }
    if(legend_room_) {
        spec.legend_room = true;
    }
    return spec;
}

/******************************************************************************/
/**
 * The base reports no exportable columns; the columnar collectors override this (see
 * GDataCollectorT::dataColumns()). A plotter that stores no exportable sample columns
 * -- a function plotter -- keeps this default.
 *
 * @return An empty list of columns
 */
std::vector<GPlotColumn> GBasePlotter::dataColumns() const {
    return {};
}

/******************************************************************************/
/**
 * The base cannot accept a generic data row (a function plotter holds no sample
 * columns); the columnar collectors override this. See GDataCollectorT::appendRow().
 *
 * @param row Unused in the base; always rejected
 */
void GBasePlotter::appendRow([[maybe_unused]] std::span<const double> row) {
    throw gem_exception(
        g_error_streamer() << getPlotterName() << " does not support generic row append." << '\n'
    );
}

/******************************************************************************/
/**
 * The base has no sortable columns to order; the columnar collectors override this
 * (see GDataCollectorT::sortByFirstColumn()).
 */
void GBasePlotter::sortByFirstColumn() { /* nothing */
}

/******************************************************************************/
/**
 * Constructs an empty plotter of the kind described by a GPlotSpec (the inverse of
 * GBasePlotter::plotSpec()), applying the spec's labels, drawing arguments, (for
 * histograms) bin counts, (for functions) formula, ranges and sampling, and (for 4-d
 * graphs) markers. See the declaration in GGraphPlots.hpp for the full contract.
 *
 * @param spec The plot specification describing the plotter to build
 * @return A newly-allocated, empty plotter matching the spec
 */
// NOLINTNEXTLINE(readability-function-size) -- one switch over the plot kinds, then the settings of the spec, each a few lines
std::unique_ptr<GBasePlotter> makePlotter(const GPlotSpec &spec) {
    std::unique_ptr<GBasePlotter> p;
    switch(spec.kind) {
    case plotKind::graph_2d:
        p = std::make_unique<GGraph2D>();
        break;
    case plotKind::graph_2d_err:
        p = std::make_unique<GGraph2ED>();
        break;
    case plotKind::graph_3d:
        p = std::make_unique<GGraph3D>();
        break;
    case plotKind::graph_4d:
        p = std::make_unique<GGraph4D>();
        break;
    case plotKind::hist_1d:
        // With a fixed range use the (n_bins, min, max) ctor; otherwise the single-bin-count
        // ctor auto-determines the value range from the data.
        if(spec.range_x.has_value()) {
            p = std::make_unique<GHistogram1D>(spec.n_bins_x.value_or(10), *spec.range_x);
        }
        else {
            p = std::make_unique<GHistogram1D>(spec.n_bins_x.value_or(10));
        }
        break;
    case plotKind::hist_2d:
        // A fixed range needs BOTH per-axis ranges (there is no mixed ctor); otherwise auto-range.
        if(spec.range_x.has_value() && spec.range_y.has_value()) {
            p = std::make_unique<GHistogram2D>(
                spec.n_bins_x.value_or(10),
                spec.n_bins_y.value_or(10),
                *spec.range_x,
                *spec.range_y
            );
        }
        else {
            p = std::make_unique<GHistogram2D>(
                spec.n_bins_x.value_or(10),
                spec.n_bins_y.value_or(10)
            );
        }
        break;
    case plotKind::hist_1i:
        // GHistogram1I has no auto-range ctor, so it can only be reconstructed when the spec
        // carries an explicit value range.
        if(spec.range_x.has_value()) {
            p = std::make_unique<GHistogram1I>(spec.n_bins_x.value_or(10), *spec.range_x);
        }
        else {
            throw gem_exception(
                g_error_streamer()
                << "an integer histogram (kind \"" << Gem::Common::enumName(spec.kind)
                << "\") without a fixed value range cannot be reconstructed from a "
                << "GPlotSpec -- an integer histogram has no auto-range form." << '\n'
            );
        }
        break;
    case plotKind::function_1d:
    case plotKind::function_2d: {
        // A function needs its formula and the range it is drawn over.
        const bool two_d = spec.kind == plotKind::function_2d;
        if(spec.function.empty() or not spec.range_x.has_value() or
           (two_d and not spec.range_y.has_value())) {
            throw gem_exception(
                g_error_streamer()
                << "a function plotter (kind \"" << Gem::Common::enumName(spec.kind)
                << "\") cannot be reconstructed from a GPlotSpec without its "
                << "formula and the range it is drawn over." << '\n'
            );
        }
        if(two_d) {
            auto f =
                std::make_unique<GFunctionPlotter2D>(spec.function, *spec.range_x, *spec.range_y);
            f->setNSamplesX(spec.n_bins_x.value_or(DEFNSAMPLES));
            f->setNSamplesY(spec.n_bins_y.value_or(DEFNSAMPLES));
            p = std::move(f);
        }
        else {
            auto f = std::make_unique<GFunctionPlotter1D>(spec.function, *spec.range_x);
            f->setNSamplesX(spec.n_bins_x.value_or(DEFNSAMPLES));
            p = std::move(f);
        }
    } break;
    }

    p->setPlotLabel(spec.name);
    p->setXAxisLabel(spec.x_label);
    p->setYAxisLabel(spec.y_label);
    p->setZAxisLabel(spec.z_label);
    p->setXAxisLogarithmic(spec.x_log);
    p->setYAxisLogarithmic(spec.y_log);
    p->setDrawingArguments(spec.drawing_args);
    // A 2-d histogram's spec reports its set2DOpt() choice as its drawing arguments; it is the
    // choice again, not arguments of its own, so that an overlay keeps adding ",same".
    if(auto *h2 = dynamic_cast<GHistogram2D *>(p.get())) {
        if(const auto option = GHistogram2D::drawingOptionNamed(spec.drawing_args)) {
            h2->setDrawingArguments("");
            h2->set2DOpt(*option);
        }
    }
    p->setPadTitle(spec.pad_title);
    p->setLegendPosition(spec.legend.value_or(legendPosition::AUTO));
    p->setLineWidth(spec.line_width.value_or(0));
    p->setLineStyle(spec.line_style.value_or(gLineStyle::straight));
    p->setLegendRoom(spec.legend_room.value_or(false));

    // The plot mode (scatter vs. curve) is a GGraph2D / GGraph2ED render choice; apply it
    // when the spec carries one and the built plotter supports it.
    if(spec.plot_mode.has_value()) {
        if(auto *g2d = dynamic_cast<GGraph2D *>(p.get())) {
            g2d->setPlotMode(*spec.plot_mode);
            g2d->setDrawArrows(spec.arrows.value_or(false));
        }
        else if(auto *g2ed = dynamic_cast<GGraph2ED *>(p.get())) {
            g2ed->setPlotMode(*spec.plot_mode);
        }
        else if(auto *g3d = dynamic_cast<GGraph3D *>(p.get())) {
            // For a 3-d graph a curve is a line through the points, in the plot box's own frame.
            g3d->setDrawLines(*spec.plot_mode == graphPlotMode::CURVE);
        }
    }

    // The markers of a 4-d graph.
    if(auto *g4d = dynamic_cast<GGraph4D *>(p.get())) {
        const auto [min_size, max_size] =
            spec.marker_size.value_or(std::make_tuple(DEFMINMARKERSIZE, DEFMAXMARKERSIZE));
        g4d->setMinMarkerSize(min_size);
        g4d->setMaxMarkerSize(max_size);
        g4d->setSmallWLargeMarker(spec.small_w_large_marker.value_or(true));
        g4d->setNBest(spec.n_best.value_or(0));
    }

    // A surface projection is a 3-d-graph render choice; on any other kind it would silently mean
    // nothing, so it is refused.
    if(spec.projection.has_value() && *spec.projection != surfaceProjection::NONE) {
        if(auto *g3d = dynamic_cast<GGraph3D *>(p.get())) {
            g3d->setSurfaceProjection(*spec.projection);
        }
        else {
            throw gem_exception(
                g_error_streamer()
                << "a surface projection was requested for a plot of kind \""
                << Gem::Common::enumName(spec.kind)
                << "\" -- only a 3-d graph (graph_3d) can be drawn as a projected surface." << '\n'
            );
        }
    }

    // Map-only surfaces and floor shadows are 3-d-graph render choices too.
    if(spec.surface.has_value() || spec.floor_shadow.has_value()) {
        auto *g3d = dynamic_cast<GGraph3D *>(p.get());
        if(g3d == nullptr) {
            throw gem_exception(
                g_error_streamer()
                << R"("surface" or "floor_shadow" was given for a plot of kind ")"
                << Gem::Common::enumName(spec.kind)
                << "\" -- only a 3-d graph (graph_3d) has a surface or a floor." << '\n'
            );
        }
        g3d->setDrawSurface(spec.surface.value_or(true));
        g3d->setFloorShadow(spec.floor_shadow.value_or(false));
    }

    // For a 3-d graph the bin counts are the resolution of its interpolated surface.
    if(auto *g3d = dynamic_cast<GGraph3D *>(p.get())) {
        g3d->setSurfaceResolution(spec.n_bins_x.value_or(0), spec.n_bins_y.value_or(0));
    }
    return p;
}

/******************************************************************************/
/**
 * Allows to assign a marker to data structures in the output file
 *
 * @param ds_marker A marker that has been assigned to the output data structures
 */
void GBasePlotter::setDataStructureMarker(std::string ds_marker) {
    ds_marker_ = std::move(ds_marker);
}

/******************************************************************************/
/**
 * Allows to retrieve the data structure marker
 *
 * @return The marker that has been assigned to the output data structures
 */
std::string GBasePlotter::dsMarker() const {
    return ds_marker_;
}

/******************************************************************************/
/**
 * Allows to add secondary plots to be added to the same sub-canvas
 *
 * @param sp A shared pointer to the secondary plotter to register; must be
 * non-empty and compatible with this plotter, otherwise an exception is thrown
 */
void GBasePlotter::registerSecondaryPlotter(const std::shared_ptr<GBasePlotter> &sp) {
    // Check that the secondary plot isn't empty
    if(not sp) {
        throw gem_exception(g_error_streamer() << "Got empty secondary plot" << '\n');
    }

    // Check that the secondary plotter is compatible with us
    if(not this->isCompatible(sp)) {
        throw gem_exception(
            g_error_streamer() << "Received incompatible secondary plotter" << '\n'
                               << sp->getPlotterName() << " in plotter " << this->getPlotterName()
                               << '\n'
        );
    }

    // Add the plotter to our collection
    secondary_plotter_.push_back(sp);
}

/******************************************************************************/
/**
 * Check that a given plotter is compatible with us. By default we only
 * check that the names of both plotters match. If other plot types are
 * compatible with this plotter, you need to overload this function.
 *
 * @param other A shared pointer to the other plotter whose compatibility is checked
 * @return true if the other plotter is compatible (same plotter name by default), false otherwise
 */
bool GBasePlotter::isCompatible(std::shared_ptr<GBasePlotter> const &other) const {
    return (this->getPlotterName() == other->getPlotterName());
}

/******************************************************************************/
/**
 * Allows to retrieve the id of this object
 *
 * @return The id currently assigned to this object
 */
std::size_t GBasePlotter::id() const {
    return id_;
}

/******************************************************************************/
/**
 * Read-only access to the secondary plotters sharing this plotter's pad
 *
 * @return A const reference to the list of registered secondary plotters
 */
const std::vector<std::shared_ptr<GBasePlotter>> &GBasePlotter::secondaryPlotters() const {
    return secondary_plotter_;
}

/******************************************************************************/
/**
 * The legend of this (primary) plotter's pad, in the one form every backend draws it (ROOT,
 * matplotlib, Octave, gnuplot, and the data export for an external renderer). A legend
 * names series, so it lists the series of the pad that carry a label, the primary first and then
 * the secondary plotters in their order; a label of white space only names nothing. Each entry's
 * sample shows how its series is drawn (legendSampleOf()). A pad with a single series shows its
 * label as the pad's title and gets no legend, and so does a pad none of whose series is labelled
 * -- in 2-d and 3-d alike.
 *
 * @return The entries; empty: the pad has no legend
 */
std::vector<GLegendEntry> GBasePlotter::legendEntries() const {
    std::vector<GLegendEntry> entries;
    if(secondary_plotter_.empty()) {
        return entries;
    }
    const auto add = [&entries](GBasePlotter const &p, std::size_t series) {
        if(isLegendLabel(p.plot_label_)) {
            const GDrawStyle style = p.drawStyle();
            entries.push_back(
                {.series = series,
                 .label = p.plot_label_,
                 .sample = legendSampleOf(style),
                 .line_width = style.line_width,
                 .line_style = style.line_style}
            );
        }
    };
    add(*this, 0);
    for(const auto &[pos, sp] : secondary_plotter_ | std::views::enumerate) {
        add(*sp, static_cast<std::size_t>(pos) + 1);
    }
    return entries;
}

/******************************************************************************/
/**
 * How this plotter's series is drawn, resolved from its plot spec (drawStyleOf()).
 *
 * @return How the series is drawn
 */
GDrawStyle GBasePlotter::drawStyle() const {
    return drawStyleOf(this->plotSpec());
}

/******************************************************************************/
/**
 * Sets the id of the object
 *
 * @param id The id to be assigned to this object
 */
void GBasePlotter::setId(const std::size_t &id) {
    id_ = id;
}

// GBasePlotter::name_(), compare_() and load_() are generated by the
// Gem::Common::GReflectiveInterfaceBaseT base from class_name and localMembers_().

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The standard constructor. Note that some variables are initialized in the
 * class body.
 *
 * @param canvas_label The label of the canvas
 * @param c_x_div The number of plots in x-direction
 * @param c_y_div The number of plots in y-direction
 */
GPlotDesigner::GPlotDesigner(
    std::string canvas_label,
    const std::size_t &c_x_div,
    const std::size_t &c_y_div
)
  : c_x_div_(c_x_div)
  , c_y_div_(c_y_div)
  , canvas_label_(std::move(canvas_label)) { /* nothing */
}

/******************************************************************************/
/**
 * The copy constructor. The members are copied through localMembers_() (the plotters are deep-cloned).
 * The backend selection (emitter_) is no serialized member, but it is the user's choice: the copy shares
 * the source's emitter, which is safe because an emitter is a const strategy object with no state of its
 * own (IPlotEmitter::emitDocument() is const).
 *
 * @param cp A constant reference to another GPlotDesigner object to copy from
 */
GPlotDesigner::GPlotDesigner(const GPlotDesigner &cp)
  : Gem::Common::
        GReflectiveInterfaceT<GPlotDesigner, Gem::Common::GCommonInterfaceT<GPlotDesigner>>(cp)
  , emitter_(cp.emitter_) {
    Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * The assignment operator: copy-constructs and move-assigns the result, so it is as deep as the copy
 * constructor and states no member list of its own.
 *
 * @param cp A constant reference to another GPlotDesigner object to copy from
 * @return A reference to this object, to allow chaining
 */
GPlotDesigner &GPlotDesigner::operator=(GPlotDesigner const &cp) {
    if(this != &cp) {
        *this = GPlotDesigner(cp);
    }
    return *this;
}

/******************************************************************************/
/**
 * Writes the plot to a file, as a whole (Gem::Common::replaceFileAtomically()): a reader sees the
 * old file or the new one. A missing directory is created. A file that cannot be written (an empty
 * name, a full disk) is refused with an exception, not left unwritten in silence.
 *
 * @param file_name The name of the file to which the data can be written
 */
void GPlotDesigner::writeToFile(const std::filesystem::path &file_name) const {
    // Some backends (the DATA backend's NPZ mode) emit a BINARY document that may contain
    // embedded NUL bytes; a text-mode `<<` would truncate / mangle it. Render once, then
    // write the full byte length binary-safe so every backend round-trips intact (the text
    // backends are unaffected -- their bytes are the same in either mode).
    const std::string document = plot(file_name);
    Gem::Common::replaceFileAtomically(
        file_name,
        [&document](std::ostream &out) {
            out.write(document.data(), static_cast<std::streamsize>(document.size()));
        },
        "GPlotDesigner::writeToFile(\"" + file_name.string() + "\")"
    );
}

/******************************************************************************/
/**
 * Selects the backend the designer emits through, installing the standard emitter
 * for the requested backend. plot() then delegates to it.
 *
 * @param backend The plotting backend to use (ROOT, the default; GNUPLOT; MATPLOTLIB; OCTAVE; DATA)
 */
void GPlotDesigner::setPlotBackend(plotBackend backend) {
    emitter_ = makeEmitter(backend);
}

/******************************************************************************/
/**
 * The standard emitter of a backend.
 *
 * @param backend The plotting backend (ROOT, GNUPLOT, MATPLOTLIB, OCTAVE, or DATA as CSV)
 * @return A new emitter of that backend
 */
std::shared_ptr<IPlotEmitter> makeEmitter(plotBackend backend) {
    switch(backend) {
    case plotBackend::ROOT:
        return std::make_shared<GRootEmitter>();
    case plotBackend::GNUPLOT:
        return std::make_shared<GnuplotEmitter>();
    case plotBackend::MATPLOTLIB:
        return std::make_shared<MatplotlibEmitter>();
    case plotBackend::OCTAVE:
        return std::make_shared<OctaveEmitter>();
    case plotBackend::DATA:
        return std::make_shared<GDataEmitter>();
    }
    return std::make_shared<GRootEmitter>();
}

/******************************************************************************/
/**
 * Selects the DATA backend in the requested export format, installing a GDataEmitter.
 * A convenience for setEmitter(std::make_shared<GDataEmitter>(format)); plot() then
 * delegates to it, exporting the raw series data rather than a rendered plot.
 *
 * @param format The on-disk format to export (CSV, the default, or NPZ)
 */
void GPlotDesigner::setDataFormat(dataFormat format) {
    emitter_ = std::make_shared<GDataEmitter>(format);
}

/******************************************************************************/
/**
 * Installs a custom plot emitter, overriding the backend selected via
 * setPlotBackend(). plot() delegates to it.
 *
 * @param emitter The emitter to install (must not be empty)
 */
void GPlotDesigner::setEmitter(std::shared_ptr<IPlotEmitter> emitter) {
    if(not emitter) {
        throw gem_exception(g_error_streamer() << "Got empty emitter" << '\n');
    }
    emitter_ = std::move(emitter);
}

/******************************************************************************/
/**
 * Emits the overall plot by delegating to the selected backend emitter. The ROOT
 * backend is the default.
 *
 * @param plot_name The output file name; used to derive the png file name in the emitted print command
 * (an empty path suppresses the print command)
 * @return The complete backend document for the canvas and all registered plotters
 */
std::string GPlotDesigner::plot(const std::filesystem::path &plot_name) const {
    // Thread the plot name to the emitter (used by the ROOT print command).
    pending_plot_name_ = plot_name;

    // Lazily default to the ROOT backend.
    if(not emitter_) {
        emitter_ = std::make_shared<GRootEmitter>();
    }

    return emitter_->emitDocument(*this);
}

/******************************************************************************/
/**
 * Realizes the log and writes it to a file through the given backend.
 *
 * @param path The output file path
 * @param backend The rendering backend (defaults to ROOT)
 */
void GDataLog::writeToFile(const std::filesystem::path &path, plotBackend backend) const {
    GPlotDesigner gpd = this->toDesigner();
    gpd.setPlotBackend(backend);
    gpd.writeToFile(path);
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
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/******************************************************************************/
/**
 * Allows to add a new plotter object
 *
 * @param plotter_ptr A pointer to a plotter
 */
void GPlotDesigner::registerPlotter(const std::shared_ptr<GBasePlotter> &plotter_ptr) {
    if(plotter_ptr) {
        plotter_ptr->setId(plotters_cnt_.size());
        plotters_cnt_.push_back(plotter_ptr);
    }
    else {
        throw gem_exception(
            g_error_streamer() << "GPlotDesigner::registerPlotter(): Error!" << '\n'
                               << "Got empty plotter" << '\n'
        );
    }
}

/******************************************************************************/
/**
 * Set the dimensions of the output canvas
 *
 * @param c_x_dim The x-dimension of the output canvas
 * @param c_y_dim The y-dimension of the output canvas
 */
void GPlotDesigner::setCanvasDimensions(
    const std::uint32_t &c_x_dim,
    const std::uint32_t &c_y_dim
) {
    c_x_dim_ = c_x_dim;
    c_y_dim_ = c_y_dim;
}

/******************************************************************************/
/**
 * Set the dimensions of the output canvas
 *
 * @param c_dim A tuple holding the x-dimension (get<0>) and y-dimension (get<1>) of the output canvas
 */
void GPlotDesigner::setCanvasDimensions(const std::tuple<std::uint32_t, std::uint32_t> &c_dim) {
    this->setCanvasDimensions(std::get<0>(c_dim), std::get<1>(c_dim));
}

/******************************************************************************/
/**
 * Allows to retrieve the canvas dimensions
 *
 * @return A tuple holding the canvas width and height (in pixels)
 */
std::tuple<std::uint32_t, std::uint32_t> GPlotDesigner::getCanvasDimensions() const {
    return std::tuple<std::uint32_t, std::uint32_t>{c_x_dim_, c_y_dim_};
}

/******************************************************************************/
/**
 * Allows to set the canvas label
 *
 * @param canvas_label The label to be assigned to the output canvas
 */
void GPlotDesigner::setCanvasLabel(const std::string &canvas_label) {
    canvas_label_ = canvas_label;
}

/******************************************************************************/
/**
 * Allows to retrieve the canvas label
 *
 * @return The label currently assigned to the output canvas
 */
std::string GPlotDesigner::getCanvasLabel() const {
    return canvas_label_;
}

/******************************************************************************/
/**
 * Allows to add a "Print" command to the end of the script so that picture files are created
 *
 * @param add_print_command If true, a print command writing a png file is appended to the emitted script
 */
void GPlotDesigner::setAddPrintCommand(bool add_print_command) {
    add_print_command_ = add_print_command;
}

/******************************************************************************/
/**
 * Allows to retrieve the current value of the add_print_command_ variable
 *
 * @return true if a print command is appended to the emitted script, false otherwise
 */
bool GPlotDesigner::getAddPrintCommand() const {
    return add_print_command_;
}

/******************************************************************************/
/**
 * Whether the canvas label is shown as the title of the whole figure (by default it is).
 *
 * @param show_canvas_label Whether to show the canvas label
 */
void GPlotDesigner::setShowCanvasLabel(bool show_canvas_label) {
    show_canvas_label_ = show_canvas_label;
}

/******************************************************************************/
/**
 * @return Whether the figure shows the canvas label as its title
 */
bool GPlotDesigner::getShowCanvasLabel() const {
    return show_canvas_label_;
}

/******************************************************************************/
/**
 * Allows to set the number of spaces used for indention
 *
 * @param n_indention_spaces The number of space characters used for one level of indentation
 */
void GPlotDesigner::setNIndentionSpaces(const std::size_t &n_indention_spaces) {
    n_indention_spaces_ = n_indention_spaces;
}

/******************************************************************************/
/**
 * Allows to retrieve the number spaces used for indention
 *
 * @return The number of space characters used for one level of indentation
 */
std::size_t GPlotDesigner::getNIndentionSpaces() const {
    return n_indention_spaces_;
}

/******************************************************************************/
/**
 * Returns the current number of indention spaces as a string
 *
 * @return A string consisting of the configured number of space characters
 */
std::string GPlotDesigner::indent() const {
    // Braces here would pick the initializer_list<char> constructor, not (count, character).
    return std::string(n_indention_spaces_, ' '); // NOLINT(modernize-return-braced-init-list)
}

/******************************************************************************/
/**
 * Resets the plotters
 */
void GPlotDesigner::resetPlotters() {
    plotters_cnt_.clear();
}

// name_(), compare_(), clone_() and load_() for GPlotDesigner are generated by
// Gem::Common::GReflectiveInterfaceT from class_name and localMembers_().

} /* namespace Gem::Dietrich */
