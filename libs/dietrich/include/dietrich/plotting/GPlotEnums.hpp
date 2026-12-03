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
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GContainerT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GTypeTraitsT.hpp"

namespace Gem::Dietrich {

// Re-export the shared numeric enum stream operators (see numeric_enum_values_v in
// GCommonEnums.hpp) into Gem::Dietrich, so that argument-dependent lookup finds
// them for the plotting enums below (a using-DIRECTIVE is invisible to ADL;
// these using-declarations are not).
using Gem::Common::operator<<;
using Gem::Common::operator>>;

// dietrich builds on a small, explicit set of common's names that participate in its
// own API surface (enum base type, comparison tokens, member reflection). They are imported per-name here -- the public headers deliberately do NOT
// re-export all of Gem::Common with a using-directive (that would hand every common name to
// all users of dietrich, where a name such as to_string can shadow their own).
using Gem::Common::compare_t;
using Gem::Common::ENUMBASETYPE;
using Gem::Common::expectation;
using Gem::Common::g_convert_and_compare;
using Gem::Common::g_load_members;
using Gem::Common::GCommonInterfaceT;
using Gem::Common::getMinMax;
using Gem::Common::GPtrContainerT;
using Gem::Common::GToken;
using Gem::Common::make_member;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The number of dimensions of a plot; it selects the decorators of a 2-d or a 3-d plot (GDecorator)
 */
// NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
enum class dimensions : ENUMBASETYPE {
    Dim1 = 1,
    Dim2 = 2,
    Dim3 = 3,
    Dim4 = 4
};
// NOLINTEND(readability-identifier-naming)

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An enum for some basic colors (to be extended over time)
 */
// NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
enum class gColor : ENUMBASETYPE {
    white = 0,
    black = 1,
    red = 2,
    green = 3,
    blue = 4,
    grey = 14 // note the id of this color, compared to preceding values
};
// NOLINTEND(readability-identifier-naming)

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An enum for basic marker types (to be extended over time)
 */
// NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
enum class gMarker : ENUMBASETYPE {
    none = 0,
    openCircle = 4,
    closedCircle = 20,
    closedTriangle = 22,
    openTriangle = 26,
    closedStar = 29,
    openStar = 30
};
// NOLINTEND(readability-identifier-naming)

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The style of the line a plotter draws (GBasePlotter::setLineStyle()). The values are ROOT's
 * line styles (TAttLine::SetLineStyle()); the other backends draw the nearest pattern they have.
 */
// NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
enum class gLineStyle : ENUMBASETYPE {
    straight = 1,
    shortdashed = 2,
    dotted = 3,
    shortdashdot = 4,
    // Each style has a value of its own: two names on one value would collapse onto one line
    // style in a `>>`/`<<` round trip.
    longdashdot = 5,
    longdashdotdot = 6,
    longdashed = 7
};
// NOLINTEND(readability-identifier-naming)

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Determines whether a scatter plot or a curve should be recorded
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class graphPlotMode : ENUMBASETYPE {
    SCATTER = 0,
    CURVE = 1
};

/******************************************************************************/
/**
 * Where a 3-d graph drawn as a surface shows its colour map in addition to the surface itself:
 * nowhere (the plain surface), on the floor of the plot box (at the lowest z of the data), or on
 * its ceiling (at the highest). A projected map is the surface seen from above, so markers drawn at
 * that height -- an overlay whose z is the data's minimum or maximum -- land on the map.
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class surfaceProjection : ENUMBASETYPE {
    NONE = 0,
    FLOOR = 1,
    CEILING = 2
};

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
 *   every pad unless a label is too long for the box (see GBasePlotter::setLegendPosition()). With
 *   GBasePlotter::setLegendRoom() the frame leaves a corner legend a band of its own.
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class legendPosition : ENUMBASETYPE {
    AUTO = 0,
    TOP_LEFT = 1,
    TOP_RIGHT = 2,
    BOTTOM_LEFT = 3,
    BOTTOM_RIGHT = 4,
    CENTER_RIGHT = 5, ///< at the right, halfway up
    FREEST = 6        ///< the corner the pad's data leave most free (2-d; see freestLegendCorner())
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An enum for 2D-drawing options
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class tddropt : ENUMBASETYPE {
    TDEMPTY = 0,
    SURFONE = 1,
    SURFTWOZ = 2,
    SURFTHREE = 3,
    SURFFOUR = 4,
    CONTZ = 5,
    CONTONE = 6,
    CONTTWO = 7,
    CONTTHREE = 8,
    TEXT = 9,
    SCAT = 10,
    BOX = 11,
    ARR = 12,
    COLZ = 13,
    LEGO = 14,
    LEGOONE = 15,
    SURFONEPOL = 16,
    SURFONECYL = 17
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

//Some default values

constexpr std::uint32_t DEFCXDIM = 1024;
constexpr std::uint32_t DEFCYDIM = 768;

constexpr std::size_t DEFNINDENTIONSPACES = 3;

constexpr std::size_t DEFNSAMPLES = 100;

/** @brief The default number of bins of a histogram */
constexpr std::size_t DEFAULTNBINSGPD = 100;

const graphPlotMode DEFPLOTMODE = graphPlotMode::CURVE;

constexpr double DEFMINMARKERSIZE = 0.001;
constexpr double DEFMAXMARKERSIZE = 1.;

// Forward declaration in order to allow a friend statement in GBasePlotter
class GPlotDesigner;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

} /* namespace Gem::Dietrich */

