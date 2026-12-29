/**
 * @file GImageIndividual.cpp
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

#include "GImageIndividual.hpp"
#include "GMonaLisaProblem.hpp"

#include <initializer_list>
#include <string>
#include <utility>

#include "common/GChecks.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GImageIndividual) // NOLINT
namespace Gem::Geneva {
/******************************************************************************/
//////////////////////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
// Add a comparison-operator for our tests
bool operator==(const CircleTriangle &lhs, const CircleTriangle &rhs) {
    return (
        (lhs.r == rhs.r) && (lhs.g == rhs.g) && (lhs.b == rhs.b) && (lhs.a == rhs.a) &&
        (lhs.cx == rhs.cx) && (lhs.cy == rhs.cy) && (lhs.radius == rhs.radius) &&
        (lhs.angle1 == rhs.angle1) && (lhs.angle2 == rhs.angle2) && (lhs.angle3 == rhs.angle3)
    );
}

// Output operator for the CircleStruct
std::ostream &operator<<(std::ostream &os, const CircleTriangle &ct) {
    os << "CircleTriangle(" << '\n';
    os << "r=" << static_cast<int>(ct.r) << ", " << '\n';
    os << "g=" << static_cast<int>(ct.g) << ", " << '\n';
    os << "b=" << static_cast<int>(ct.b) << ", " << '\n';
    os << "a=" << static_cast<int>(ct.a) << ", " << '\n';
    os << "cx=" << ct.cx << ", " << '\n';
    os << "cy=" << ct.cy << ", " << '\n';
    os << "radius=" << ct.radius << ", " << '\n';
    os << "angle1=" << ct.angle1 << ", " << '\n';
    os << "angle2=" << ct.angle2 << ", " << '\n';
    os << "angle3=" << ct.angle3 << '\n';
    os << ")" << '\n' << '\n';
    return os;
}

/******************************************************************************/
//////////////////////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Checks the values as the factory parsed them from the configuration file, before buildGenome() uses
 * them; the allowed ranges are those the comments of Config::keys() state.
 *
 * @throw GException naming the first value out of range
 */
void GImageIndividual::Config::check() const {
    using namespace Gem::Common;
    auto const range = [](double value,
                          double lower,
                          double upper,
                          bool lower_open,
                          bool upper_open,
                          std::string const &name) {
        checkValueRange(value, lower, upper, lower_open, upper_open, FP_NO_WARNING, name);
    };

    // [1,500]: the GPU kernel caches the triangles in the 48 KB of shared memory a block gets
    // (GMonaLisaGPUMarshaller::sharedMemoryPerBlock()); 500 triangles fit with every fitness measure
    // in the kernel, and fewer triangles leave room for more blocks on a multiprocessor.
    checkValueRange<std::size_t>(n_triangles, 1, 500, false, false, FP_NO_WARNING, "n_triangles");
    range(min_radius, 0., 1., FP_LOWER_CLOSED, FP_UPPER_OPEN, "min_radius");
    range(max_radius, min_radius, 1., FP_LOWER_OPEN, FP_UPPER_CLOSED, "max_radius");
    if(start_radius >= 0.) { // a value < 0 draws each radius at random in [min_radius,max_radius[
        range(start_radius, min_radius, max_radius, FP_LOWER_CLOSED, FP_UPPER_OPEN, "start_radius");
    }
    range(min_opaqueness, 0., 1., FP_LOWER_CLOSED, FP_UPPER_OPEN, "min_opaqueness");
    range(max_opaqueness, min_opaqueness, 1., FP_LOWER_OPEN, FP_UPPER_CLOSED, "max_opaqueness");
    for(auto const &[value, name] :
        {std::pair<double, char const *>{bg_red, "bg_red"},
         {bg_green, "bg_green"},
         {bg_blue, "bg_blue"}}) {
        if(value >= 0.) { // a value < 0 means a random background colour
            range(value, 0., 1., FP_LOWER_CLOSED, FP_UPPER_CLOSED, name);
        }
    }
}

/******************************************************************************/
/**
	 * Builds the flat genome's STRUCTURE for one candidate image. The container "triangles" holds 10
	 * contiguous values per triangle -- cx, cy, radius, angle1..3, r, g, b, a -- and the container
	 * "background" after it the 3 background colours, all
	 * constrained gimage_fp_t in their own Gauss group; the centre (cx, cy) groups carry the "loc" label
	 * and everything else "main", so the adaption file (GImageAdaption.json) can configure the matching
	 * Gauss adaptor by label.
	 * The configured values are checked first (Config::check()).
	 */
