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
#include <optional>
#include <string>

// Geneva headers go here
#include "geneva/oa/GHalt.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * The base class of the halt criteria a program registers, with an algorithm or, for the whole run, with GOptimizer
 * (registerHaltCriterion()). A criterion gives its name and kind to the constructor and implements two hooks:
 * check_(), asked after every iteration, which returns endAlgorithm() or endRun() with the reason when the
 * criterion is reached, and clone_(). One that keeps counters sets them back in startRun_(). A program recognizes its
 * criterion by the type of Halt::criterion.
 *
 * A criterion made for one type of algorithm, which it asks for more than every algorithm has, derives from
 * GHaltCriterionT.
 *
 * Threads: a criterion is called in the thread of optimize() only. One object is registered once, and it is not used
 * in two runs at the same time; a copy of an algorithm has clones of its criteria.
 */
class GHaltCriterion {
public:
    virtual ~GHaltCriterion() = default;

    /** @brief The name of the criterion, which its halts carry @return The name */
    [[nodiscard]] const std::string &name() const noexcept {
        return name_;
    }
    /** @brief What a halt of the criterion says about the search @return The kind */
    [[nodiscard]] HaltKind kind() const noexcept {
        return kind_;
    }

    /**
     * @brief Tells the criterion that a run starts: a chain, for one registered with GOptimizer, else a run of its
     * algorithm. A run resumed from a checkpoint is such a start as well, since the checkpoint holds no
     * criteria: a counter begins anew, whereas the figures of the context go on
     */
    void startRun();

    /**
     * @brief Asks the criterion
     * @param now The state of the run
     * @return The halt, with the name and the kind of the criterion; not set while it is not reached
     */
    [[nodiscard]] std::optional<Halt> check(HaltContext const &now);

    /** @brief A copy, with the same state @return The copy; throws if the class has no clone_() of its own */
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone() const;

    /**
     * @brief The type of algorithm the criterion is made for (GHaltCriterionT), if an algorithm is not of that type
     * @param algorithm The algorithm @return The name of the type; empty: the criterion can be asked in the algorithm
     */
    [[nodiscard]] std::string missingAlgorithm(GOptimizationAlgorithmBase const &algorithm) const;
    /**
     * @brief Refuses, with an exception that says why, an algorithm the criterion is not made for
     * @param algorithm The algorithm
     */
    void requireFits(GOptimizationAlgorithmBase const &algorithm) const;

protected:
    /**
     * @brief The constructor
     * @param name The name; an empty one is refused
     * @param kind What a halt of the criterion says about the search
     */
    GHaltCriterion(std::string name, HaltKind kind);
    // Only for the clone_() of a derived class: a copy through the base would lose its part
    GHaltCriterion(GHaltCriterion const &) = default;
    GHaltCriterion(GHaltCriterion &&) = default;
    GHaltCriterion &operator=(GHaltCriterion const &) = default;
    GHaltCriterion &operator=(GHaltCriterion &&) = default;

    /**
     * @brief The halt that ends the algorithm: the next one of a chain goes on
     * @param reason Why, as words that follow "because", without a full stop @return The halt
     */
    [[nodiscard]] static Halt endAlgorithm(std::string reason);
    /**
     * @brief The halt that ends the whole run, with its result
     * @param reason Why, as words that follow "because", without a full stop @return The halt
     */
    [[nodiscard]] static Halt endRun(std::string reason);

private:
    /**
     * @brief Whether the criterion is reached; asked once after every iteration, so it may keep counters
     * @param now The state of the run @return endAlgorithm() or endRun(), or nothing
     */
    [[nodiscard]] virtual std::optional<Halt> check_(HaltContext const &now) = 0;
    /** @brief A copy: `return std::make_unique<GMine>(*this);` @return The copy */
    [[nodiscard]] virtual std::unique_ptr<GHaltCriterion> clone_() const = 0;
    /** @brief Sets back what the criterion keeps, at the start of a run (startRun()) */
    virtual void startRun_() { /* nothing */
    }
    /** @brief The hook of missingAlgorithm() @param algorithm The algorithm @return The name; empty: it fits */
    [[nodiscard]] virtual std::string
    missingAlgorithm_(GOptimizationAlgorithmBase const &algorithm) const;

    std::string name_; ///< The name
    HaltKind kind_;    ///< What a halt says about the search
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
