/**
 * @file GFMinIndividual.hpp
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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <cmath>
#include <tuple>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GNumberOrAuto.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GSettings.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactory.hpp"
#include <filesystem>
#include <memory>

namespace Gem {
namespace Geneva {

namespace OptimizationAlgorithms {
class GAdaptionConfig;
} // namespace OptimizationAlgorithms

/******************************************************************************/
/**
 * This enum denotes the possible demo function types
 */
enum class targetFunction : Gem::Common::ENUMBASETYPE {
    GFM_PARABOLA = 0,
    GFM_NOISYPARABOLA = 1
};

// Numeric streaming opt-in for targetFunction; must precede its first streaming
// use (see numeric_enum_values_v in GCommonEnums.hpp).
} /* namespace Geneva */
} /* namespace Gem */
namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::targetFunction> = numeric_enum_range<
    Gem::Geneva::targetFunction::GFM_PARABOLA,
    Gem::Geneva::targetFunction::GFM_NOISYPARABOLA>();
/** @brief The names of the target functions, as the configuration file holds them (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::targetFunction> =
    std::to_array<std::pair<Gem::Geneva::targetFunction, std::string_view>>(
        {{Gem::Geneva::targetFunction::GFM_PARABOLA, "GFM_PARABOLA"},
         {Gem::Geneva::targetFunction::GFM_NOISYPARABOLA, "GFM_NOISYPARABOLA"}}
    );
} /* namespace Gem::Common */
namespace Gem {
namespace Geneva {

// targetFunction streams as its underlying numeric value through the shared
// machinery in GCommonEnums.hpp (marker specialization at the end of this
// header); the operators are already re-exported into Gem::Geneva by
// GOptimizationEnums.hpp.

/******************************************************************************/
// A number of default settings for the factory
const double GFI_DEF_ADPROB = 1.0;
const double GFI_DEF_SIGMA = 0.025;
const double GFI_DEF_MINSIGMA = 0.001;
const double GFI_DEF_MAXSIGMA = 1;
const std::size_t GFI_DEF_PARDIM = 2;
const double GFI_DEF_MINVAR = -10.;
const double GFI_DEF_MAXVAR = 10.;
const targetFunction GO_DEF_TARGETFUNCTION = targetFunction::GFM_PARABOLA;

/******************************************************************************/
/**
 * This individual searches for a minimum of a number of predefined functions, each capable
 * of processing their input in multiple dimensions.
 */
class GFMinIndividual : public Genome::GGenomeT<GFMinIndividual> {
    /////////////////////////////////////////////////////////////////////////////
    // The archive still default-constructs the concrete type on load; GReflectiveInterfaceAccess lets the mixin reach
    // the private localMembers_() below (serialize/load_/compare_/clone_/name_ are all generated from it).
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief The single declaration of this class'es local data members, driving the generated
     * serialize()/load_()/compare_().
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("targetFunction_", self.targetFunction_),
            Gem::Common::make_member("seed_sigma_", self.seed_sigma_)
        );
    }

    /////////////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() and compare token. */
    static constexpr std::string_view class_name = "GFMinIndividual";

    /** @brief The default constructor */
    GFMinIndividual();
    /** @brief A standard copy constructor */
    GFMinIndividual(const GFMinIndividual &);
    /** @brief The standard destructor */
    ~GFMinIndividual() override;

    /** @brief Allows to set the demo function */
    void setTargetFunction(targetFunction);
    /** @brief Allows to retrieve the current demo function */
    targetFunction getTargetFunction() const;

    /** @brief Retrieves the average value of the sigma used in Gauss adaptors */
    double getAverageSigma() const;

    //---------------------------------------------------------------------------
    // GIndividualFactory<GFMinIndividual> hooks. The individual supplies the static hooks the generic
    // factory needs: Config::settings() (the configurable values, including the
    // target function), buildGenome (one shared constrained-double group), buildAdaptionConfig (the
    // OA-owned Gauss adaptor for that group) and applyConfig (the target function + the seed sigma stamped
    // for the getAverageSigma() telemetry hook -- per-object, non-genome settings).

