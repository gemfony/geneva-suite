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
#include <utility>

// Geneva headers go here
#include "geneva/oa/GHaltCriterion.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * What the ready-made criteria and those of the algorithms have in common, so that each of them
 * holds its name, its kind and its rule alone: who makes the object says what ends, and a copy is
 * made by the copy constructor. A criterion of a program that always ends the same thing needs none
 * of this and derives from GHaltCriterion.
 *
 * @tparam derived_type The class of the criterion (CRTP)
 * @tparam base_type GHaltCriterion, or GHaltCriterionT for one made for a type of algorithm
 */
template <typename derived_type, typename base_type = GHaltCriterion>
class GActionCriterionT : public base_type {
    friend derived_type;

    /**
     * @brief The constructor
     * @param action What ends @param for_base What the constructor of base_type takes: the name,
     * the kind, the parts
     */
    template <typename... args_type>
    explicit GActionCriterionT(HaltAction action, args_type &&...for_base)
      : base_type(std::forward<args_type>(for_base)...)
      , action_(action) { /* nothing */
    }

    /**
     * @brief The halt with the action of this object
     * @param reason Why, as words that follow "because", without a full stop @return The halt
     */
    [[nodiscard]] Halt endWithAction(std::string reason) const {
        return Halt{.action = action_, .reason = std::move(reason)};
    }

    /** @brief A copy @return It */
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const final {
        return std::make_unique<derived_type>(static_cast<derived_type const &>(*this));
    }

    HaltAction action_; ///< What ends
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
