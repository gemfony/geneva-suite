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

// Standard headers go here
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Geneva headers go here
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/**
 * The tests' access to what GOptimizationAlgorithmBase keeps from a program: the run state that the
 * halt criteria and the stall action read, the calls of the run loop and the population. One definition for every
 * test file of the executable.
 */
struct GOptimizationAlgorithmBaseTestAccess {
    static void setIteration(GOptimizationAlgorithmBase &alg, std::uint32_t iteration) {
        alg.iteration_ = iteration;
    }
    /** Lets the running attempt of @p alg begin with the iteration @p start */
    static void setAttemptStart(GOptimizationAlgorithmBase &alg, std::uint32_t start) {
        alg.attempt_start_iteration_ = start;
    }
    static void setHalted(GOptimizationAlgorithmBase &alg, bool halted) {
        alg.halted_ = halted;
    }
    static void setStallCounter(GOptimizationAlgorithmBase &alg, std::uint32_t stalls) {
        alg.stall_counter_ = stalls;
    }
    static void setBestKnown(GOptimizationAlgorithmBase &alg, double fitness) {
        alg.best_known_primary_fitness_ = {fitness, fitness};
    }
    /** @return The name of the limit of the settings that @p alg has reached; empty: none */
    static std::string settingsHalt(GOptimizationAlgorithmBase const &alg) {
        // Of the state the limits of an algorithm read the algorithm alone, which has not begun a
        // run here
        return alg.settingsHalt_(HaltContext{.algorithm = alg, .run = {}}).value_or(Halt{}).name;
    }
    /** @return The name of the first criterion of its own that @p alg has reached; empty: none */
    static std::string ownHalt(GOptimizationAlgorithmBase const &alg) {
        for(auto const &criterion : alg.own_criteria_) {
            if(criterion->check(alg.haltContext_())) {
                return criterion->name();
            }
        }
        return {};
    }
    static bool stallActionDue(GOptimizationAlgorithmBase const &alg) {
        return alg.stallCounterThresholdReached();
    }
    /** @return Whether the checkpoint @p cp was written by an algorithm of the mnemonic of @p alg */
    static bool
    checkpointFits(GOptimizationAlgorithmBase const &alg, std::filesystem::path const &cp) {
        return alg.checkpointFits(cp);
    }
    /** @return What the base of @p alg states about the next iteration, whatever @p alg overrides */
    static std::optional<std::uint64_t>
    baseNextIterationEvaluations(GOptimizationAlgorithmBase const &alg) {
        return alg.GOptimizationAlgorithmBase::nextIterationEvaluations_();
    }
    /** Runs the action of the base of @p alg on a stall, whatever @p alg overrides */
    static void baseActOnStalls(GOptimizationAlgorithmBase &alg) {
        alg.GOptimizationAlgorithmBase::actOnStalls_();
    }
    /** Resets the stall counter of @p alg, as a derived algorithm does */
    static void resetStallCounter(GOptimizationAlgorithmBase &alg) {
        alg.resetStallCounter();
    }
    /** @return The population of @p alg, to read and to change */
    static std::vector<std::unique_ptr<Genome::GGenome>> &
    population(GOptimizationAlgorithmBase &alg) {
        return alg.population();
    }
    /** @return The population of @p alg, to read */
    static const std::vector<std::unique_ptr<Genome::GGenome>> &
    population(const GOptimizationAlgorithmBase &alg) {
        return alg.population();
    }
    /** The filter of late returns, without a consumer (see the class) */
    static void retainIntegrableLateReturns(
        std::vector<std::unique_ptr<Genome::GGenome>> &items,
        std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> &seen
    ) {
        GOptimizationAlgorithmBase::retainIntegrableLateReturns(items, seen);
    }
    /** @brief Adds a copy of @p ind to the archive of the best individuals of @p alg */
    static void addToArchive(GOptimizationAlgorithmBase &alg, const Genome::GGenome &ind) {
        alg.best_global_individuals_pq_.addClone(ind.clone<Genome::GGenome>());
    }
    /** @brief The population @p alg hands on when it ends early (keepEvaluatedIndividuals_()) */
    static void keepEvaluatedIndividuals(GOptimizationAlgorithmBase &alg) {
        alg.keepEvaluatedIndividuals_();
    }
    /**
     * @brief Settles the slots of @p outcome in @p items, from @p start, as a submission of @p alg
     * evaluated outside the consumer does
     */
    static void settleOutcome(
        GOptimizationAlgorithmBase &alg,
        std::vector<std::unique_ptr<Genome::GGenome>> &items,
        std::size_t start,
        Gem::Courtier::GBatchOutcome outcome
    ) {
        alg.settleOutcome_(items, start, outcome);
    }
    /** @return The identity of @p alg as a submitter */
    static Gem::Courtier::SUBMISSION_UUID_TYPE submitter(const GOptimizationAlgorithmBase &alg) {
        return alg.submitter_;
    }
    /** @brief Sets the identity of @p alg as a submitter, as a run does when it starts */
    static void setSubmitter(
        GOptimizationAlgorithmBase &alg,
        const Gem::Courtier::SUBMISSION_UUID_TYPE &submitter
    ) {
        alg.submitter_ = submitter;
    }
    /** @return The late returns of the registered consumer that @p alg would integrate now */
    static std::vector<std::unique_ptr<Genome::GGenome>>
    oldWorkItems(const GOptimizationAlgorithmBase &alg) {
        return alg.getOldWorkItems();
    }
    /** Adds the clean individuals of the population of @p alg to @p archive */
    static void addCleanStoredBests(
        GOptimizationAlgorithmBase &alg,
        Genome::GGenomeFixedSizePriorityQueue &archive
    ) {
        alg.addCleanStoredBests(archive);
    }
};

} /* namespace Gem::Geneva::OptimizationAlgorithms */

namespace Gem::Tests {
/**
 * @brief The population of an algorithm, for a test that sets up or inspects individuals directly
 * @param alg The algorithm
 * @return Its population
 */
inline std::vector<std::unique_ptr<Geneva::Genome::GGenome>> &
populationOf(Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase &alg) {
    return Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBaseTestAccess::population(alg);
}
/** @brief The population of an algorithm, to read @param alg The algorithm @return Its population */
inline const std::vector<std::unique_ptr<Geneva::Genome::GGenome>> &
populationOf(const Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase &alg) {
    return Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBaseTestAccess::population(alg);
}
/**
 * @brief Whether an individual is a parent of the evolutionary algorithm that submitted it
 * @param item The individual, evaluated in this process @return true if it is
 */
[[nodiscard]] inline bool isParent(const Geneva::Genome::GGenome &item) {
    auto const *const traits =
        dynamic_cast<const Geneva::OptimizationAlgorithms::GParentChildPersonalityTraits *>(
            item.scratch().personalityRef().get()
        );
    return traits != nullptr && traits->isParent();
}
} /* namespace Gem::Tests */
