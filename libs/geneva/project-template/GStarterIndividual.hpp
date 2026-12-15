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
#include "common/GSettings.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include <filesystem>
#include <memory>
#include <string>

namespace Gem::Geneva {

/******************************************************************************/
/**
 * This enum denotes the possible demo function types
 */
enum class TargetFunction : Gem::Common::ENUMBASETYPE {
    PARABOLA = 0,
    NOISY_PARABOLA = 1
};

/**
 * @brief The names of the target functions, as the configuration file holds them. The collection
 * finds this function by argument-dependent lookup, so it stays in the enum's namespace.
 */
constexpr auto gem_enum_names(TargetFunction) {
    return std::to_array<std::pair<TargetFunction, std::string_view>>(
        {{TargetFunction::PARABOLA, "PARABOLA"}, {TargetFunction::NOISY_PARABOLA, "NOISY_PARABOLA"}}
    );
}

// TargetFunction streams through the shared machinery in GCommonEnums.hpp (its
// values are those of its name table); the operators are already re-exported
// into Gem::Geneva by GOptimizationEnums.hpp.

/******************************************************************************/
// A default setting for the factory
const TargetFunction GO_DEFAULT_TARGET_FUNCTION = TargetFunction::PARABOLA;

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
     * @brief Single declaration of this class's local data members. The GReflectiveInterfaceT mixin (via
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
            Gem::Common::makeMember("target_function_", self.target_function_)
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
    GStarterIndividual() = default;

    /** @brief Allows to set the demo function */
    void setTargetFunction(TargetFunction);
    /** @brief Allows to retrieve the current demo function */
    [[nodiscard]] TargetFunction targetFunction() const;

    /**
     * @brief Changes this individual for the standard tests: the genome's change and the target function.
     * @return Whether the individual was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

    /** @brief Emit information about this individual */
    std::string print();

    //---------------------------------------------------------------------------
    // GIndividualFactoryT<GStarterIndividual> hooks. The individual supplies the static hooks the
    // generic factory needs: Config::keys() (the configurable values, including the target
    // function), buildGenome (one constrained double per start value) and applyConfig (the
    // per-object, non-genome target function). How the parameters change is no part of the
    // problem: an adapting algorithm reads it from an adaption file (GStarterAdaption.json, given
    // with -a "ea(adaption=...)").

    //! [problem-factory-hooks#1]
    /** @brief The configurable values parsed from the config file. */
    struct Config {
        std::vector<double> start_values{1., 1., 1.};
        std::vector<double> lower_boundaries{0., 0., 0.};
        std::vector<double> upper_boundaries{2., 2., 2.};
        TargetFunction target_function = GO_DEFAULT_TARGET_FUNCTION;

        /**
         * @brief The keys of the configuration file, each bound to its member
         * (common/GSettings.hpp)
         * @return The description
         */
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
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
                    "NOISY_PARABOLA: a parabola with superimposed noise"
                )
            );
        }

        /**
         * @brief Refuses boundaries that do not fit the start values: one lower and one upper
         * boundary per start value, and lower <= start <= upper for each
         * @throws GException naming what is wrong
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
    static Genome::GGenomeData buildGenome(const Config &c);
    /** @brief Per-object post-config hook: stamps the (non-genome) target function */
    static void applyConfig(GStarterIndividual &ind, const Config &c);
    //! [problem-factory-hooks#2]

protected:
    /***************************************************************************/
    // load_(), compare_(), clone_() and name_() are generated by the Gem::Common::GReflectiveInterfaceT base
    // (via GGenomeT) from localMembers_() -- no hand-written quartet.

    //! [quickstart-individual-decl#3]
    /** @brief The evaluation hook: the selected target function (single criterion). */
    [[nodiscard]] std::vector<double> evaluate() const final;
    //! [quickstart-individual-decl#3]

private:
    /***************************************************************************/

    TargetFunction target_function_ =
        GO_DEFAULT_TARGET_FUNCTION; ///< Specifies which demo function should be used

    /***************************************************************************/
    /** @brief A simple n-dimensional parabola */
    [[nodiscard]] double parabola(const std::vector<double> &par_vec) const;
    /** @brief A "noisy" parabola */
    [[nodiscard]] double noisyParabola(const std::vector<double> &par_vec) const;

    /***************************************************************************/
};

/** @brief Allows to output a GStarterIndividual (or convert it to a string) via its operator<< */
std::ostream &operator<<(std::ostream &, const std::unique_ptr<GStarterIndividual> &);

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A factory for GStarterIndividual objects: an alias for the generic, config-driven
 * GIndividualFactoryT, for which GStarterIndividual supplies Config::keys() and the static
 * buildGenome / applyConfig hooks. Call sites use ctor(path), get_as<>() and
 * registerContentCreator().
 */
// clang-format off
//! [problem-factory-hooks#3]
using GStarterIndividualFactory =
    Gem::Geneva::Genome::GIndividualFactoryT<GStarterIndividual>;
//! [problem-factory-hooks#3]
// clang-format on

/******************************************************************************/

} // namespace Gem::Geneva
