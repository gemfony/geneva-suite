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
#include <tuple>

// Geneva headers go here
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * The personality traits of every algorithm whose only per-individual state is the individual's
 * POSITION in the population (its slot / vertex / particle / ant index), and the base of every traits
 * class that adds more: GOptimizationAlgorithmBase stamps the position into it once per iteration,
 * before the monitors run, so no algorithm stamps it. It owns the position member, its accessors, the serialization, the
 * load_()/compare_() machinery and the change for the standard tests -- stated ONCE.
 *
 * The class is concrete: an algorithm that needs nothing beyond the position installs it directly
 * (Nelder-Mead, CGD, ACO, GSA, the parameter scan, SPSO2011 and sep-CMA-ES do). Several algorithms
 * therefore install the same personality type; nothing relies on the type to tell them apart. A
 * checkpoint names the algorithm that wrote it in its own first field, and an individual's scratch
 * is cleared whenever it passes to another algorithm (Invariant 6), so a personality is only ever
 * read by the algorithm that installed it.
 */
class GPositionPersonalityTraits // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<GPositionPersonalityTraits, GPersonalityTraits> {
    ///////////////////////////////////////////////////////////////////////
    // Gem::Weft::access default-constructs this concrete type on load; GReflectiveInterfaceAccess
    // lets the GReflectiveInterfaceT base reach this class's localMembers_() (pop_pos_).
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GPositionPersonalityTraits";

    /** @brief The default constructor */
    GPositionPersonalityTraits() = default;
    /**
     * @brief The copy constructor
     * @param cp Another GPositionPersonalityTraits object whose state is copied
     */
    GPositionPersonalityTraits(const GPositionPersonalityTraits &cp) = default;
    /** @brief The standard destructor */
    ~GPositionPersonalityTraits() override = default;

    /**
     * @brief Sets the position of the individual in the population.
     * @param pop_pos The individual's position in the population
     */
    void setPopulationPosition(std::size_t pop_pos) {
        pop_pos_ = pop_pos;
    }
    /**
     * @brief Retrieves the position of the individual in the population.
     * @return The individual's stored position in the population
     */
    [[nodiscard]] std::size_t getPopulationPosition() const {
        return pop_pos_;
    }

    /**
     * @brief Changes these traits for the standard tests: the population position. Traits that add
     * members call this function and change their own.
     * @return Whether the traits were changed (always true)
     */
    bool modifyForTest();

protected:
    /***************************************************************************/
    /** @brief Single declaration of this class'es local data members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::make_member("pop_pos_", self.pop_pos_));
    }

    // load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base from class_name and the localMembers_()
    // declaration above. Each derived traits class carries its own generated
    // load_()/compare_() keyed on its concrete type; this slice only handles pop_pos_.

    /***************************************************************************/

private:
    /** @brief Stores the current position in the population */
    std::size_t pop_pos_ = 0;
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
