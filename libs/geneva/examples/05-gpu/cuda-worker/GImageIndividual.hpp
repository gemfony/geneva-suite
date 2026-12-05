/**
 * @file GImageIndividual.hpp
 */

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

// Includes check for correct Boost version(s)
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <algorithm> // for std::sort
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility> // For std::pair
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GGlobalOptionsT.hpp"
#include "common/GSettings.hpp"
#include "common/GSingletonT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"

// Example-local headers
#include "GImageScalar.hpp"

namespace Gem::Geneva {

constexpr std::size_t GII_DEF_NTRIANGLES = static_cast<std::size_t>(300);
constexpr double GII_DEF_STARTSIZE = -1.; // < 0: random in [min_size, max_size[
constexpr double GII_DEF_MINSIZE = 0.;
constexpr double GII_DEF_MAXSIZE = 0.3;
constexpr double GII_DEF_MINOPAQUENESS = 0.3;
constexpr double GII_DEF_MAXOPAQUENESS = 0.6;

constexpr std::size_t GII_DEF_COLORDEPTH = 8;
constexpr std::size_t GII_DEF_NCOLORS = Gem::Common::PowSmallPosInt<2, GII_DEF_COLORDEPTH>();
constexpr std::size_t GII_DEF_MAXCOLOR = GII_DEF_NCOLORS - 1;
constexpr double GII_DEF_BGRED = 0.9;
constexpr double GII_DEF_BGGREEN = 0.9;
constexpr double GII_DEF_BGBLUE = 0.9;
constexpr bool GII_DEF_ALPHASORT = true;
constexpr bool GII_DEF_CHBGCOLOR = false;
constexpr bool GII_DEF_MUTATE_ALPHA_CHANNEL = false;

constexpr int GII_DEF_IMAGE_WIDTH = 1024;
constexpr int GII_DEF_IMAGE_HEIGHT = 768;

using SCREENSIZE_t = std::tuple<std::size_t, std::size_t>;

// Circle-based triangle model. A host-side inspection/representation (off the fitness/GPU path;
// populated by getTriangleData()). Its members have the genome's scalar (gimage_fp_t), so
// getTriangleData() does not narrow the genome values.
struct CircleTriangle {
    gimage_fp_t r, g, b, a;             // Colors & transparency (0..1)
    gimage_fp_t cx, cy;                 // Middle-coordinates of the circle
    gimage_fp_t radius;                 // Radius
    gimage_fp_t angle1, angle2, angle3; // Angles normalized (0..1)
};

// Add a comparison-operator for our tests
bool operator==(const CircleTriangle &, const CircleTriangle &);
// Output operator
std::ostream &operator<<(std::ostream &, const CircleTriangle &);

/******************************************************************************/
/**
     * This individual searches for a matching set of triangles
     * that most closely resembles a given picture. It was developed
     * for evaluation using CUDA on a GPU.
     */
class GImageIndividual final : public Genome::GGenomeT<GImageIndividual> {
    ///////////////////////////////////////////////////////////////////////
    // The archive still default-constructs the concrete type on load; GReflectiveInterfaceAccess lets the mixin reach
    // the private localMembers_() below (from which serialize/load_/compare_/clone_/name_ are generated).
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class'es local data members
     * @return A tuple of named member references driving the generated serialize()/load_()/compare_()
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("width_", self.width_),
            Gem::Common::make_member("height_", self.height_),
            Gem::Common::make_member("n_triangles_", self.n_triangles_),
            Gem::Common::make_member("alpha_sort_", self.alpha_sort_),
            Gem::Common::make_member("change_bg_color_", self.change_bg_color_),
            Gem::Common::make_member("mutate_alpha_channel_", self.mutate_alpha_channel_)
        );
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() and compare token. */
    static constexpr std::string_view class_name = "GImageIndividual";

    /******************************************************************************/
    /** @brief The default constructor. All real work is done in the init()-Function */
    GImageIndividual() = default;