/******************************************************************************/
// All plotting enums stream as their underlying numeric value through the shared
// machinery in GCommonEnums.hpp (the marker specializations live in the trait's
// own namespace; the operators themselves are re-exported into Gem::Dietrich
// above).
namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::dimensions> =
    numeric_enum_range<Gem::Dietrich::dimensions::Dim1, Gem::Dietrich::dimensions::Dim4>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::gColor> = std::array{
    Gem::Dietrich::gColor::white,
    Gem::Dietrich::gColor::black,
    Gem::Dietrich::gColor::red,
    Gem::Dietrich::gColor::green,
    Gem::Dietrich::gColor::blue,
    Gem::Dietrich::gColor::grey
};
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::gMarker> = std::array{
    Gem::Dietrich::gMarker::none,
    Gem::Dietrich::gMarker::openCircle,
    Gem::Dietrich::gMarker::closedCircle,
    Gem::Dietrich::gMarker::closedTriangle,
    Gem::Dietrich::gMarker::openTriangle,
    Gem::Dietrich::gMarker::closedStar,
    Gem::Dietrich::gMarker::openStar
};
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::gLineStyle> = numeric_enum_range<
    Gem::Dietrich::gLineStyle::straight,
    Gem::Dietrich::gLineStyle::longdashed>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::graphPlotMode> = numeric_enum_range<
    Gem::Dietrich::graphPlotMode::SCATTER,
    Gem::Dietrich::graphPlotMode::CURVE>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::surfaceProjection> = numeric_enum_range<
    Gem::Dietrich::surfaceProjection::NONE,
    Gem::Dietrich::surfaceProjection::CEILING>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::tddropt> =
    numeric_enum_range<Gem::Dietrich::tddropt::TDEMPTY, Gem::Dietrich::tddropt::SURFONECYL>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Dietrich::legendPosition> = numeric_enum_range<
    Gem::Dietrich::legendPosition::AUTO,
    Gem::Dietrich::legendPosition::FREEST>();

// The names of the values, as a plot spec's JSON and the data export carry them (see enum_names_v
// in GCommonEnums.hpp)
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::graphPlotMode> =
    std::to_array<std::pair<Gem::Dietrich::graphPlotMode, std::string_view>>(
        {{Gem::Dietrich::graphPlotMode::SCATTER, "scatter"},
         {Gem::Dietrich::graphPlotMode::CURVE, "curve"}}
    );
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::gLineStyle> =
    std::to_array<std::pair<Gem::Dietrich::gLineStyle, std::string_view>>(
        {{Gem::Dietrich::gLineStyle::straight, "straight"},
         {Gem::Dietrich::gLineStyle::shortdashed, "shortdashed"},
         {Gem::Dietrich::gLineStyle::dotted, "dotted"},
         {Gem::Dietrich::gLineStyle::shortdashdot, "shortdashdot"},
         {Gem::Dietrich::gLineStyle::longdashdot, "longdashdot"},
         {Gem::Dietrich::gLineStyle::longdashdotdot, "longdashdotdot"},
         {Gem::Dietrich::gLineStyle::longdashed, "longdashed"}}
    );
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::surfaceProjection> =
    std::to_array<std::pair<Gem::Dietrich::surfaceProjection, std::string_view>>(
        {{Gem::Dietrich::surfaceProjection::NONE, "none"},
         {Gem::Dietrich::surfaceProjection::FLOOR, "floor"},
         {Gem::Dietrich::surfaceProjection::CEILING, "ceiling"}}
    );
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::legendPosition> =
    std::to_array<std::pair<Gem::Dietrich::legendPosition, std::string_view>>(
        {{Gem::Dietrich::legendPosition::AUTO, "auto"},
         {Gem::Dietrich::legendPosition::TOP_LEFT, "top_left"},
         {Gem::Dietrich::legendPosition::TOP_RIGHT, "top_right"},
         {Gem::Dietrich::legendPosition::BOTTOM_LEFT, "bottom_left"},
         {Gem::Dietrich::legendPosition::BOTTOM_RIGHT, "bottom_right"},
         {Gem::Dietrich::legendPosition::CENTER_RIGHT, "center_right"},
         {Gem::Dietrich::legendPosition::FREEST, "freest"}}
    );
/** @brief The names of the 2-d drawing options: ROOT's draw options ("" for TDEMPTY) */
template <>
inline constexpr auto enum_names_v<Gem::Dietrich::tddropt> =
    std::to_array<std::pair<Gem::Dietrich::tddropt, std::string_view>>(
        {{Gem::Dietrich::tddropt::TDEMPTY, ""},
         {Gem::Dietrich::tddropt::SURFONE, "SURF1"},
         {Gem::Dietrich::tddropt::SURFTWOZ, "SURF2Z"},
         {Gem::Dietrich::tddropt::SURFTHREE, "SURF3"},
         {Gem::Dietrich::tddropt::SURFFOUR, "SURF4"},
         {Gem::Dietrich::tddropt::CONTZ, "CONTZ"},
         {Gem::Dietrich::tddropt::CONTONE, "CONT1"},
         {Gem::Dietrich::tddropt::CONTTWO, "CONT2"},
         {Gem::Dietrich::tddropt::CONTTHREE, "CONT3"},
         {Gem::Dietrich::tddropt::TEXT, "TEXT"},
         {Gem::Dietrich::tddropt::SCAT, "SCAT"},
         {Gem::Dietrich::tddropt::BOX, "BOX"},
         {Gem::Dietrich::tddropt::ARR, "ARR"},
         {Gem::Dietrich::tddropt::COLZ, "COLZ"},
         {Gem::Dietrich::tddropt::LEGO, "LEGO"},
         {Gem::Dietrich::tddropt::LEGOONE, "LEGO1"},
         {Gem::Dietrich::tddropt::SURFONEPOL, "SURF1POL"},
         {Gem::Dietrich::tddropt::SURFONECYL, "SURF1CYL"}}
    );
} /* namespace Gem::Common */
