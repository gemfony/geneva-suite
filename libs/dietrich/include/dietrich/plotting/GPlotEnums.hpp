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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <array>
#include <cstddef>
#include <string_view>
#include <utility>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonEnums.hpp"

namespace Gem::Dietrich {

// Re-export the shared numeric enum stream operators (see GCommonEnums.hpp) into Gem::Dietrich,
// so that argument-dependent lookup finds them for the plotting enums below (a using-DIRECTIVE is
// invisible to ADL; these using-declarations are not).
using Gem::Common::operator<<;
using Gem::Common::operator>>;

// The enums below use common's enum base type. It is imported by name; the public headers do not
// re-export all of Gem::Common with a using-directive (that would hand every common name to all
// users of dietrich, where a name such as to_string can shadow their own).
using Gem::Common::ENUMBASETYPE;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An enum for some basic colors (to be extended over time)
 */
enum class Color : ENUMBASETYPE {
    WHITE = 0,
    BLACK = 1,
    RED = 2,
    GREEN = 3,
    BLUE = 4,
    GREY = 14 // note the id of this color, compared to preceding values
};

/** @brief The names of the colors */
constexpr auto gem_enum_names(Color) {
    return std::to_array<std::pair<Color, std::string_view>>(
        {{Color::WHITE, "WHITE"},
         {Color::BLACK, "BLACK"},
         {Color::RED, "RED"},
         {Color::GREEN, "GREEN"},
         {Color::BLUE, "BLUE"},
         {Color::GREY, "GREY"}}
    );
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An enum for basic marker types (to be extended over time)
 */
enum class Marker : ENUMBASETYPE {
    NONE = 0,
    OPEN_CIRCLE = 4,
    CLOSED_CIRCLE = 20,
    CLOSED_TRIANGLE = 22,
    OPEN_TRIANGLE = 26,
    CLOSED_STAR = 29,
    OPEN_STAR = 30
};

/** @brief The names of the markers */
constexpr auto gem_enum_names(Marker) {
    return std::to_array<std::pair<Marker, std::string_view>>(
        {{Marker::NONE, "NONE"},
         {Marker::OPEN_CIRCLE, "OPEN_CIRCLE"},
         {Marker::CLOSED_CIRCLE, "CLOSED_CIRCLE"},
         {Marker::CLOSED_TRIANGLE, "CLOSED_TRIANGLE"},
         {Marker::OPEN_TRIANGLE, "OPEN_TRIANGLE"},
         {Marker::CLOSED_STAR, "CLOSED_STAR"},
         {Marker::OPEN_STAR, "OPEN_STAR"}}
    );
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The style of the line a series is drawn with (GPlotSpec::line_style). The values are ROOT's
 * line styles (TAttLine::SetLineStyle()); the other backends draw the nearest pattern they have.
 */
enum class LineStyle : ENUMBASETYPE {
    STRAIGHT = 1,
    SHORT_DASHED = 2,
    DOTTED = 3,
    SHORT_DASH_DOT = 4,
    // Each style has a value of its own: two names on one value would collapse onto one line
    // style in a `>>`/`<<` round trip.
    LONG_DASH_DOT = 5,
    LONG_DASH_DOT_DOT = 6,
    LONG_DASHED = 7
};

/** @brief The names of the values, as a plot spec's JSON and the data export carry them */
constexpr auto gem_enum_names(LineStyle) {
    return std::to_array<std::pair<LineStyle, std::string_view>>(
        {{LineStyle::STRAIGHT, "STRAIGHT"},
         {LineStyle::SHORT_DASHED, "SHORT_DASHED"},
         {LineStyle::DOTTED, "DOTTED"},
         {LineStyle::SHORT_DASH_DOT, "SHORT_DASH_DOT"},
         {LineStyle::LONG_DASH_DOT, "LONG_DASH_DOT"},
         {LineStyle::LONG_DASH_DOT_DOT, "LONG_DASH_DOT_DOT"},
         {LineStyle::LONG_DASHED, "LONG_DASHED"}}
    );
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Determines whether a scatter plot or a curve should be recorded
 */
enum class GraphPlotMode : ENUMBASETYPE {
    SCATTER = 0,
    CURVE = 1
};

/** @brief The names of the values, as a plot spec's JSON and the data export carry them */
constexpr auto gem_enum_names(GraphPlotMode) {
    return std::to_array<std::pair<GraphPlotMode, std::string_view>>(
        {{GraphPlotMode::SCATTER, "SCATTER"}, {GraphPlotMode::CURVE, "CURVE"}}
    );
}

/******************************************************************************/
/**
 * Where a 3-d graph drawn as a surface shows its colour map in addition to the surface itself:
 * nowhere (the plain surface), on the floor of the plot box (at the lowest z of the data), or on
 * its ceiling (at the highest). A projected map is the surface seen from above, so markers drawn at
 * that height -- an overlay whose z is the data's minimum or maximum -- land on the map.
 */
enum class SurfaceProjection : ENUMBASETYPE {
    NONE = 0,
    FLOOR = 1,
    CEILING = 2
};

/** @brief The names of the values, as a plot spec's JSON and the data export carry them */
constexpr auto gem_enum_names(SurfaceProjection) {
    return std::to_array<std::pair<SurfaceProjection, std::string_view>>(
        {{SurfaceProjection::NONE, "NONE"},
         {SurfaceProjection::FLOOR, "FLOOR"},
         {SurfaceProjection::CEILING, "CEILING"}}
    );
}

/******************************************************************************/
/**
 * Where the legend of a pad with several series lies.
 *
 * - AUTO leaves it to the backend on a 2-d pad: ROOT places it by itself and sizes its text to
 *   the box, without a guarantee to avoid data; gnuplot and matplotlib choose a corner; Octave
 *   takes its default. On a 3-d pad AUTO puts it at the upper left, where the default views leave
 *   room (in ROOT the band above the box, see legendBox3D()).
 * - FREEST chooses the corner the 2-d pad's data leave most free (freestLegendCorner()); on a 3-d
 *   pad it is AUTO.
 * - A corner, or the middle of the right side, puts it there; in ROOT with the same text size in
 *   every pad unless a label is too long for the box. With GPlotSpec::legend_room the frame
 *   leaves a corner legend a band of its own.
 */
enum class LegendPosition : ENUMBASETYPE {
    AUTO = 0,
    TOP_LEFT = 1,
    TOP_RIGHT = 2,
    BOTTOM_LEFT = 3,
    BOTTOM_RIGHT = 4,
    CENTER_RIGHT = 5, ///< at the right, halfway up
    FREEST = 6        ///< the corner the pad's data leave most free (2-d; see freestLegendCorner())
};

/** @brief The names of the values, as a plot spec's JSON and the data export carry them */
constexpr auto gem_enum_names(LegendPosition) {
    return std::to_array<std::pair<LegendPosition, std::string_view>>(
        {{LegendPosition::AUTO, "AUTO"},
         {LegendPosition::TOP_LEFT, "TOP_LEFT"},
         {LegendPosition::TOP_RIGHT, "TOP_RIGHT"},
         {LegendPosition::BOTTOM_LEFT, "BOTTOM_LEFT"},
         {LegendPosition::BOTTOM_RIGHT, "BOTTOM_RIGHT"},
         {LegendPosition::CENTER_RIGHT, "CENTER_RIGHT"},
         {LegendPosition::FREEST, "FREEST"}}
    );
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An enum for 2D-drawing options
 */
enum class DrawOption2D : ENUMBASETYPE {
    EMPTY = 0,
    SURF1 = 1,
    SURF2Z = 2,
    SURF3 = 3,
    SURF4 = 4,
    CONTZ = 5,
    CONT1 = 6,
    CONT2 = 7,
    CONT3 = 8,
    TEXT = 9,
    SCAT = 10,
    BOX = 11,
    ARR = 12,
    COLZ = 13,
    LEGO = 14,
    LEGO1 = 15,
    SURF1POL = 16,
    SURF1CYL = 17
};

/** @brief The names of the 2-d drawing options: ROOT's draw options ("" for EMPTY) */
constexpr auto gem_enum_names(DrawOption2D) {
    return std::to_array<std::pair<DrawOption2D, std::string_view>>(
        {{DrawOption2D::EMPTY, ""},
         {DrawOption2D::SURF1, "SURF1"},
         {DrawOption2D::SURF2Z, "SURF2Z"},
         {DrawOption2D::SURF3, "SURF3"},
         {DrawOption2D::SURF4, "SURF4"},
         {DrawOption2D::CONTZ, "CONTZ"},
         {DrawOption2D::CONT1, "CONT1"},
         {DrawOption2D::CONT2, "CONT2"},
         {DrawOption2D::CONT3, "CONT3"},
         {DrawOption2D::TEXT, "TEXT"},
         {DrawOption2D::SCAT, "SCAT"},
         {DrawOption2D::BOX, "BOX"},
         {DrawOption2D::ARR, "ARR"},
         {DrawOption2D::COLZ, "COLZ"},
         {DrawOption2D::LEGO, "LEGO"},
         {DrawOption2D::LEGO1, "LEGO1"},
         {DrawOption2D::SURF1POL, "SURF1POL"},
         {DrawOption2D::SURF1CYL, "SURF1CYL"}}
    );
}

/******************************************************************************/
/**
 * What a data log is written as (GDataLog::plot(), GDataLog::writeToFile()): ROOT (the default)
 * writes a ROOT macro and draws every plot kind; GNUPLOT a gnuplot script of the graphs;
 * MATPLOTLIB a Python/matplotlib script and OCTAVE an Octave/MATLAB (.m) script, both of the graphs
 * and the histograms; CSV and NPZ export the series data (as CSV text or as a numpy .npz archive)
 * rather than a rendered plot.
 */
enum class PlotBackend {
    ROOT,       ///< A ROOT macro (the default; every plot kind)
    GNUPLOT,    ///< A gnuplot script (the graphs)
    MATPLOTLIB, ///< A Python/matplotlib script (the graphs and the histograms)
    OCTAVE,     ///< An Octave / MATLAB script (.m; the graphs and the histograms)
    CSV,        ///< The series data (NOT a rendered plot) as CSV text, its manifest first
    NPZ         ///< The series data (NOT a rendered plot) as a numpy .npz archive
};

/** @brief The names of the backends */
constexpr auto gem_enum_names(PlotBackend) {
    return std::to_array<std::pair<PlotBackend, std::string_view>>(
        {{PlotBackend::ROOT, "ROOT"},
         {PlotBackend::GNUPLOT, "GNUPLOT"},
         {PlotBackend::MATPLOTLIB, "MATPLOTLIB"},
         {PlotBackend::OCTAVE, "OCTAVE"},
         {PlotBackend::CSV, "CSV"},
         {PlotBackend::NPZ, "NPZ"}}
    );
}

/**
 * @brief The extension of the files a backend writes
 * @param backend The backend
 * @return ".C", ".gp", ".py", ".m", ".csv" or ".npz"
 */
[[nodiscard]] constexpr std::string_view fileExtension(PlotBackend backend) {
    switch(backend) {
    case PlotBackend::ROOT:
        return ".C";
    case PlotBackend::GNUPLOT:
        return ".gp";
    case PlotBackend::MATPLOTLIB:
        return ".py";
    case PlotBackend::OCTAVE:
        return ".m";
    case PlotBackend::CSV:
        return ".csv";
    case PlotBackend::NPZ:
        break;
    }
    return ".npz";
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

//Some default values

inline constexpr std::size_t DEFAULT_N_SAMPLES = 100;

inline constexpr GraphPlotMode DEFAULT_PLOT_MODE = GraphPlotMode::CURVE;

inline constexpr double DEFAULT_MIN_MARKER_SIZE = 0.001;
inline constexpr double DEFAULT_MAX_MARKER_SIZE = 1.;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

} /* namespace Gem::Dietrich */
