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

#include "geneva/oa/GHaltCriteria.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "common/GChecks.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/** @brief The constructor (see the header) */
GStallCriterion::GStallCriterion(std::uint32_t iterations, HaltAction action)
  : GHaltCriterion("stall", HaltKind::STANDSTILL)
  , iterations_(iterations)
  , action_(action) {
    Gem::Common::checkThat(iterations_ != 0, "A stall criterion needs at least one iteration");
}

/******************************************************************************/
/** @brief Reached once the algorithm has stalled often enough @param now The run @return The halt */
std::optional<Halt> GStallCriterion::check_(HaltContext const &now) {
    auto const stalls = now.algorithm.stallCounter();
    if(stalls < iterations_) {
        return std::nullopt;
    }
    return Halt{
        .action = action_,
        .reason = std::format("nothing better was found for {} iteration(s)", stalls)
    };
}

/******************************************************************************/
/** @brief A copy @return It */
std::unique_ptr<GHaltCriterion> GStallCriterion::clone_() const {
    return std::make_unique<GStallCriterion>(*this);
}

/******************************************************************************/
/** @brief The constructor (see the header) */
GQualityCriterion::GQualityCriterion(double threshold, HaltAction action)
  : GHaltCriterion("quality", HaltKind::GOAL_REACHED)
  , threshold_(threshold)
  , action_(action) {
    Gem::Common::checkThat(
        not std::isnan(threshold_),
        "The threshold of a quality criterion is NaN"
    );
}

/******************************************************************************/
/** @brief Reached once the best of the run is good enough @param now The run @return The halt */
std::optional<Halt> GQualityCriterion::check_(HaltContext const &now) {
    double const best = now.run.best.raw;
    // All individuals of a run have the same MaxMode
    if(now.algorithm.empty() or
       not isBetterOrEqual(best, threshold_, (*now.algorithm.begin())->settings().max_mode)) {
        return std::nullopt;
    }
    return Halt{
        .action = action_,
        .reason =
            std::format("the best value {:g} has reached the threshold {:g}", best, threshold_)
    };
}

/******************************************************************************/
/** @brief A copy @return It */
std::unique_ptr<GHaltCriterion> GQualityCriterion::clone_() const {
    return std::make_unique<GQualityCriterion>(*this);
}

/******************************************************************************/
namespace {
/** @brief The name of a combination; refuses missing parts @param parts The parts @return The name */
std::string allOfName(std::vector<std::shared_ptr<GHaltCriterion>> const &parts) {
    Gem::Common::checkThat(not parts.empty(), "allOf() needs at least one halt criterion");
    std::string names;
    for(auto const &part : parts) {
        Gem::Common::checkThat(part != nullptr, "allOf() was given an empty halt criterion");
        names += (names.empty() ? "" : ", ") + part->name();
    }
    return "all_of(" + names + ")";
}
} /* namespace */

/******************************************************************************/
/** @brief The constructor (see the header) */
GAllOfCriterion::GAllOfCriterion(
    std::vector<std::shared_ptr<GHaltCriterion>> parts,
    HaltAction action
)
  : GHaltCriterion(allOfName(parts), parts.front()->kind())
  , parts_(std::move(parts))
  , action_(action) { /* nothing */
}

/******************************************************************************/
/** @brief Asks every part; reached if all are @param now The run @return The halt */
std::optional<Halt> GAllOfCriterion::check_(HaltContext const &now) {
    std::string reasons;
    bool all_reached = true;
    for(auto const &part : parts_) {
        auto const halt = part->check(now); // asked also if an earlier part is not reached
        all_reached = all_reached and halt;
        if(halt) {
            reasons += (reasons.empty() ? "" : ", and ") + halt->why();
        }
    }
    if(not all_reached) {
        return std::nullopt;
    }
    return Halt{.action = action_, .reason = std::move(reasons)};
}

/******************************************************************************/
/** @brief A copy with copies of the parts @return It */
std::unique_ptr<GHaltCriterion> GAllOfCriterion::clone_() const {
    auto copy = std::make_unique<GAllOfCriterion>(*this);
    for(auto &part : copy->parts_) {
        part = part->clone();
    }
    return copy;
}

/******************************************************************************/
/** @brief Tells every part that a run starts */
void GAllOfCriterion::startRun_() {
    for(auto const &part : parts_) {
        part->startRun();
    }
}

/******************************************************************************/
/** @brief The combination fits where all parts do @param algorithm The place @return What is missing */
std::string GAllOfCriterion::missingAlgorithm_(GOptimizationAlgorithmBase const *algorithm) const {
    for(auto const &part : parts_) {
        part->requireFits(algorithm); // names the part in its message
    }
    return {};
}

/******************************************************************************/
/** @brief Makes a GAllOfCriterion (see the header) */
std::shared_ptr<GHaltCriterion>
allOf(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action) {
    return std::make_shared<GAllOfCriterion>(std::move(parts), action);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
