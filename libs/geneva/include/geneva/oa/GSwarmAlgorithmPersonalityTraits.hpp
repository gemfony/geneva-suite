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
#include "geneva/GNamespaceAliases.hpp"

// Standard headers go here

// Boost headers go here

// Geneva headers go here
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * This class adds variables and functions to GPositionPersonalityTraits that are specific
 * to swarm optimization.
 */
class GSwarmAlgorithmPersonalityTraits // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::
        GReflectiveInterfaceT<GSwarmAlgorithmPersonalityTraits, GPositionPersonalityTraits> {
    ///////////////////////////////////////////////////////////////////////
    // Gem::Weft::GAccess default-constructs this concrete type on load;
    // GReflectiveInterfaceAccess lets the base reach localMembers_() for the generated
    // serialize()/load_()/compare_()/name_()/clone_().
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /***************************************************************************/
    /**
     * Single declaration of this class's local data members. It drives the
     * GReflectiveInterfaceT-generated serialize()/load_()/compare_() from one place.
     * personal_best_ (a std::shared_ptr<Genome::GGenome>) is a deep-cloned
     * pointer with no post-load transform, so makeCloneableMember handles it
     * (deep clone on load, deep compare).
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("neighborhood_", self.neighborhood_),
            Gem::Common::makeMember("no_position_update_", self.no_position_update_),
            Gem::Common::makeMember("personal_best_quality_", self.personal_best_quality_),
            Gem::Common::makeCloneableMember("personal_best_", self.personal_best_)
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GSwarmAlgorithmPersonalityTraits";

    GSwarmAlgorithmPersonalityTraits() = default;
    /**
     * @brief The copy constructor
     */
    GSwarmAlgorithmPersonalityTraits(const GSwarmAlgorithmPersonalityTraits &cp);
    GSwarmAlgorithmPersonalityTraits(GSwarmAlgorithmPersonalityTraits &&) noexcept = default;
    ~GSwarmAlgorithmPersonalityTraits() override = default;

    /**
     * @brief The copy assignment: as deep as the copy constructor
     */
    GSwarmAlgorithmPersonalityTraits &operator=(const GSwarmAlgorithmPersonalityTraits &cp);
    /** @brief The move assignment @return A reference to this object */
    GSwarmAlgorithmPersonalityTraits &
    operator=(GSwarmAlgorithmPersonalityTraits &&) noexcept = default;

    /**
     * @brief Specifies in which neighborhood the individual is at present
     */
    void setNeighborhood(std::size_t neighborhood);
    /**
     * @brief Retrieves the id of the neighborhood the individual is in at present
     */
    [[nodiscard]] std::size_t neighborhood() const;

    /** @brief Sets the no_position_update_ flag */
    void setNoPositionUpdate();
    /**
     * @brief Retrieves the current value of the no_position_update_ flag
     */
    [[nodiscard]] bool noPositionUpdate() const;
    /**
     * @brief Retrieves and resets the current value of the no_position_update_ flag
     */
    bool checkNoPositionUpdateAndReset();

    /**
     * @brief Registers a new personal best of the individual: a copy of an individual without its
     * personality, and its quality
     */
    void registerPersonalBest(const Genome::GGenome &p);
    /**
     * @brief Allows to retrieve the personal best individual
     */
    [[nodiscard]] std::shared_ptr<Genome::GGenome> personalBest() const;
    /**
     * @brief Whether a personal best was registered (none before the first evaluation of the
     * particle was seen by its swarm) @return true if there is one
     */
    [[nodiscard]] bool hasPersonalBest() const {
        return nullptr != personal_best_;
    }
    /** @brief Resets the personal best individual */
    void resetPersonalBest();
    /**
     * @brief Retrieve quality of personally best individual
     */
    [[nodiscard]] Fitness personalBestQuality() const;

    /**
     * @brief Changes these traits for the standard tests: the base's change and the neighborhood.
     * @return Whether the traits were changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    /***************************************************************************/

private:
    // serialize(), load_(), compare_(), name_() and clone_() are all generated by the
    // Gem::Common::GReflectiveInterfaceT base from class_name and localMembers_().

    /** @brief Stores the neighborhood id the individual currently belongs to */
    std::size_t neighborhood_ = 0;

    /** @brief Determines whether the individual's position should not be updated */
    bool no_position_update_ = false;

    /** @brief Holds the personally best GGenome */
    std::shared_ptr<Genome::GGenome> personal_best_;
    /** @brief The quality of the personally best individual */
    Fitness personal_best_quality_;
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