    //---------------------------------------------------------------------------
    // GIndividualFactoryT<GImageIndividual> hooks. The individual supplies the static hooks the generic
    // factory needs: Config::settings() (the configurable values), buildGenome
    // (the labelled triangle + background genome structure) and applyConfig (the per-object members +
    // the random init). How the labelled groups change is the adapting algorithm's: the adaption file
    // GImageAdaption.json gives the "loc" and the "main" groups their numbers.

    /** @brief The configurable values parsed from the config file. */
    struct Config {
        std::size_t n_triangles = GII_DEF_NTRIANGLES;
        double bg_red = GII_DEF_BGRED;
        double bg_green = GII_DEF_BGGREEN;
        double bg_blue = GII_DEF_BGBLUE;
        double start_size = GII_DEF_STARTSIZE;
        double min_size = GII_DEF_MINSIZE;
        double max_size = GII_DEF_MAXSIZE;
        double min_opaqueness = GII_DEF_MINOPAQUENESS;
        double max_opaqueness = GII_DEF_MAXOPAQUENESS;
        bool alpha_sort = GII_DEF_ALPHASORT;
        bool change_bg_color = GII_DEF_CHBGCOLOR;
        bool mutate_alpha_channel = GII_DEF_MUTATE_ALPHA_CHANNEL;

        /** @brief Checks the parsed values against the ranges settings() documents (after every read) */
        void check() const;

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        // NOLINTNEXTLINE(readability-function-size) -- a table, one entry per key
        static auto settings() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting(
                    "min_size",
                    &Config::min_size,
                    "The smallest radius of a triangle's circumcircle,\n"
                    "as a fraction of the shorter canvas side\n"
                    "(a triangle spans at most twice its radius)\n"
                    "The allowed value range is [0,max_size["
                ),
                setting(
                    "max_size",
                    &Config::max_size,
                    "The largest radius of a triangle's circumcircle,\n"
                    "as a fraction of the shorter canvas side\n"
                    "(a triangle spans at most twice its radius)\n"
                    "The allowed value range is ]min_size,1]"
                ),
                setting(
                    "start_size",
                    &Config::start_size,
                    "The radius of its circumcircle every triangle starts with,\n"
                    "as a fraction of the shorter canvas side\n"
                    "The allowed value range is [min_size,max_size[\n"
                    "A value < 0 (the default) draws each radius at random in [min_size,max_size["
                ),
                setting(
                    "min_opaqueness",
                    &Config::min_opaqueness,
                    "The minimum allowed opaqueness of triangles\n"
                    "The allowed value range is [0,maxOpaqueness["
                ),
                setting(
                    "max_opaqueness",
                    &Config::max_opaqueness,
                    "The maximum allowed opaqueness of triangles\n"
                    "The allowed value range is ]minOpaqueness,1]"
                ),
                setting(
                    "bg_red",
                    &Config::bg_red,
                    "The initial background color (red channel)\n"
                    "Negative values mean random initialization\n"
                    "Otherwise the allowed value range is [0.,1.]"
                ),
                setting(
                    "bg_green",
                    &Config::bg_green,
                    "The initial background color (green channel)\n"
                    "Negative values mean random initialization\n"
                    "Otherwise the allowed value range is [0.,1.]"
                ),
                setting(
                    "bg_blue",
                    &Config::bg_blue,
                    "The initial background color (blue channel)\n"
                    "Negative values mean random initialization\n"
                    "Otherwise the allowed value range is [0.,1.]"
                ),
                setting(
                    "n_triangles",
                    &Config::n_triangles,
                    "The number of triangles that will constitute "
                    "each candidate image\n"
                    "Allowed value range [1,500]"
                ),
                setting(
                    "alpha_sort",
                    &Config::alpha_sort,
                    "Whether triangles should be sorted according "
                    "to their alpha channel"
                ),
                setting(
                    "mutate_alpha_channel",
                    &Config::mutate_alpha_channel,
                    "Whether the alpha channel shall be mutated"
                ),
                setting(
                    "change_bg_color",
                    &Config::change_bg_color,
                    "Whether the background color shall be mutated"
                )
            );
        }
    };

    /**
     * @brief Builds the flat genome's labelled structure (per triangle: cx,cy,radius,3 angles,r,g,b,a,
     * then 3 background colours), after checking the Config (Config::check())
     */
    static Genome::GGenomeData buildGenome(const Config &c);
    /** @brief Per-object post-config hook: sets the local members and random-inits the active parameters */
    static void applyConfig(GImageIndividual &ind, const Config &c);

    /** @brief Retrieves the number of triangles */
    std::size_t getNTriangles() const;
    /** @brief Retrieves an array with the triangle data, using the circular triangle definition */
    std::vector<CircleTriangle> getTriangleData() const;
    /** @brief Checks whether background colors shall be changed */
    bool getChangeBGColor() const;
    /** @brief Checks whether the alpha channel of triangles shall be mutated */
    bool getMutateAlphaChannel() const;

    /*******************************************************************************************/
    /**
         * Retrieves the background colors
         *
         * @return The background color used for the candidate image
         */
    template <typename fp_type = float>
    std::tuple<fp_type, fp_type, fp_type> getBackGroundColor() const {
        static_assert(
            std::is_same_v<fp_type, float> || std::is_same_v<fp_type, double>,
            "GImageIndividual::getBackGroundColor(): Error! Template argument must be either float "
            "or double"
        );

        // Background colors are the last three values of the flat genome (10 per triangle + 3 bg).
        const std::size_t offset = 10 * n_triangles_;

        auto const par_vec = this->parameterValues<gimage_fp_t>();

        const fp_type r =
            std::clamp(static_cast<fp_type>(par_vec.at(offset + 0)), fp_type(0), fp_type(1));
        const fp_type g =
            std::clamp(static_cast<fp_type>(par_vec.at(offset + 1)), fp_type(0), fp_type(1));
        const fp_type b =
            std::clamp(static_cast<fp_type>(par_vec.at(offset + 2)), fp_type(0), fp_type(1));
        return {r, g, b};
    }

