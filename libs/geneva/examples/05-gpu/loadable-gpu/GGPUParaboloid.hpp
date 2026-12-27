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

// Standard headers
#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <ranges>
#include <string_view>
#include <tuple>
#include <vector>

// Boost headers

// Geneva headers
#include "common/GArchiveNamed.hpp"
#include "common/GSettings.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "weft/GArchivePolymorphic.hpp"

/******************************************************************************/
/**
 * @brief An n-dimensional paraboloid problem, written from scratch, shipped as a RUNTIME-LOADABLE
 * module that ALSO carries its own evaluation marshaller (see GGPUParaboloidMarshaller.hpp /
 * GGPUParaboloidModule.cpp).
 *
 * This is an ordinary Geneva flat individual -- identical in spirit to example
 * loadable-individual's loadable paraboloid; nothing about it is GPU- or module-specific. Its @c
 * evaluate() (the CPU reference) is @f$ f(x)=\sum_i x_i^2 @f$, minimised at the origin -- the SAME
 * math the companion device kernel (kernels/paraboloid.cu) runs, so a CPU run (@c --consumer @c
 * threads) and a GPU run (@c --consumer @c batch) agree. The GPU path never calls @c evaluate(): the
 * marshaller packs the batch and the device kernel evaluates it.
 *
 * It follows the config-driven flat-individual pattern GIndividualFactoryT<Derived> drives (a @c Config of
 * tunables, @c Config::keys() / @c buildGenome / @c evaluate; its serialize() is
 * generated from the @c genome_only marker).
 */
class GGPUParaboloid : public Gem::Geneva::Genome::GGenomeT<GGPUParaboloid> {
public:
    static constexpr bool genome_only =
        true; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GGPUParaboloid";

    /** @brief The factory installs the genome via setGenome(), so the default constructor leaves it empty. */
    GGPUParaboloid() = default;

    /** @brief The values read from this problem's configuration file (with in-source defaults). */
    struct Config {
        std::size_t par_dim = 4; ///< the number of parameters (dimensions)
        double min = -10.;       ///< the lower boundary of each parameter
        double max = 10.;        ///< the upper boundary of each parameter

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting("par_dim", &Config::par_dim, "Number of parameters"),
                setting("min", &Config::min, "Lower bound"),
                setting("max", &Config::max, "Upper bound")
            );
        }
    };

    /** @brief Builds the (structure-only) genome + its shared, immutable layout from the parsed config. */
    static Gem::Geneva::Genome::GGenomeData buildGenome(const Config &c) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(
            c.par_dim,
            Gem::Geneva::Genome::Bounds{.lower = c.min, .upper = c.max}
        ); // structure only; the adaptor lives on the OA config
        return b.build();
    }

    /** @brief Draws the start values; without it every start individual lies in the middle of the range. */
    static void applyConfig(GGPUParaboloid &problem, const Config & /*config*/) {
        problem.randomInit(Gem::Geneva::ActivityMode::ADAPTED);
    }

protected:
    /**
     * @brief The CPU reference objective: f(x) = sum_i x_i^2, minimised at the origin (single criterion).
     * The device kernel computes the same value; the GPU path uses the kernel, not this.
     */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/******************************************************************************/
