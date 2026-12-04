/**
 * @file GStarterIndividual.hpp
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
#include <iostream>
#include <sstream>
#include <tuple>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GNumberOrAuto.hpp"
#include "common/GSettings.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactory.hpp"
#include <filesystem>
#include <memory>
#include <string>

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
    PARABOLA = 0,
    NOISYPARABOLA = 1
};

// Numeric streaming opt-in for targetFunction; must precede its first streaming
// use (see numeric_enum_values_v in GCommonEnums.hpp).
} /* namespace Geneva */
} /* namespace Gem */
namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::targetFunction> = numeric_enum_range<
    Gem::Geneva::targetFunction::PARABOLA,
    Gem::Geneva::targetFunction::NOISYPARABOLA>();
/** @brief The names of the target functions, as the configuration file holds them (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::targetFunction> =
    std::to_array<std::pair<Gem::Geneva::targetFunction, std::string_view>>(
        {{Gem::Geneva::targetFunction::PARABOLA, "PARABOLA"},
         {Gem::Geneva::targetFunction::NOISYPARABOLA, "NOISYPARABOLA"}}
    );
} /* namespace Gem::Common */
namespace Gem {
namespace Geneva {

// targetFunction streams through the shared machinery in GCommonEnums.hpp (the
// specializations above); the operators are already re-exported into
// Gem::Geneva by GOptimizationEnums.hpp.

/******************************************************************************/
// A number of default settings for the factory
const double GSI_DEF_ADPROB = 1.0;
const double GSI_DEF_SIGMA = 0.025;
const double GSI_DEF_MINSIGMA = 0.001;
const double GSI_DEF_MAXSIGMA = 1;
const targetFunction GO_DEF_TARGETFUNCTION = targetFunction::PARABOLA;

/******************************************************************************/
/**
 * This individual searches for a minimum of a number of predefined functions, each capable
 * of processing their input in multiple dimensions.
 */
//! [quickstart-individual-decl#1]
class GStarterIndividual : public Genome::GGenomeT<GStarterIndividual> {
    //! [quickstart-individual-decl#1]
    ///////////////////////////////////////////////////////////////////////
    // The archive still default-constructs the concrete type on load; GReflectiveInterfaceAccess lets the mixin
    // reach the private localMembers_() below (from which serialize/load_/compare_/clone_/name_ derive).
    //! [weft-local-members#1]
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    //! [weft-local-members#1]

    /**
     * @brief Single declaration of this class'es local data members. The GReflectiveInterfaceT mixin (via
     * GGenomeT) generates serialize() / load_() / compare_() / clone_() / name_() from this one list
     * (plus the GGenome base slice), so a stateful flat individual lives in exactly one place -- no
     * hand-written quartet, no silently-dropped member.
     * @return A tuple of named member references
     */
    // clang-format off
    //! [weft-local-members#2]
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("targetFunction_", self.targetFunction_)
        );
    }
    //! [weft-local-members#2]
    // clang-format on

    ///////////////////////////////////////////////////////////////////////

    //! [quickstart-individual-decl#2]
public:
    /** @brief The class name, for GReflectiveInterfaceT's name_() and compare token. */
    //! [weft-local-members#3]
    static constexpr std::string_view class_name = "GStarterIndividual";
    //! [weft-local-members#3]
    //! [quickstart-individual-decl#2]

    /** @brief The default constructor */
    GStarterIndividual();
    /** @brief A constructor that receives the genome's start values and bounds */
    GStarterIndividual(
        const std::size_t &,
        const std::vector<double> &,
        const std::vector<double> &,
        const std::vector<double> &
    );
    /** @brief A standard copy constructor */
    GStarterIndividual(const GStarterIndividual &);
    /** @brief The standard destructor */
    virtual ~GStarterIndividual();

    /** @brief Allows to set the demo function */
    void setTargetFunction(targetFunction);
    /** @brief Allows to retrieve the current demo function */
    targetFunction getTargetFunction() const;

    /**
     * @brief Changes this individual for the standard tests: the genome's change and the target function.
     * @return Whether the individual was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

    /** @brief Emit information about this individual */
    std::string print();