protected:
    /**
     * @brief The evaluation hook: the CPU render+score of the genome's triangles against the process-wide
     * target image (Gem::Geneva::MonaLisa::scoreAgainstTarget) -- the SAME render+score the GPU kernel uses,
     * so it doubles as the device cross-check reference. Reads only the genome and the shared target store.
     * @return The raw fitness (deviation from the target image) as a one-element vector
     */
    std::vector<double> evaluate() override;

private:
    /******************************************************************************/
    // Local parameters
    int width_{GII_DEF_IMAGE_WIDTH}, height_{GII_DEF_IMAGE_HEIGHT}; ///< Image dimensions
    std::size_t n_triangles_{GII_DEF_NTRIANGLES};                   ///< The number of triangles
    bool alpha_sort_{GII_DEF_ALPHASORT};
    ///< Indicates whether triangles should be sorted according to their alpha channel
    bool change_bg_color_{GII_DEF_CHBGCOLOR}; ///< Whether the background color should be mutated
    /// Indicates whether the alpha-channel of triangle colors shall be mutated
    bool mutate_alpha_channel_{GII_DEF_MUTATE_ALPHA_CHANNEL};

protected:
};

/******************************************************************************/
//////////////////////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
     * A factory for GImageIndividual objects: an alias for the generic, config-driven
     * GIndividualFactoryT, for which GImageIndividual supplies Config::settings() and the static
     * buildGenome / applyConfig hooks. Call sites use ctor(path) and get_as<>().
     */
using GImageIndividualFactory = Gem::Geneva::Genome::GIndividualFactoryT<GImageIndividual>;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
} /* namespace Gem::Geneva */

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