    /** @brief The configurable values parsed from the config file. */
    struct Config {
        double ad_prob = GFI_DEF_ADPROB;
        double sigma = GFI_DEF_SIGMA;
        Gem::Common::GNumberOrAuto sigma_sigma = Gem::Common::automatic;
        double min_sigma = GFI_DEF_MINSIGMA;
        double max_sigma = GFI_DEF_MAXSIGMA;
        std::size_t par_dim = GFI_DEF_PARDIM;
        double min_var = GFI_DEF_MINVAR;
        double max_var = GFI_DEF_MAXVAR;
        targetFunction target_function = GO_DEF_TARGETFUNCTION;

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        static auto settings() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting(
                    "ad_prob",
                    &Config::ad_prob,
                    "The probability for random adaptions of values in evolutionary algorithms"
                ),
                setting("sigma", &Config::sigma, "The sigma for gauss-adaption in ES"),
                setting(
                    "sigma_sigma",
                    &Config::sigma_sigma,
                    "The self-adaption rate of sigma: "
                    "a number, used as written, or \"auto\":\nan automatic rate is chosen by the "
                    "algorithm and stated at the start of a run (the EA's SELF_ADAPT_SCALED: the "
                    "dimension-scaled rate, otherwise 0.2)"
                ),
                setting("min_sigma", &Config::min_sigma, "The minimum amount value of sigma"),
                setting("max_sigma", &Config::max_sigma, "The maximum amount value of sigma"),
                setting(
                    "par_dim",
                    &Config::par_dim,
                    "The number of dimensions used for the demo function"
                ),
                setting(
                    "min_var",
                    &Config::min_var,
                    "The lower boundary of the initialization range for parameters"
                ),
                setting(
                    "max_var",
                    &Config::max_var,
                    "The upper boundary of the initialization range for parameters"
                ),
                setting(
                    "target_function",
                    &Config::target_function,
                    "Specifies which target function should be used:\nGFM_PARABOLA: a parabola\n"
                    "GFM_NOISYPARABOLA: a parabola with superimposed noise"
                )
            );
        }
    };

    /** @brief Builds the flat genome's structure: one shared constrained-double group of par_dim values */
    static Genome::GenomeData buildGenome(const Config &c);
    /** @brief The OA-owned adaption config: the shared double group gets the configured Gauss adaptor */
    static std::shared_ptr<OptimizationAlgorithms::GAdaptionConfig>
    buildAdaptionConfig(const Genome::GGenome &sample, const Config &c);
    /** @brief Per-object post-config hook: the target function and the seed sigma for getAverageSigma() */
    static void applyConfig(GFMinIndividual &ind, const Config &c);

protected:
    /***************************************************************************/
    /** @brief The evaluation hook: the selected target function on the genome (single criterion). */
    std::vector<double> evaluate() final;

    /***************************************************************************/

private:
    /***************************************************************************/
    targetFunction targetFunction_ =
        GO_DEF_TARGETFUNCTION; ///< Specifies which demo function should be used

    double seed_sigma_ =
        GFI_DEF_SIGMA; ///< The configured seed sigma, stamped by the factory for getAverageSigma()

    /***************************************************************************/
    /** @brief A simple n-dimensional parabola */
    static double parabola(const std::vector<double> &parVec);
    /** @brief A "noisy" parabola */
    static double noisyParabola(const std::vector<double> &parVec);

    /***************************************************************************/
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A factory for GFMinIndividual objects: an alias for the generic, config-driven GIndividualFactory,
 * for which GFMinIndividual supplies Config::settings() and the static buildGenome / buildAdaptionConfig /
 * applyConfig hooks. Call sites use ctor(path), operator(), get_as<>() and getAdaptionConfig().
 */
using GFMinIndividualFactory = Gem::Geneva::Genome::GIndividualFactory<GFMinIndividual>;

/******************************************************************************/

} /* namespace Geneva */
} /* namespace Gem */