    //---------------------------------------------------------------------------
    // GIndividualFactory<GStarterIndividual> hooks. The individual supplies the static hooks the
    // generic factory needs: Config::settings() (the configurable values,
    // including the target function), buildGenome (one constrained double per start value), applyConfig
    // (the per-object, non-genome target function) and buildAdaptionConfig (the OA-owned Gauss adaption
    // config, authored from the Config -- NOT stored on the individual). The full ctor + addContent()
    // below remain as a standalone (factory-less) construction path, used by the unit tests.

    //! [problem-factory-hooks#1]
    /** @brief The configurable values parsed from the config file. */
    struct Config {
        double ad_prob = GSI_DEF_ADPROB;
        double sigma = GSI_DEF_SIGMA;
        Gem::Common::GNumberOrAuto sigma_sigma = Gem::Common::automatic;
        double min_sigma = GSI_DEF_MINSIGMA;
        double max_sigma = GSI_DEF_MAXSIGMA;
        std::vector<double> start_values{1., 1., 1.};
        std::vector<double> lower_boundaries{0., 0., 0.};
        std::vector<double> upper_boundaries{2., 2., 2.};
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
                    "algorithm and stated at the start of a run\n(the EA's SELF_ADAPT_SCALED: the "
                    "dimension-scaled rate, otherwise 0.2)"
                ),
                setting("min_sigma", &Config::min_sigma, "The minimum amount value of sigma"),
                setting("max_sigma", &Config::max_sigma, "The maximum amount value of sigma"),
                setting(
                    "start_values",
                    &Config::start_values,
                    "The start values for all parameters\n"
                    "Note that the number of entries also determines\n"
                    "The number of parameter used in the optimization\n"
                    "The number of entries in the vector may be changed\n"
                    "in the configuration file."
                ),
                setting(
                    "lower_boundaries",
                    &Config::lower_boundaries,
                    "The lower boundaries for all parameters\n"
                    "Note that as many entries are needed as\n"
                    "there are entries in start_values"
                ),
                setting(
                    "upper_boundaries",
                    &Config::upper_boundaries,
                    "The upper boundaries for all parameters\n"
                    "Note that as many entries are needed as\n"
                    "there are entries in start_values"
                ),
                setting(
                    "target_function",
                    &Config::target_function,
                    "Specifies which target function should be used:\n"
                    "PARABOLA: a parabola\n"
                    "NOISYPARABOLA: a parabola with superimposed noise"
                )
            );
        }

        /**
         * @brief Refuses boundaries that do not fit the start values: one lower and one upper
         * boundary per start value, and lower <= start <= upper for each
         * @throws gem_exception naming what is wrong
         */
        void check() const {
            Gem::Common::checkThat(
                not start_values.empty() && lower_boundaries.size() == start_values.size() &&
                    upper_boundaries.size() == start_values.size(),
                "GStarterIndividual: ",
                start_values.size(),
                " start values, but ",
                lower_boundaries.size(),
                " lower and ",
                upper_boundaries.size(),
                " upper boundaries"
            );
            for(std::size_t i = 0; i < start_values.size(); ++i) {
                Gem::Common::checkThat(
                    lower_boundaries[i] <= start_values[i] &&
                        start_values[i] <= upper_boundaries[i],
                    "GStarterIndividual: the start value ",
                    start_values[i],
                    " of parameter ",
                    i,
                    " lies outside [",
                    lower_boundaries[i],
                    ", ",
                    upper_boundaries[i],
                    "]"
                );
            }
        }
    };
    //! [problem-factory-hooks#1]

    //! [problem-factory-hooks#2]
    /** @brief Builds the flat genome's structure: one constrained double per start value */
    static Genome::GenomeData buildGenome(const Config &c);
    /** @brief Per-object post-config hook: stamps the (non-genome) target function */
    static void applyConfig(GStarterIndividual &ind, const Config &c);
    /**
     * @brief The OA-owned Gauss adaption config: every parameter group gets the
     * configured adaptor. Authored from the Config -- no adaptor data resides on the
     * individual.
     */
    static std::shared_ptr<OptimizationAlgorithms::GAdaptionConfig>
    buildAdaptionConfig(const Genome::GGenome &sample, const Config &c);
    //! [problem-factory-hooks#2]

    /***************************************************************************/
    /**
	  * This function is used to unify the setup from within the constructor
	  * and factory.
	  */
    static void addContent(
        GStarterIndividual &p,
        const std::size_t &prod_id,
        const std::vector<double> &startValues,
        const std::vector<double> &lowerBoundaries,
        const std::vector<double> &upperBoundaries
    ) {
        Gem::Common::checkThat(not startValues.empty(), "No parameters given");
        Gem::Common::checkThat(
            startValues.size() == lowerBoundaries.size() &&
                startValues.size() == upperBoundaries.size(),
            "Invalid sizes ",
            startValues.size(),
            " / ",
            lowerBoundaries.size(),
            " / ",
            upperBoundaries.size()
        );

        // Check that start values and boundaries have valid values
        for(std::size_t i = 0; i < startValues.size(); i++) {
            Gem::Common::checkValueRange( // We expect the start value to be in the range [lower, upper[
				 startValues.at(i)
				 , lowerBoundaries.at(i)
				 , upperBoundaries.at(i)
				 , false // closed lower boundary
				 , true  // open upper boundary
			 );
        }

        // Build the flat genome's STRUCTURE: one constrained double per parameter. The Gauss adaptor lives
        // solely on the OA-owned config (buildAdaptionConfig()); none of its parameters reside here.
        Genome::GGenomeBuilder b;
        for(std::size_t i = 0; i < startValues.size(); i++) {
            b.addDouble(Genome::Bounds{lowerBoundaries.at(i), upperBoundaries.at(i)})
                .init(startValues.at(i));
        }
        p.setGenome(b.build());

        // The first individual (prod_id == 0) keeps the supplied start values; all others start
        // randomly within bounds.
        if(prod_id != 0) {
            p.randomInit(Gem::Geneva::activityMode::ALLPARAMETERS);
        }
    }

