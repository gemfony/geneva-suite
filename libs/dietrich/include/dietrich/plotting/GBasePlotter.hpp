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
#include <span>
#include <variant>
#include <vector>

#include "common/GReflectiveInterfaceT.hpp"
#include "dietrich/plotting/GDecorators.hpp"
#include "dietrich/plotting/GPlotSpec.hpp"

namespace Gem::Dietrich {

/******************************************************************************/
/**
 * A read-only, type-tagged view of one exportable plotter column: either a float64
 * (double) or an int32 value vector. The plot backends consume a plotter's data
 * through a list of these (see GBasePlotter::dataColumns()), so an integer-valued
 * plotter (the GHistogram1I integer histogram) exports its samples with their TRUE
 * int32 dtype -- a numpy .npz then carries a real int32 array, not a widened float64.
 * The pointer aliases the plotter's column and is valid for its lifetime.
 */
using GPlotColumn = std::variant<const std::vector<double> *, const std::vector<std::int32_t> *>;

/******************************************************************************/
/**
 * An abstract base class that defines functions for plots. Concrete plotters
 * derive from this class. They can be added to a master canvas, which takes care
 * to plot them into sub-pads.
 */
class GBasePlotter
  : public Gem::Common::
        GReflectiveInterfaceBaseT<GBasePlotter, Gem::Common::GCommonInterfaceT<GBasePlotter>> {
    ///////////////////////////////////////////////////////////////////////
    // GReflectiveInterfaceAccess lets the GReflectiveInterfaceBaseT base reach this class's
    // private localMembers_(); this (abstract) root is never reconstructed on load.
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class'es local data members
     * @return A tuple of named member references driving the GReflectiveInterfaceBaseT-generated serialize()/load_()/compare_()
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("drawing_arguments_", self.drawing_arguments_),
            Gem::Common::make_member("x_axis_label_", self.x_axis_label_),
            Gem::Common::make_member("y_axis_label_", self.y_axis_label_),
            Gem::Common::make_member("z_axis_label_", self.z_axis_label_),
            Gem::Common::make_member("x_axis_logarithmic_", self.x_axis_logarithmic_),
            Gem::Common::make_member("y_axis_logarithmic_", self.y_axis_logarithmic_),
            Gem::Common::make_member("plot_label_", self.plot_label_),
            Gem::Common::make_member("ds_marker_", self.ds_marker_),
            Gem::Common::make_member("pad_title_", self.pad_title_),
            Gem::Common::make_member("legend_position_", self.legend_position_),
            Gem::Common::make_member("legend_room_", self.legend_room_),
            Gem::Common::make_member("line_width_", self.line_width_),
            Gem::Common::make_member("line_style_", self.line_style_),
            Gem::Common::make_cloneable_container_member(
                "secondary_plotter_",
                self.secondary_plotter_
            ),
            Gem::Common::make_member("id_", self.id_)
        );
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GBasePlotter";

    /**
     * @brief Copy constructor
     */
    GBasePlotter(GBasePlotter const &cp);
    /**
     * @brief Assignment operator
     */
    GBasePlotter &operator=(GBasePlotter const &cp);

    /*********************************************************************/
    // Defaulted constructors, destructor and assignment operators

    /** @brief The default constructor */
    GBasePlotter() = default;
    /** @brief The move constructor */
    GBasePlotter(GBasePlotter &&) = default;
    /** @brief The (defaulted) destructor */
    ~GBasePlotter() override = default;

    /** @brief The move-assignment operator @return A reference to this object */
    GBasePlotter &operator=(GBasePlotter &&) = default;

    /*********************************************************************/

    /**
     * @brief Allows to set the drawing arguments for this plot
     */
    void setDrawingArguments(std::string drawing_arguments);

    /**
     * @brief Sets the label for the x-axis
     */
    void setXAxisLabel(std::string x_axis_label);
    /**
     * @brief Retrieve the x-axis label
     */
    [[nodiscard]] std::string xAxisLabel() const;
    /**
     * @brief Sets the label for the y-axis
     */
    void setYAxisLabel(std::string y_axis_label);
    /**
     * @brief Retrieve the y-axis label
     */
    [[nodiscard]] std::string yAxisLabel() const;
    /**
     * @brief Sets the label for the z-axis
     */
    void setZAxisLabel(std::string z_axis_label);
    /**
     * @brief Retrieve the z-axis label
     */
    [[nodiscard]] std::string zAxisLabel() const;

