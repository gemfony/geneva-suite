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
 * @brief The halt criteria Geneva has ready for a program, and their combination. A limit of 0 switches a criterion
 * off, as the settings' keys mean it: it is never reached, so a program can pass on a configured number
 */

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "geneva/oa/GActionCriterionT.hpp"
#include "geneva/oa/GHaltCriterion.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/** @brief Whose figure a ready-made criterion compares with its limit */
enum class HaltScope : Gem::Common::ENUMBASETYPE {
    ALGORITHM, ///< That of the running algorithm, from its own start
    RUN        ///< That of the whole run, through all algorithms of the chain so far
};

/******************************************************************************/
/** A number of iterations has been reached ("max_iterations", of the whole run "max_run_iterations"; LIMIT) */
class GIterationCriterion final : public GActionCriterionT<GIterationCriterion> {
public:
    /**
     * @brief The constructor
     * @param iterations The number of iterations (0: off) @param scope Whose iterations count
     * @param action What ends
     */
    GIterationCriterion(
        std::uint32_t iterations,
        HaltScope scope,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] bool isOff_() const override {
        return iterations_ == 0;
    }

    std::uint32_t iterations_; ///< The number of iterations
    HaltScope scope_;          ///< Whose iterations count
};

/******************************************************************************/
/**
 * The next iteration could take the evaluations beyond a limit, so that the limit is kept ("max_evaluations", of the
 * whole run "max_run_evaluations"; LIMIT). In an algorithm that cannot say what its next iteration needs, the limit
 * must have been reached
 */
class GEvaluationCriterion final : public GActionCriterionT<GEvaluationCriterion> {
public:
    /**
     * @brief The constructor
     * @param evaluations The number of evaluations (0: off) @param scope Whose evaluations count
     * @param action What ends
     */
    GEvaluationCriterion(
        std::uint64_t evaluations,
        HaltScope scope,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] bool isOff_() const override {
        return evaluations_ == 0;
    }

    std::uint64_t evaluations_; ///< The number of evaluations
    HaltScope scope_;           ///< Whose evaluations count
};

/******************************************************************************/
/**
 * A time has passed since the start of the algorithm, or of the chain in this job ("max_duration", of the whole run
 * "max_run_duration"; LIMIT). It is asked between two iterations; the settings max_duration and max_run_duration
 * end the wait for the evaluations of an iteration as well
 */
class GDurationCriterion final : public GActionCriterionT<GDurationCriterion> {
public:
    /**
     * @brief The constructor
     * @param duration The time (0: off), e.g. std::chrono::minutes(10); a negative one is refused
     * @param scope Whose time counts @param action What ends
     */
    GDurationCriterion(
        std::chrono::duration<double> duration,
        HaltScope scope,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] bool isOff_() const override {
        return duration_.count() == 0.;
    }

    std::chrono::duration<double> duration_; ///< The time
    HaltScope scope_;                        ///< Whose time counts
};

/******************************************************************************/
/**
 * The running algorithm has found nothing better for a number of iterations ("max_stall_iterations", STANDSTILL).
 * Nobody counts the stalls of a whole run
 */
class GStallCriterion final : public GActionCriterionT<GStallCriterion> {
public:
    /**
     * @brief The constructor
     * @param iterations The number of iterations (0: off) @param action What ends
     */
    explicit GStallCriterion(
        std::uint32_t iterations,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
    [[nodiscard]] bool isOff_() const override {
        return iterations_ == 0;
    }

    std::uint32_t iterations_; ///< The number of iterations
};

/******************************************************************************/
/**
 * The best raw fitness is as good as a threshold: equal to it, below it when minimizing, above it when maximizing
 * ("quality_threshold", GOAL_REACHED)
 */
class GQualityCriterion final : public GActionCriterionT<GQualityCriterion> {
public:
    /**
     * @brief The constructor
     * @param threshold The threshold; NaN is refused
     * @param scope Whose best counts: that of the whole run includes the values handed on by the algorithms before
     * @param action What ends
     */
    explicit GQualityCriterion(
        double threshold,
        HaltScope scope = HaltScope::RUN,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;

    double threshold_; ///< The threshold
    HaltScope scope_;  ///< Whose best counts
};

/******************************************************************************/
/**
 * Several criteria, its parts, are reached in the same iteration; allOf() makes it. All parts are asked every time,
 * so that one with a counter misses no iteration. The name is made of theirs ("all_of(max_stall_iterations,
 * quality_threshold)"), why() joins their reasons, and what ends is the action of the combination, not that of a
 * part. The kind is that of the first part: which condition decides, only the program knows, and it writes that one
 * first. It fits the algorithms all its parts fit. With a part that is switched off it is never reached.
 */
class GAllOfCriterion final : public GActionCriterionT<GAllOfCriterion> {
public:
    /**
     * @brief The constructor
     * @param parts The parts; at least one @param action What ends
     */
    GAllOfCriterion(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action);

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
};

/**
 * @brief A criterion that is reached when all its parts are reached in the same iteration (GAllOfCriterion)
 * @param parts The parts; each belongs to this combination alone @param action What ends @return The criterion
 */
[[nodiscard]] std::shared_ptr<GHaltCriterion>
allOf(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action);

/******************************************************************************/
/**
 * At least one of several criteria, its parts, is reached; anyOf() makes it. It is of use within a combination, or
 * where the parts are to end the same thing: criteria registered one by one are asked each for itself anyway. The
 * name is made of theirs ("any_of(tol_x, stagnation)"); why() joins the reasons of the parts that are reached, and
 * the kind is that of the first of them.
 */
class GAnyOfCriterion final : public GActionCriterionT<GAnyOfCriterion> {
public:
    /**
     * @brief The constructor
     * @param parts The parts; at least one @param action What ends
     */
    GAnyOfCriterion(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action);

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
};

/**
 * @brief A criterion that is reached when at least one of its parts is (GAnyOfCriterion)
 * @param parts The parts; each belongs to this combination alone @param action What ends @return The criterion
 */
[[nodiscard]] std::shared_ptr<GHaltCriterion>
anyOf(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action);

/******************************************************************************/
/**
 * A criterion, its part, is not reached; notReached() makes it, for a combination ("converged, but not good enough").
 * By itself it is reached after the first iteration as a rule, and always with a part that is switched off. The name
 * is "not(quality_threshold)", and why() says that the part is not reached. The kind is LIMIT, since what is not
 * reached says nothing about the search: in allOf() it stands behind the part that does.
 */
class GNotReachedCriterion final : public GActionCriterionT<GNotReachedCriterion> {
public:
    /** @brief The constructor @param part The part @param action What ends */
    explicit GNotReachedCriterion(
        std::shared_ptr<GHaltCriterion> const &part,
        HaltAction action = HaltAction::END_ALGORITHM
    );

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
};

/**
 * @brief A criterion that is reached while another one is not (GNotReachedCriterion). As a part of a combination it
 * needs no action
 * @param part The other one; it belongs to this one alone @return The criterion
 */
[[nodiscard]] std::shared_ptr<GHaltCriterion>
notReached(std::shared_ptr<GHaltCriterion> const &part);

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