protected:
    /***************************************************************************/
    // load_(), compare_(), clone_() and name_() are generated by the Gem::Common::GReflectiveInterfaceT base
    // (via GGenomeT) from localMembers_() -- no hand-written quartet.

    //! [quickstart-individual-decl#3]
    /** @brief The evaluation hook: the selected target function (single criterion). */
    std::vector<double> evaluate() final;
    //! [quickstart-individual-decl#3]

private:
    /***************************************************************************/

    targetFunction targetFunction_ =
        GO_DEF_TARGETFUNCTION; ///< Specifies which demo function should be used

    /***************************************************************************/
    /** @brief A simple n-dimensional parabola */
    double parabola(const std::vector<double> &parVec) const;
    /** @brief A "noisy" parabola */
    double noisyParabola(const std::vector<double> &parVec) const;

    /***************************************************************************/
};

/** @brief Allows to output a GStarterIndividual (or convert it to a string) via its operator<< */
std::ostream &operator<<(std::ostream &, const std::unique_ptr<GStarterIndividual> &);

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A factory for GStarterIndividual objects: an alias for the generic, config-driven
 * GIndividualFactory, for which GStarterIndividual supplies Config::settings() and the static
 * buildGenome / applyConfig / buildAdaptionConfig hooks. Call sites use ctor(path), get_as<>(),
 * registerContentCreator() and the factory's getAdaptionConfig(sample).
 */
// clang-format off
//! [problem-factory-hooks#3]
using GStarterIndividualFactory =
    Gem::Geneva::Genome::GIndividualFactory<GStarterIndividual>;
//! [problem-factory-hooks#3]
// clang-format on

/**
 * The configuration file of GStarterIndividual, relative to the working directory. A character
 * array, so that it can also be the configuration argument of the module manifest.
 */
inline constexpr char GSTARTERINDIVIDUALCONFIGFILE[] = "./config/GStarterIndividual.json";

/******************************************************************************/

} /* namespace Geneva */
} /* namespace Gem */