    /**
     * @brief Chooses a logarithmic or a linear scale for the x-axis of this plot's pad. Every
     * backend honours it (matplotlib for two-dimensional plots only). The values plotted on a
     * logarithmic axis must be positive.
     */
    void setXAxisLogarithmic(bool logarithmic);
    /**
     * @brief Whether the x-axis is logarithmic
     */
    [[nodiscard]] bool xAxisLogarithmic() const;
    /**
     * @brief Chooses a logarithmic or a linear scale for the y-axis of this plot's pad (see
     * setXAxisLogarithmic())
     */
    void setYAxisLogarithmic(bool logarithmic);
    /**
     * @brief Whether the y-axis is logarithmic
     */
    [[nodiscard]] bool yAxisLogarithmic() const;

    /**
     * @brief Allows to assign a label to the entire plot. In a pad with several series the label
     * names this series in the legend. In ROOT a label longer than the legend's box at the smallest
     * text size widens the box up to the pad's frame; beyond that it is shortened at its end and
     * marked with "..." (see setLegendPosition()).
     */
    void setPlotLabel(std::string p_l);
    /**
     * @brief Allows to retrieve the plot label
     */
    [[nodiscard]] std::string plotLabel() const;

    /**
     * @brief Sets the title of the pad this (primary) plotter draws into, apart from its plot
     * label. Without one the plot label is the pad's title, as before; with one the plot label
     * names the series only (in the legend of a pad with several series).
     */
    void setPadTitle(std::string pad_title);
    /**
     * @brief The title set apart from the plot label
     */
    [[nodiscard]] std::string padTitle() const;
    /**
     * @brief The title the pad shows: the pad title if one was set, otherwise the plot label
     */
    [[nodiscard]] std::string padTitleOrLabel() const;
    /**
     * @brief Sets where the legend of this (primary) plotter's pad lies, if the pad has one
     * (legendEntries()). In ROOT a corner gets the box of legendBox() and a fixed text size
     * (LEGENDTEXTSIZE); labels too long for the box are drawn smaller, down to LEGENDMINTEXTSIZE,
     * and where the widest still does not fit, the box grows away from its side of the pad, at
     * most to the pad's frame (on a 3-d pad: left of the palette); a label longer still is
     * shortened at its end and marked with "...". AUTO is ROOT's own placement on a 2-d pad
     * (TPad::PlaceBox(), which looks for room among the drawn objects but does not guarantee to
     * avoid data: a dense marker plot can lie under it), and the band at the top left on a 3-d
     * pad (legendBox3D()). FREEST puts a 2-d pad's legend in the corner that covers the fewest of
     * its data points and line samples (freestLegendCorner()), in every backend -- the freest, not
     * necessarily a free one, measured for the box before it grows for a long label; on a 3-d
     * pad it is AUTO. The band of a 3-d pad reaches down to 0.70 of the pad for five entries,
     * six or seven share it at LEGENDCROWDEDTEXTSIZE, and with more the last of LEGEND3DMAXROWS
     * rows says how many series are not shown. The other backends name the corner (AUTO on a 2-d
     * pad: their own placement; matplotlib's avoids data), and on a 3-d pad AUTO is the upper left.
     */
    void setLegendPosition(legendPosition position);
    /**
     * @brief Where the legend of this plotter's pad lies
     */
    [[nodiscard]] legendPosition getLegendPosition() const;
    /**
     * @brief Where the legend of this (primary) plotter's pad lies, as the backends place it: the
     * position that was set, with FREEST resolved from the pad's data (freestLegendCorner()); on a
     * 3-d pad FREEST is AUTO.
     */
    [[nodiscard]] legendPosition legendPlace() const;
    /**
     * @brief Makes room for the legend of this (primary) plotter's 2-d pad: the frame is extended
     * below the data (a legend at the lower left or right) or above them (at the top left or
     * right) by the height of the legend's box, so that the legend lies over no data by
     * construction, whatever the data are -- for a figure whose data leave no corner free. It
     * takes effect where the legend lies in a corner (set, or chosen by FREEST; not AUTO or the
     * middle of the right side), in ROOT; the other backends place the legend in the corner
     * without the room.
     */
    void setLegendRoom(bool legend_room);
    /**
     * @brief Whether the frame of this plotter's pad leaves the legend a band of its own
     */
    [[nodiscard]] bool legendRoom() const;
    /**
     * @brief Sets the width of the line this plotter draws (2-d graphs); its legend sample
     * follows it
     */
    void setLineWidth(std::uint32_t line_width);
    /**
     * @brief The width of the line this plotter draws
     */
    [[nodiscard]] std::uint32_t lineWidth() const;
    /**
     * @brief Sets the style of the line this plotter draws: solid (the default), dashed, dotted
     * or dash-dotted. It takes effect where a line is drawn through the points of a 2-d graph
     * (with or without errors) or along a 1-d function; its legend sample follows it. ROOT's PNG
     * output starts the pattern anew at every segment of the line, so a line of segments only a
     * pixel or two long looks solid there; such a line is best drawn through fewer points.
     */
    void setLineStyle(gLineStyle line_style);
    /**
     * @brief The style of the line this plotter draws
     */
    [[nodiscard]] gLineStyle lineStyle() const;
    /**
     * @brief Allows to assign a marker to data structures
     */
    void setDataStructureMarker(std::string ds_marker);
    /**
     * @brief Allows to retrieve the data structure marker
     */
    [[nodiscard]] std::string dsMarker() const;

