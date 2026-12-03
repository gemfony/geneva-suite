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
#include <cstddef>
#include <optional>
#include <tuple>

// Boost headers go here

// Geneva headers go here
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Personality traits for populations comprising parents and children.
 *
 * Adds variables and functions to GPersonalityTraits that are specific to parent-child
 * populations: whether the individual is a parent, and the id of the parent it descended from (its
 * position in the population lives on the GPositionPersonalityTraits base). The parent/child
 * algorithms (the evolutionary algorithm and simulated annealing) install it directly.
 */
class GBaseParChildPersonalityTraits // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::
        GReflectiveInterfaceT<GBaseParChildPersonalityTraits, GPositionPersonalityTraits> {
    ///////////////////////////////////////////////////////////////////////
    // Gem::Weft::access default-constructs this concrete type on load;
    // GReflectiveInterfaceAccess lets the GReflectiveInterfaceT base reach localMembers_().
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class's local data members (mutable access, for serialization).
     *
     * @return A tuple of named member bindings for is_parent_ and parent_id_ (the population
     * position lives on the GPositionPersonalityTraits base)
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("is_parent_", self.is_parent_),
            Gem::Common::make_member("parent_id_", self.parent_id_)
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GBaseParChildPersonalityTraits";

    /** @brief The default constructor */
    GBaseParChildPersonalityTraits() = default;
    /** @brief The copy constructor */
    GBaseParChildPersonalityTraits(const GBaseParChildPersonalityTraits &) = default;
    /** @brief The standard destructor */
    ~GBaseParChildPersonalityTraits() override = default;

    /**
     * @brief Marks the individual as a parent.
     */
    bool setIsParent();
    /**
     * @brief Marks the individual as a child.
     */
    bool setIsChild();

    /**
     * @brief Checks whether this is a parent individual.
     */
    [[nodiscard]] bool isParent() const;

    /**
     * @brief Stores the parent's id with this object.
     */
    void setParentId(const std::size_t &parent_id);
    /**
     * @brief Retrieves the parent id's value.
     */
    [[nodiscard]] std::size_t getParentId() const;
    /**
     * @brief Checks whether a parent id has been set.
     */
    [[nodiscard]] bool parentIdSet() const;
    /** @brief Marks the parent id as unset. */
    void unsetParentId();

    /**
     * @brief Changes these traits for the standard tests: the base's change and the parent flag.
     * @return Whether the traits were changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base from class_name and localMembers_().

    /***************************************************************************/

private:
    /** @brief Whether the individual is a parent (false: a child) */
    bool is_parent_ = false;
    /** @brief The id (population position) of the parent individual; empty while unset */
    std::optional<std::size_t> parent_id_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
