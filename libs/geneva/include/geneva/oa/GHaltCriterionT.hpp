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
#include <concepts>
#include <optional>
#include <string>

// Geneva headers go here
#include "common/GTypeToStringT.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * The base class of a halt criterion made for one type of algorithm (or for all that derive from
 * it): its hook gets the algorithm as that type, read only. An algorithm of another type refuses it
 * at once. GOptimizer takes it and asks it only in those algorithms of its chain that fit; a
 * warning says so if none does.
 *
 * @tparam algorithm_type The type of the algorithm
 */
template <std::derived_from<GOptimizationAlgorithmBase> algorithm_type>
class GHaltCriterionT : public GHaltCriterion {
protected:
    using GHaltCriterion::GHaltCriterion;

private:
    /**
     * @brief Whether the criterion is reached, as GHaltCriterion::check_()
     * @param algorithm The algorithm that runs @param now The state of the run
     * @return endAlgorithm() or endRun(), or nothing
     */
    [[nodiscard]] virtual std::optional<Halt>
    checkAlgorithm_(algorithm_type const &algorithm, HaltContext const &now) = 0;

    /** @brief Asks checkAlgorithm_() @param now The state of the run @return What it gives */
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) final {
        return this->checkAlgorithm_(dynamic_cast<algorithm_type const &>(now.algorithm), now);
    }
    /**
     * @brief Only algorithm_type fits
     * @param algorithm The algorithm
     * @return Its name if it is missing
     */
    [[nodiscard]] std::string
    missingAlgorithm_(GOptimizationAlgorithmBase const &algorithm) const final {
        return dynamic_cast<algorithm_type const *>(&algorithm) != nullptr
                 ? std::string{}
                 : Gem::Common::typeName<algorithm_type>();
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
