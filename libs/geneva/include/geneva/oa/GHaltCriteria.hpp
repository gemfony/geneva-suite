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

/**
 * @file
 * @brief The halt criteria Geneva has ready for a program, and their combination
 */

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Geneva headers go here
#include "geneva/oa/GHaltCriterion.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/** The running algorithm has found nothing better for a number of iterations ("stall", STANDSTILL) */
class GStallCriterion final : public GHaltCriterion {
public:
    /**
     * @brief The constructor
     * @param iterations The number of iterations; 0 is refused @param action What ends
     */
    explicit GStallCriterion(
        std::uint32_t iterations,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override;

    std::uint32_t iterations_; ///< The number of iterations
    HaltAction action_;        ///< What ends
};

/******************************************************************************/
/**
 * The best raw fitness of the whole run is as good as a threshold: equal to it, below it when minimizing, above it
 * when maximizing ("quality", GOAL_REACHED)
 */
class GQualityCriterion final : public GHaltCriterion {
public:
    /**
     * @brief The constructor
     * @param threshold The threshold; NaN is refused @param action What ends
     */
    explicit GQualityCriterion(double threshold, HaltAction action = HaltAction::END_ALGORITHM);

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override;

    double threshold_;  ///< The threshold
    HaltAction action_; ///< What ends
};

/******************************************************************************/
/**
 * Several criteria, its parts, are reached in the same iteration; allOf() makes it. All parts are asked every time,
 * so that one with a counter misses no iteration. The name is made of theirs ("all_of(stall, quality)"), why()
 * joins their reasons, and what ends is the action of the combination, not that of a part. The kind is that of the
 * first part: which condition decides, only the program knows, and it writes that one first.
 */
class GAllOfCriterion final : public GHaltCriterion {
public:
    /**
     * @brief The constructor
     * @param parts The parts; none, and an empty pointer among them, is refused @param action What ends
     */
    GAllOfCriterion(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action);

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override;
    void startRun_() override;
    [[nodiscard]] std::string
    missingAlgorithm_(GOptimizationAlgorithmBase const *algorithm) const override;

    std::vector<std::shared_ptr<GHaltCriterion>> parts_; ///< The parts
    HaltAction action_;                                  ///< What ends
};

/**
 * @brief A criterion that is reached when all its parts are reached in the same iteration (GAllOfCriterion)
 * @param parts The parts; each belongs to this combination alone @param action What ends @return The criterion
 */
[[nodiscard]] std::shared_ptr<GHaltCriterion>
allOf(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action);

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
