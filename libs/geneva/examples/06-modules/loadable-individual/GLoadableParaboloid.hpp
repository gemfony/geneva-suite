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
 * @brief A minimal optimization problem, written from scratch, to be built as a RUNTIME-LOADABLE module.
 *
 * This is an ordinary Geneva flat individual -- nothing about it is module-specific. It becomes loadable
 * purely because the companion translation unit (GLoadableParaboloidModule.cpp) gives it a small extern "C"
 * gem_module_manifest() entry point via Gem::Geneva::individualManifest(). The very same class could
 * equally be COMPILED INTO a Geneva binary.
 *
 * The problem is an @f$ n @f$-dimensional paraboloid @f$ f(x)=\sum_i x_i^2 @f$, minimised at the origin.
 *
 * It follows the config-driven flat-individual pattern that GIndividualFactory<Derived> drives:
 *  - a @c Config struct of tunables, which binds them to the config file by its @c settings();
 *  - @c buildGenome() turning the config into the (structure-only) genome;
 *  - @c buildAdaptionConfig() supplying the OA-owned mutation config (the "config-strip" model: the
 *    adaptors live on the algorithm, not the genome), which the factory exposes through its base so a
 *    generic optimizer program can wire it up WITHOUT knowing this concrete type;
 *  - @c evaluate() computing the objective;
 *  - a class_name of its own: GGenomeT registers the individual under it, so it can cross the wire and
 *    a checkpoint (its serialize() is generated from the @c genome_only marker; nothing is written by
 *    hand).
 */
class GLoadableParaboloid : public Gem::Geneva::Genome::GGenomeT<GLoadableParaboloid> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GLoadableParaboloid";

    /** @brief The factory installs the genome via setGenome(), so the default constructor leaves it empty. */
    GLoadableParaboloid() = default;

    /**
     * @brief The values read from this problem's configuration file (with in-source defaults, so the
     * problem also works with no config file at all).
     */
    // clang-format off
    //! [modules-individual-hooks]
    struct Config {
        std::size_t par_dim = 2; ///< the number of parameters (dimensions)
        double min = -10.;       ///< the lower boundary of each parameter
        double max = 10.;        ///< the upper boundary of each parameter
        double sigma = 0.5;      ///< the initial Gauss sigma (a fraction of the range)

        /** @brief The keys of this problem's configuration file, each bound to its member. */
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

    /** @brief Builds the structure-only genome + its shared, immutable layout from @p c. */
    static Gem::Geneva::Genome::GenomeData buildGenome(const Config &c) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        // Structure only; the adaptor lives on the OA config.
        b.addDoubles(c.par_dim, Genome::Bounds{.lower = c.min, .upper = c.max});
        return b.build();
    }
    //! [modules-individual-hooks]
    // clang-format on

    /**
     * @brief The OA-owned Gauss adaption config for a genome this problem produces. Reached generically
     * through GGenomeFactory::getAdaptionConfig(), so a generic optimizer program need not know this type.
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
     * @brief The objective: an n-dimensional paraboloid f(x) = sum_i x_i^2, minimised at the origin
     * (single criterion, returned as a one-element vector).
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
