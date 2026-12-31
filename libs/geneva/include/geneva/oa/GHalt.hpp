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
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "geneva/interface/GRateableI.hpp" // Fitness

namespace Gem::Geneva::OptimizationAlgorithms {

class GHaltCriterion;
class GOptimizationAlgorithmBase;

/******************************************************************************/
/**
 * @brief What ends: the action of a halt criterion (Halt), and what the setting on_unresolved asks for when an
 * algorithm cannot go on with a submission, because one that needs every value has a slot without a result
 * after its retries and copies, or because nothing of a submission could be evaluated at all. The
 * values rise with what ends: of several halts the one with the larger action counts
 */
enum class HaltAction : Gem::Common::ENUMBASETYPE {
    END_ALGORITHM = 0, ///< The algorithm ends and hands its best on (to the next of a chain)
    /**
     * The whole run ends. With on_unresolved optimize() throws with what was observed; a halt criterion is a
     * regular end
     */
    END_RUN = 1
};

/** @brief The names of the actions, as a configuration file holds them */
constexpr auto gem_enum_names(HaltAction) {
    return std::to_array<std::pair<HaltAction, std::string_view>>(
        {{HaltAction::END_ALGORITHM, "END_ALGORITHM"}, {HaltAction::END_RUN, "END_RUN"}}
    );
}

/******************************************************************************/
/**
 * @brief What a halt says about the search, for a reader or a statistic. It steers one thing: after a
 * STANDSTILL alone an algorithm with restarts begins a new attempt
 */
enum class HaltKind : Gem::Common::ENUMBASETYPE {
    /// The search gets no further; a new one from another start may (the settings restarts)
    STANDSTILL = 0,
    LIMIT = 1,        ///< A limit cut the search off
    GOAL_REACHED = 2, ///< A value as good as asked for was found
    STOPPED = 3,      ///< The user stopped the run, by a signal, a call or the termination file
    WORK_DONE = 4     ///< The algorithm has done all it had to do (a scan, an error estimate)
};

/** @brief The names of the kinds */
constexpr auto gem_enum_names(HaltKind) {
    return std::to_array<std::pair<HaltKind, std::string_view>>(
        {{HaltKind::STANDSTILL, "STANDSTILL"},
         {HaltKind::LIMIT, "LIMIT"},
         {HaltKind::GOAL_REACHED, "GOAL_REACHED"},
         {HaltKind::STOPPED, "STOPPED"},
         {HaltKind::WORK_DONE, "WORK_DONE"}}
    );
}

/******************************************************************************/
/**
 * @brief What a halt criterion gives when it is reached: what is to end, what that says about the search, the
 * name of the criterion, and why() with the numbers of the case. It is a value of its own beside
 * the criterion: a criterion of the whole run can halt several algorithms, and each keeps its own
 * halt
 */
struct Halt {
    HaltAction action = HaltAction::END_ALGORITHM; ///< What ends
    HaltKind kind = HaltKind::LIMIT;               ///< What it says about the search
    std::string name; ///< The name of the criterion; of a setting's limit its key ("max_duration")
    std::string reason; ///< The text of why()
    /**
     * The criterion it comes from, whose type a program can ask for (dynamic_cast); also for a
     * limit of the settings. Empty for a stop request and the termination file
     */
    std::shared_ptr<GHaltCriterion const> criterion;

    /** @brief Why the run halted, with the numbers of the case, as the log says it @return The text */
    [[nodiscard]] const std::string &why() const noexcept {
        return reason;
    }
};

/******************************************************************************/
/**
 * @brief The whole run so far, through all algorithms of a chain; an algorithm that runs alone is
 * the whole run
 */
struct RunStatus {
    std::uint32_t iterations = 0;            ///< The iterations that ran
    std::uint64_t evaluations = 0;           ///< The evaluations requested
    std::chrono::duration<double> elapsed{}; ///< The time since the start of this job's run
    /**
     * The fitness of the best individual of the run, which getBestGlobalIndividual() would return
     * if the run ended now; it may have been given to the run evaluated
     */
    Fitness best;
    std::size_t position = 0; ///< The position of the running algorithm in the chain (from 0)
    bool has_next = false;    ///< Whether another algorithm follows
    /**
     * The halt of the last algorithm before it that ran; not set for the first one and after an
     * early end
     */
    std::optional<Halt> previous_halt;
};

/******************************************************************************/
/**
 * @brief One attempt of an algorithm: its search from one start until it halts. A run without restarts
 * (the setting restarts.max_restarts) is one attempt
 */
struct Attempt {
    std::uint32_t number = 1;        ///< Its number in the run, from 1
    std::uint32_t iterations = 0;    ///< The iterations it ran
    std::uint64_t evaluations = 0;   ///< The evaluations it requested
    std::size_t population_size = 0; ///< The nominal size of its population
    Fitness best;                    ///< The best fitness it found itself
    std::optional<Halt> halt;        ///< Why it ended; not set while it runs and after an early end
};

/******************************************************************************/
/**
 * @brief What a halt criterion of a program (GHaltCriterion) sees, read only and valid during its
 * call. The algorithm says the rest about its own search: iteration(), stallCounter(),
 * nEvaluations(), bestGlobalFitness(), settings()
 */
struct HaltContext {
    GOptimizationAlgorithmBase const &algorithm; ///< The algorithm that runs
    std::chrono::duration<double> elapsed{}; ///< The time since its start, as max_duration counts
    /**
     * The evaluations its next iteration requests at most, as max_evaluations looks ahead; not set
     * for an algorithm that cannot say
     */
    std::optional<std::uint64_t> next_evaluations;
    Attempt attempt; ///< The running attempt of the algorithm
    RunStatus run;   ///< The whole run
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
