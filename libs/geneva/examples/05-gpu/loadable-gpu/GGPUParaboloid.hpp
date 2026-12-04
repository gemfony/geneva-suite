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
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig()
#include "geneva/oa/GAdaptionConfig.hpp"
#include "weft/GArchivePolymorphic.hpp"

/******************************************************************************/
/**
 * @brief An n-dimensional paraboloid problem, written from scratch, shipped as a RUNTIME-LOADABLE module
 * that ALSO carries its own GPU marshaller (see GGPUParaboloidMarshaller.hpp / GGPUParaboloidModule.cpp).
 *
 * This is an ordinary Geneva flat individual -- identical in spirit to example
 * loadable-individual's loadable paraboloid; nothing about it is GPU- or module-specific. Its @c
 * evaluate() (the CPU reference) is @f$ f(x)=\sum_i x_i^2 @f$, minimised at the origin -- the SAME
 * math the companion device kernel (kernels/paraboloid.cu) runs, so a CPU run (@c --consumer @c
 * stc) and a GPU run (@c --consumer @c gpu) agree. The GPU path never calls @c evaluate(): the
 * marshaller flattens the batch and the device kernel evaluates it.
 *
 * It follows the config-driven flat-individual pattern GIndividualFactory<Derived> drives (a @c Config of
 * tunables, @c Config::settings() / @c buildGenome / @c buildAdaptionConfig / @c evaluate; its serialize() is
 * generated from the @c genome_only marker).
 */
class GGPUParaboloid : public Gem::Geneva::Genome::GGenomeT<GGPUParaboloid> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GGPUParaboloid";

    /** @brief The factory installs the genome via setGenome(), so the default constructor leaves it empty. */
    GGPUParaboloid() = default;

    /** @brief The values read from this problem's configuration file (with in-source defaults). */
    struct Config {
        std::size_t par_dim = 4; ///< the number of parameters (dimensions)
        double min = -10.;       ///< the lower boundary of each parameter
        double max = 10.;        ///< the upper boundary of each parameter
        double sigma = 0.5;      ///< the initial Gauss mutation width (a fraction of the range)

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        static auto settings() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting("par_dim", &Config::par_dim, "Number of parameters"),
                setting("min", &Config::min, "Lower bound"),
                setting("max", &Config::max, "Upper bound"),
                setting("sigma", &Config::sigma, "Initial Gauss sigma")
            );
        }
    };

    /** @brief Builds the (structure-only) genome + its shared, immutable layout from the parsed config. */
    static Gem::Geneva::Genome::GenomeData buildGenome(const Config &c) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.addDoubles(
            c.par_dim,
            Genome::Bounds{.lower = c.min, .upper = c.max}
        ); // structure only; the adaptor lives on the OA config
        return b.build();
    }

    /**
     * @brief The OA-owned Gauss adaption config for a genome this problem produces. Reached generically
     * through GGenomeFactory::getAdaptionConfig(), so the launcher need not know this type.
     */
    static std::shared_ptr<Gem::Geneva::OptimizationAlgorithms::GAdaptionConfig>
    buildAdaptionConfig(const Gem::Geneva::Genome::GGenome &sample, const Config &c) {
        namespace OA = Gem::Geneva::OptimizationAlgorithms;
        auto cfg = OA::makeAdaptionConfig(sample);
        for(std::size_t i = 0; i < cfg->doubleGroups().size(); ++i) {
            cfg->groupDouble(i).gauss(
                {.sigma = c.sigma,
                 .sigma_sigma = OA::automatic,
                 .min_sigma = 1e-3,
                 .max_sigma = 2.,
                 .adaption_probability = 1.}
            );
        }
        return cfg;
    }

protected:
    /**
     * @brief The CPU reference objective: f(x) = sum_i x_i^2, minimised at the origin (single criterion).
     * The device kernel computes the same value; the GPU path uses the kernel, not this.
     */
    std::vector<double> evaluate() override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/******************************************************************************/