    /**
     * @brief Allows to add secondary plots to be added to the same sub-canvas
     */
    void registerSecondaryPlotter(const std::shared_ptr<GBasePlotter> &sp);

    /**
     * @brief Read-only access to the secondary plotters sharing this plotter's pad
     */
    [[nodiscard]] const std::vector<std::shared_ptr<GBasePlotter>> &secondaryPlotters() const;

    /**
     * @brief The legend of this (primary) plotter's pad, as every backend draws it (gnuplot with
     * the limitation its writer states): which series it
     * names, in which order, with which text and which sample. A legend names series: a pad that
     * holds several series lists those that carry a label (a plot label with more than white
     * space), the primary first, then the secondary plotters in their order; each entry's sample
     * shows how its series is drawn (legendSampleOf()). A pad with a single series, or with none
     * labelled, gets no legend at all, whatever its dimension.
     */
    [[nodiscard]] std::vector<GLegendEntry> legendEntries() const;

    /**
     * @brief How this plotter's series is drawn, as every backend draws it and as its legend
     * sample shows it. The default resolves it from plotSpec() (drawStyleOf()); a plotter of its
     * own that draws otherwise overrides it.
     */
    [[nodiscard]] virtual GDrawStyle drawStyle() const;

    /**
     * @brief Allows to retrieve the id of this object
     */
    [[nodiscard]] std::size_t id() const;
    /**
     * @brief Sets the id of the object
     */
    void setId(const std::size_t &id);

    /**
     * @brief Retrieves a unique name for this plotter
     * @return The plotter type's unique name (implemented in derived classes)
     */
    [[nodiscard]] virtual std::string getPlotterName() const = 0;

    /**
     * @brief Reports this plotter's choice (kind, role, labels, columns, bins) as a
     * first-class GPlotSpec value.
     *
     * This is a pure const reporter derived from the plotter's existing state; it
     * adds no stored member and does not affect serialize()/load_()/compare_(). The
     * base fills the common fields (name, labels, drawing args) and a default kind;
     * each concrete plotter overrides it to set its kind, its column names and (for
     * histograms) the bin counts.
     */
    [[nodiscard]] virtual GPlotSpec plotSpec() const;