Genome::GGenomeData GImageIndividual::buildGenome(const Config &c) {
    c.check();

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Build the flat genome via GGenomeBuilder. The parameter order is a positional contract --
    // per triangle: cx, cy, radius, angle1..3, r, g, b, a (10 values) in the container "triangles",
    // then the 3 background colours in the container "background" -- so getTriangleData() /
    // getBackGroundColor() and the CPU rasteriser read it positionally; the evaluation marshaller
    // packs the two containers and the kernel finds them by the marshaller's container table.
    // Every value is a constrained gimage_fp_t with its own Gauss group; the location params
    // (cx, cy) use the "loc" adaptor config, everything else the main one.
    const std::size_t n_triangles = c.n_triangles;

    Genome::GGenomeBuilder bld;

    auto triangles = bld.addContainer("triangles");
    auto background = bld.addContainer("background");
    // Adds one constrained float parameter (the example's scalar, gimage_fp_t) to a container
    auto add_param = [](auto &container, float init, float lo, float hi) {
        return container.template add<float>(Genome::Bounds{.lower = lo, .upper = hi}).init(init);
    };
    // The Gauss adaptors are set in the adaption file GImageAdaption.json (OA-owned), not in the genome layout.
    // Tag each group with its adaptor class -- "main" (size / angles / colours / alpha / background) or
    // "loc" (centre x/y) -- so the adaption file can configure the matching adaptor of each by label.
    auto main_gauss = [](Genome::GParameterHandleT<gimage_fp_t> &h) { h.label("main"); };

    // Adds one parameter in [0, 1], starting at 0, tagged with the adaptor class @p label
    auto const add_unit = [&](const char *label) {
        auto h = add_param(
            triangles,
            static_cast<gimage_fp_t>(0),
            static_cast<gimage_fp_t>(0),
            static_cast<gimage_fp_t>(1)
        );
        h.label(label);
    };

    for(std::size_t t_cnt = 0; t_cnt < n_triangles; t_cnt++) {
        // middle-x and -y: the location adaptor.
        add_unit("loc");
        add_unit("loc");

        // radius: drawn by applyConfig(), which then applies start_radius; the main adaptor.
        auto rad = add_param(
            triangles,
            static_cast<gimage_fp_t>(c.min_radius),
            static_cast<gimage_fp_t>(c.min_radius),
            static_cast<gimage_fp_t>(c.max_radius)
        );
        main_gauss(rad);

        // three angles, then three colours: the main adaptor.
        for(int i = 0; i < 6; ++i) {
            add_unit("main");
        }

        // alpha channel: frozen at maxOpaqueness unless alpha mutation is enabled.
        auto ca = add_param(
            triangles,
            static_cast<gimage_fp_t>(c.max_opaqueness),
            static_cast<gimage_fp_t>(c.min_opaqueness),
            static_cast<gimage_fp_t>(c.max_opaqueness)
        );
        main_gauss(ca);
        if(not c.mutate_alpha_channel) {
            ca.fixed();
        }
    }

    //---------------------------------------------------------------------------
    // Add the three background colours (the last three values of the genome). A negative bg* means
    // random init; otherwise it seeds the value. When background colours are not adapted, the groups
    // are fixed and keep their seed across the whole population (randomInit skips them).
    auto const add_bg = [&](double bg_val) {
        const auto init = static_cast<gimage_fp_t>(bg_val >= 0. ? bg_val : 0.);
        auto h =
            add_param(background, init, static_cast<gimage_fp_t>(0), static_cast<gimage_fp_t>(1));
        main_gauss(h);
        if(not c.change_bg_color) {
            h.fixed();
        }
    };
    add_bg(c.bg_red);
    add_bg(c.bg_green);
    add_bg(c.bg_blue);

    std::cout << (c.change_bg_color ? "Background colors will be adapted"
                                    : "Background colors will not be adapted")
              << '\n';

    return bld.build();
}

/******************************************************************************/
/**
	 * Per-object post-config hook. The factory installs the shared, structure-only genome (above) on the
	 * produced individual; this then sets the individual's local members and randomly initialises the
	 * ACTIVE parameters within their bounds (inactive frozen-alpha / frozen-background groups keep their
	 * seeds). A start_radius >= 0 then sets every radius to it. How the values change is the adapting
	 * algorithm's (the adaption file GImageAdaption.json), not the individual's.
	 */
