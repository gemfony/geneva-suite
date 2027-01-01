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

// Standard headers go here
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

// Geneva headers go here
#include "common/GReflectiveInterfaceT.hpp" // Gem::Common::GReflectiveInterfaceT
#include "common/GSettings.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * A CRTP scaffold that generates the boilerplate every concrete optimization algorithm otherwise
 * repeats by hand. The generic quartet -- clone_(), name_(), load_(), compare_() plus the folded
 * serialize() -- comes from Gem::Common::GReflectiveInterfaceT (single-sourced from the class's
 * localMembers_() and class_name, exactly as everywhere else in the tree); this layer only adds the
 * algorithm-specific overriders getAlgorithmName_() and getAlgorithmMnemonic_(). A concrete algorithm
 * derives as
 *
 *     class GFoo : public GOptimizationAlgorithmT<GFoo>             // direct-from-base algorithms
 *     class GBar : public GOptimizationAlgorithmT<GBar, GParentChildAlgorithm>  // mu/lambda algorithms
 *
 * (the example 03-controlling-runs/parent-child-algorithm writes one of the second kind)
 *
 * and states its identity once, on itself: its member list (localMembers_()), its static string
 * identifiers, the alias naming the personality traits its individuals carry and its settings (all
 * public, so this layer, the mixin and the algorithm factory scaffold can read them):
 *
 *     static constexpr std::string_view class_name          = "GFoo";  // read by GReflectiveInterfaceT
 *     static constexpr std::string_view oa_algorithm_name   = "Foo Optimizer";
 *     static constexpr std::string_view oa_mnemonic         = "foo";   // the command-line mnemonic
 *     using personality_traits_type = GPositionPersonalityTraits;  // what getPersonalityTraits_() hands out
 *
 * The personality traits carry per-individual scratch only, not the algorithm's identity: an algorithm
 * whose individuals need nothing beyond their position in the population names
 * GPositionPersonalityTraits, one with more state names a traits class of its own, derived from
 * GPositionPersonalityTraits: the base stamps every individual's position after each iteration.
 *
 * From these this layer generates the hooks every algorithm would otherwise write alike: the
 * personality traits of a new individual (getPersonalityTraits_()), the check of the settings
 * (checkSettings_(), settings().check()) and their registration in the configuration file
 * (addConfigurationOptions_()). An algorithm that needs more overrides the hook in the usual way.
 *
 * The mixin holds NO data of its own; clone_() returns a GOptimizationAlgorithmBase pointer (the
 * hierarchy root, the default GReflectiveInterfaceT clone-return). An algorithm that adds settings
 * declares its own modifyForTest() for the standard tests (see GOptimizationAlgorithmBase). An
 * algorithm whose load_() is more than a member-wise copy (e.g. GSwarmAlgorithm's iteration-dependent
 * neighbourhood-best handling) overrides the generated load_() in the usual way.
 *
 * A class that derives from a concrete algorithm (GMetaEvolutionaryAlgorithm from
 * GEvolutionaryAlgorithm) derives through this scaffold as well, GOptimizationAlgorithmT<GMeta, GFoo>, so
 * that the identity it states is the one reported; what it does not restate it inherits.
 *
 * @tparam derived_type The concrete algorithm (CRTP).
 * @tparam parent_type  The class to derive from -- GOptimizationAlgorithmBase by default, or an
 *                 intermediate such as GParentChildAlgorithm for the mu/lambda algorithms.
 */
template <typename derived_type, typename parent_type = GOptimizationAlgorithmBase>
class GOptimizationAlgorithmT // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<derived_type, parent_type> {
    /** @brief The mixin base that generates clone_()/name_()/load_()/compare_()/serialize(). */
    using reflective_interface_t = Gem::Common::GReflectiveInterfaceT<derived_type, parent_type>;

public:
    /** @brief Inherit the mixin's (and thereby the parent's) constructors. */
    using reflective_interface_t::reflective_interface_t;

    GOptimizationAlgorithmT() = default;
    /**
     * @brief The copy constructor
     *
     * The object is copied member-wise (default copy).
     */
    GOptimizationAlgorithmT(const GOptimizationAlgorithmT &) = default;
    ~GOptimizationAlgorithmT() override = default;

protected:
    /**
     * @brief Registers the settings of the algorithm in the configuration file: the parent's entries
     * first, then the settings struct of derived_type. A concrete parent (a class derived from an
     * algorithm, as the meta EA from the EA) has registered the same settings already, so only an
     * abstract parent leaves them to this layer.
     *
     * @param gpb The GParserBuilder object to which the configuration options are added
     */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override {
        parent_type::addConfigurationOptions_(gpb);
        if constexpr(std::is_abstract_v<parent_type>) {
            Gem::Common::registerFileSettings(gpb, static_cast<derived_type &>(*this).settings());
        }
    }

private:
    /**
     * @brief Hands out the personality traits of a new individual
     * @return A fresh object of derived_type::personality_traits_type
     */
    [[nodiscard]] std::unique_ptr<GPersonalityTraits> getPersonalityTraits_() const override {
        return std::make_unique<typename derived_type::personality_traits_type>();
    }

    /**
     * @brief The submission policy of the algorithm: the block "submission" of derived_type's
     * settings struct
     * @return The policy, to read and to change
     */
    [[nodiscard]] Gem::Courtier::GSubmissionPolicy &submissionPolicy_() override {
        return static_cast<derived_type &>(*this).settings().submission;
    }
    /** @brief The submission policy of the algorithm, to read @return The policy */
    [[nodiscard]] const Gem::Courtier::GSubmissionPolicy &submissionPolicy_() const override {
        return static_cast<const derived_type &>(*this).settings().submission;
    }

    /**
     * @brief The growth of the population with each restart: the setting population_growth, where the
     * settings of derived_type have one
     * @return It, else 1
     */
    [[nodiscard]] double populationGrowth_() const override {
        auto const &settings = static_cast<const derived_type &>(*this).settings();
        if constexpr(requires { settings.population_growth; }) {
            return settings.population_growth;
        }
        else {
            return 1.;
        }
    }

    /** @brief Checks the settings of the algorithm (the check() of derived_type's settings struct) */
    void checkSettings_() const override {
        static_cast<const derived_type &>(*this).settings().check();
    }

    /**
     * @brief Returns the human-readable name of this optimization algorithm
     *
     * @return The algorithm's human-readable name, taken from derived_type::oa_algorithm_name.
     */
    [[nodiscard]] std::string getAlgorithmName_() const override {
        return std::string(derived_type::oa_algorithm_name);
    }

    /**
     * @brief Returns the command-line mnemonic of this optimization algorithm
     *
     * @return The algorithm's mnemonic, taken from derived_type::oa_mnemonic.
     */
    [[nodiscard]] std::string getAlgorithmMnemonic_() const override {
        return std::string(derived_type::oa_mnemonic);
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