    /**
     * @brief Reports this plotter's stored columnar data as a (storage-order) list of
     * read-only double columns, decoupled from the concrete plotter type.
     *
     * Together with plotSpec() this lets the render / data backends consume a plotter
     * generically -- they switch on plotSpec().kind and read the columns through this
     * accessor, instead of dynamic_cast'ing back to each concrete plotter. The returned
     * columns alias this plotter's data and stay valid for its lifetime; the order
     * matches plotSpec().columns. Each column is type-tagged (float64 or int32), so an
     * integer plotter exports its samples with their true dtype. The base returns an
     * empty list (a plotter that holds no exportable sample columns -- a function
     * plotter -- exports nothing this way).
     */
    [[nodiscard]] virtual std::vector<GPlotColumn> dataColumns() const;

    /**
     * @brief Appends one data row (one value per axis, in storage/column order) to this
     * plotter, generically -- the inverse of dataColumns() for feeding data without
     * knowing the concrete plotter type. This is the data path used by GDataLog to fill
     * a plotter built from a GPlotSpec.
     *
     * The base throws (a plotter that holds no double sample columns -- a function
     * plotter -- cannot accept rows this way); the columnar collectors override it. The
     * row size must equal the plotter's column count.
     */
    virtual void appendRow(std::span<const double> row);

    /**
     * @brief Sorts this plotter's data rows by their first column, generically -- the
     * data path used by GDataLog to reproduce a monitor's GGraph2D::sortX() without
     * knowing the concrete plotter type. The base is a no-op (a plotter with no sortable
     * columns -- a function plotter -- has nothing to sort); the columnar collectors
     * override it.
     */
    virtual void sortByFirstColumn();

    /***************************************************************************/

    /**
     * @brief Changes this plotter for the standard tests (common/testing/GStandardTests.hpp).
     * Mutates this base class'es serialized members (the labels, drawing arguments, data-structure
     * marker and id); derived plotters call it and then mutate their own state. It is never
     * invoked on the rendered objects, so it does not affect emitted output.
     * @return Whether the plotter was changed (always true)
     */
    bool modifyForTest() {
        drawing_arguments_ += "_m";
        x_axis_label_ += "_m";
        y_axis_label_ += "_m";
        z_axis_label_ += "_m";
        plot_label_ += "_m";
        ds_marker_ += "_m";
        pad_title_ += "_m";
        legend_room_ = not legend_room_;
        line_width_ += 1;
        line_style_ =
            line_style_ == gLineStyle::straight ? gLineStyle::dotted : gLineStyle::straight;
        ++id_;
        return true;
    }

protected:
    // load_(), compare_() and name_() are generated by the Gem::Common::GReflectiveInterfaceBaseT
    // base from class_name and localMembers_(); clone_() stays pure (this is an abstract root).

    /***************************************************************************/

    /**
     * @brief Check that a given plotter is compatible with us
     */
    [[nodiscard]] virtual bool isCompatible(std::shared_ptr<GBasePlotter> const &other) const;

    /***************************************************************************/

    std::string drawing_arguments_ = std::string(""); ///< Holds the drawing arguments for this plot

    std::string x_axis_label_ = std::string("x"); ///< A label for the x-axis
    std::string y_axis_label_ = std::string("y"); ///< A label for the y-axis
    std::string z_axis_label_ = std::string("z"); ///< A label for the z-axis (if available)

    bool x_axis_logarithmic_ = false; ///< Whether the x-axis has a logarithmic scale
    bool y_axis_logarithmic_ = false; ///< Whether the y-axis has a logarithmic scale

    std::string plot_label_ = std::string(""); ///< A label to be assigned to the entire plot
    std::string ds_marker_ = std::string(
        ""
    ); ///< A marker to make the origin of data structures clear in the output file
    std::string pad_title_; ///< The title of the pad, apart from the plot label (empty: the label)
    legendPosition legend_position_ = legendPosition::AUTO; ///< Where the pad's legend lies
    bool legend_room_ = false;     ///< Whether the pad's frame leaves the legend a band of its own
    std::uint32_t line_width_ = 0; ///< The width of the drawn line (0: the backend's default)
    gLineStyle line_style_ = gLineStyle::straight; ///< The style of the drawn line

private:
    /***************************************************************************/
    /** @brief A list of plotters that should emit their data into the same canvas */
    std::vector<std::shared_ptr<GBasePlotter>> secondary_plotter_;

    std::size_t id_ = 0; ///< The id of this object
};

} /* namespace Gem::Dietrich */