void GImageIndividual::applyConfig(GImageIndividual &ind, const Config &c) {
    ind.n_triangles_ = c.n_triangles;
    ind.alpha_sort_ = c.alpha_sort;
    ind.mutate_alpha_channel_ = c.mutate_alpha_channel;
    ind.change_bg_color_ = c.change_bg_color;

    ind.randomInit(ActivityMode::ADAPTED);

    // Among the active values a triangle has 9, or 10 when its alpha is mutated (buildGenome()); the
    // radius is the third of them.
    if(c.start_radius >= 0.) {
        const std::size_t stride = c.mutate_alpha_channel ? 10 : 9;
        auto values = ind.parameterValues<gimage_fp_t>(ActivityMode::ADAPTED);
        for(std::size_t t_cnt = 0; t_cnt < c.n_triangles; t_cnt++) {
            values.at(t_cnt * stride + 2) = static_cast<gimage_fp_t>(c.start_radius);
        }
        ind.setParameterValues<gimage_fp_t>(values, ActivityMode::ADAPTED);
    }
}

/*******************************************************************************************/
/**
	 * Retrieves the number of triangles
	 */
std::size_t GImageIndividual::nTriangles() const {
    return n_triangles_;
}

/*******************************************************************************************/
/**
	 * Checks whether background colors shall be changed
	 *
	 * @return A boolean indicating whether background colors shall be changed
	 */
bool GImageIndividual::changeBGColor() const {
    return change_bg_color_;
}

/*******************************************************************************************/
/**
	 * Checks whether the alpha channel of triangles shall be mutated
	 *
	 * @return A boolean indicating whether the alpha-channel of triangles shall be mutated
	 */
bool GImageIndividual::mutateAlphaChannel() const {
    return mutate_alpha_channel_;
}

/*******************************************************************************************/
/**
	 * Retrieve an array with the triangles' data, using the circular triangle definition.
	 * Note that this array might be sorted in ascending order of opacity and might thus not be
	 * identical to the order in which triangles are sorted in this individual.
	 *
	 * @return An array with the triangle data
	 */
std::vector<CircleTriangle> GImageIndividual::getTriangleData() const {
    // The flat genome stores 10 contiguous values per triangle in the canonical render order, so each
    // triangle's fields are read positionally from the parameter values (10*n_triangles + 3 bg).
    auto const par_vec = this->parameterValues<gimage_fp_t>();

    // 10 values per triangle and the background color
    Gem::Common::checkThat(
        par_vec.size() == 10 * n_triangles_ + 3,
        "Invalid number of parameters ",
        par_vec.size(),
        " / ",
        10 * n_triangles_ + 3
    );

    std::size_t offset = 0;
    std::vector<CircleTriangle> circle_cnt(n_triangles_);
    for(std::size_t i = 0; i < n_triangles_; i++) {
        offset = i * 10;

        circle_cnt[i].cx = par_vec[offset + 0];
        circle_cnt[i].cy = par_vec[offset + 1];
        circle_cnt[i].radius = par_vec[offset + 2];

        circle_cnt[i].angle1 = par_vec[offset + 3];
        circle_cnt[i].angle2 = par_vec[offset + 4];
        circle_cnt[i].angle3 = par_vec[offset + 5];

        circle_cnt[i].r = par_vec[offset + 6];
        circle_cnt[i].g = par_vec[offset + 7];
        circle_cnt[i].b = par_vec[offset + 8];
        circle_cnt[i].a = par_vec[offset + 9];
    }

    if(alpha_sort_) {
        // Sort circle_cnt so that items with higher opacity are in the front position
        // As a result, they will be drawn first
        std::ranges::sort(circle_cnt, std::ranges::greater{}, &CircleTriangle::a);
    }

    return circle_cnt;
}

/******************************************************************************/
/**
 * The evaluation hook (a single criterion -> a one-element result vector).
 *
 * The host fitness is computed on the CPU via the SAME render+score the GPU kernel uses
 * (Gem::Geneva::MonaLisa::score, shared in GMonaLisaProblem.hpp). This makes the individual evaluable purely
 * on the CPU -- to cross-check the GPU result and compare speed -- while the batch consumer path uses the device
 * kernel. Requires the target image to have been loaded (Gem::Geneva::MonaLisa::loadTarget) beforehand. The
 * genome's scalar is gimage_fp_t (float).
 *
 * @return The raw fitness (deviation from the target image) as a one-element vector
 */
std::vector<double> GImageIndividual::evaluate() const {
    auto const par_vec = this->parameterValues<gimage_fp_t>();
    return {
        Gem::Geneva::MonaLisa::scoreAgainstTarget(par_vec.data(), static_cast<int>(par_vec.size()))
    };
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Registers the config-file options, binding them to the passed Config. The ranges the comments
 * name are checked on the parsed values, by Config::check() (called from buildGenome()).
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent config-registration sweep (the Mona-Lisa problem's option list); splitting would scatter the option list across helper functions

/******************************************************************************/
} // namespace Gem::Geneva

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
