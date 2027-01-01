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
#include <set>
#include <string>
#include <vector>

// Geneva headers go here
#include "geneva/oa/GHalt.hpp"

namespace Gem::Geneva {
class GOptimizer; // a friend of the criteria
} /* namespace Gem::Geneva */

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * The base class of the halt criteria a program registers, with an algorithm or, for the whole run,
 * with GOptimizer (registerHaltCriterion()). A criterion gives its name and kind to the constructor
 * and implements two hooks: check_(), asked after every iteration, which returns endAlgorithm() or
 * endRun() with the reason when the criterion is reached, and clone_(). One that keeps counters
 * sets them back in startRun_(). A program recognizes its criterion by the type of Halt::criterion.
 *
 * A criterion made for one type of algorithm, which it asks for more than every algorithm has,
 * derives from GHaltCriterionT. A combination of others gives them to the constructor as its parts
 * and asks them in its check_(), every one every time, so that one with a counter misses no
 * iteration; all else that concerns them happens here.
 *
 * Threads: a criterion is called in the thread of optimize() only. One object is registered once,
 * and it is not used in two runs at the same time; a copy of an algorithm has clones of its
 * criteria.
 */
class GHaltCriterion {
public:
    virtual ~GHaltCriterion() = default;
    GHaltCriterion &operator=(GHaltCriterion const &) = delete;
    GHaltCriterion &operator=(GHaltCriterion &&) = delete;

    /** @brief The name of the criterion, which its halts carry @return The name */
    [[nodiscard]] const std::string &name() const noexcept {
        return name_;
    }
    /**
     * @brief What a halt of the criterion says about the search
     * @return The kind; of allOf() that of its first part, of anyOf() that of the part it was
     * reached by
     */
    [[nodiscard]] HaltKind kind() const noexcept {
        return kind_;
    }

    /**
     * @brief Tells the criterion and its parts that a run starts: a chain, for one registered with
     * GOptimizer, else a run of its algorithm. A run resumed from a checkpoint is such a start as
     * well, since the checkpoint holds no criteria: a counter begins anew, whereas the figures of
     * the context go on
     */
    void startRun();

    /**
     * @brief Tells the criterion and its parts that the algorithm begins a new attempt from another
     * start (the setting restarts.max_restarts), within the same run
     */
    void startAttempt();

    /**
     * @brief Asks the criterion
     * @param now The state of the run
     * @return The halt, with the name and the kind of the criterion; not set while it is not
     * reached
     */
    [[nodiscard]] std::optional<Halt> check(HaltContext const &now);

    /**
     * @brief A copy, with the same state
     * @return The copy; throws if the class has no clone_() of its own
     */
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone() const;

protected:
    /**
     * @brief The constructor
     * @param name The name; an empty one is refused
     * @param kind What a halt of the criterion says about the search
     * @param parts The criteria a combination consists of; an empty pointer among them is refused
     */
    GHaltCriterion(
        std::string name,
        HaltKind kind,
        std::vector<std::shared_ptr<GHaltCriterion>> parts = {}
    );
    /**
     * @brief For the clone_() of a derived class: the copy has copies of the parts
     * @param cp The original
     */
    GHaltCriterion(GHaltCriterion const &cp);
    GHaltCriterion(GHaltCriterion &&) = default;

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

    /**
     * @brief The criteria a combination consists of
     * @return They; empty for a criterion that is none
     */
    [[nodiscard]] const std::vector<std::shared_ptr<GHaltCriterion>> &parts() const noexcept {
        return parts_;
    }
    /** @brief Changes what a halt says about the search, before it is given @param kind The kind */
    void setKind(HaltKind kind) noexcept {
        kind_ = kind;
    }

private:
    // GOptimizer and the algorithms hold the criteria: they copy them and look where each one fits
    friend class Gem::Geneva::GOptimizer;
    friend class GOptimizationAlgorithmBase;

    /**
     * @brief Whether the criterion is reached; asked once after every iteration, so it may keep
     * counters
     * @param now The state of the run @return endAlgorithm() or endRun(), or nothing
     */
    [[nodiscard]] virtual std::optional<Halt> check_(HaltContext const &now) = 0;
    /** @brief A copy: `return std::make_unique<GMine>(*this);` @return The copy */
    [[nodiscard]] virtual std::unique_ptr<GHaltCriterion> clone_() const = 0;
    /** @brief Sets back what the criterion keeps, at the start of a run (startRun()) */
    virtual void startRun_() { /* nothing */
    }
    /**
     * @brief Sets back what belongs to one attempt (startAttempt()). By default a criterion of the
     * kind STANDSTILL begins anew, as in startRun_(), since it speaks of the search of one attempt;
     * any other goes on counting, since a limit holds for all attempts of a run together
     */
    virtual void startAttempt_() {
        if(kind_ == HaltKind::STANDSTILL) {
            this->startRun_();
        }
    }
    /**
     * @brief Whether the criterion is switched off (a limit of 0) for the algorithm that would ask
     * it, so that it is never reached. A combination never says so, whatever its parts
     * @return true if it is
     */
    [[nodiscard]] virtual bool isOff_(GOptimizationAlgorithmBase const & /*algorithm*/) const {
        return false;
    }
    /**
     * @brief The hook of missingAlgorithm()
     * @param algorithm The algorithm
     * @return The name; empty: it fits
     */
    [[nodiscard]] virtual std::string
    missingAlgorithm_(GOptimizationAlgorithmBase const &algorithm) const;

    /**
     * @brief Copies of several criteria (clone())
     * @param criteria They
     * @return The copies, in their order
     */
    [[nodiscard]] static std::vector<std::shared_ptr<GHaltCriterion>>
    clonesOf(std::vector<std::shared_ptr<GHaltCriterion>> const &criteria);
    /**
     * @brief Refuses, with an exception that names it, an object that occurs twice, by itself or as
     * a part of a combination: it would be asked twice in an iteration, and its counters would run
     * at double speed
     * @param criteria The criteria of a run
     */
    static void refuseRepeated(std::vector<std::shared_ptr<GHaltCriterion>> const &criteria);
    /**
     * @brief Enters criteria and their parts into a set, for refuseRepeated()
     * @param criteria They
     * @param seen It
     */
    static void enterEach(
        std::vector<std::shared_ptr<GHaltCriterion>> const &criteria,
        std::set<GHaltCriterion const *> &seen
    );
    /**
     * @brief The type of algorithm the criterion or a part of it is made for (GHaltCriterionT), if
     * an algorithm is not of that type
     * @param algorithm The algorithm @return The name of the type; empty: the criterion can be
     * asked in the algorithm
     */
    [[nodiscard]] std::string missingAlgorithm(GOptimizationAlgorithmBase const &algorithm) const;
    /**
     * @brief Refuses, with an exception that says why, an algorithm the criterion is not made for
     * @param algorithm The algorithm
     */
    void requireFits(GOptimizationAlgorithmBase const &algorithm) const;

    std::string name_;                                   ///< The name
    HaltKind kind_;                                      ///< What a halt says about the search
    std::vector<std::shared_ptr<GHaltCriterion>> parts_; ///< The parts of a combination
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
