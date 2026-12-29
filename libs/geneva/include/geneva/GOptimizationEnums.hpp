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
#include <cmath>
#include <istream>
#include <limits>
#include <ostream>
#include <string>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonEnums.hpp"

namespace Gem::Geneva {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Indicates whether an individual should be maximized or minimized
 */
enum class MaxMode : Gem::Common::ENUMBASETYPE {
    MINIMIZE = 0,
    MAXIMIZE = 1
};

/** @brief The names of the directions of an optimization, as a configuration file holds them */
constexpr auto gem_enum_names(MaxMode) {
    return std::to_array<std::pair<MaxMode, std::string_view>>(
        {{MaxMode::MINIMIZE, "MINIMIZE"}, {MaxMode::MAXIMIZE, "MAXIMIZE"}}
    );
}

/******************************************************************************/
/**
 * The default number of individuals to be monitored by GFitnessMonitor
 */
inline constexpr std::size_t DEFAULT_N_MONITOR_INDS = 1;

/******************************************************************************/
/**
 * Which parameters of a genome a call that reads or writes values selects: all of them (the default of
 * every such call), those the algorithms adapt, or those fixed at their start value with the builder's
 * GParameterHandleT::fixed().
 */
enum class ActivityMode : Gem::Common::ENUMBASETYPE {
    ALL = 0,     ///< every parameter
    ADAPTED = 1, ///< the parameters the algorithms adapt
    FIXED = 2    ///< the parameters fixed with GParameterHandleT::fixed()
};

constexpr auto gem_enum_names(ActivityMode) {
    return std::to_array<std::pair<ActivityMode, std::string_view>>(
        {{ActivityMode::ALL, "ALL"},
         {ActivityMode::ADAPTED, "ADAPTED"},
         {ActivityMode::FIXED, "FIXED"}}
    );
}

/******************************************************************************/
/**
 * The number of individuals to be recorded in each iteration
 */
inline constexpr std::size_t DEFAULT_N_RECORD_BEST_INDIVIDUALS = 10;

/******************************************************************************/
// The number of threads for parallelization with threads is the setting n_threads of the thread-pool
// consumer (GStdThreadConsumerConfig in courtier/consumers/GStdThreadConsumerConfig.hpp); 0 stands for
// as many threads as the hardware threads assigned to the process.

/******************************************************************************/
/**
 * The name of a termination file
 */

/******************************************************************************/
/**
 * The default offset for a new optimization run
 */
inline constexpr std::uint32_t DEFAULT_OFFSET = 0;

/******************************************************************************/

/**
 * The default maximum number of iterations without improvement for parameter
 * scans. As the algorithm has been instructed to scan an entire range, the
 * value is set to 0 (i.e. it is disabled).
 */
inline constexpr std::uint32_t DEFAULT_MAX_PAR_SCAN_STALL_IT = 0;

/**
 * The number of points a parameter scan without a specification of its own evaluates when it draws
 * them (its setting scan_mode RANDOM or AROUND_START); each point draws every parameter anew.
 */
inline constexpr std::size_t DEFAULT_PAR_SCAN_POINTS = 10000;

/******************************************************************************/
/**
 * How GConstraintCombiner combines the violations of several constraints
 */
enum class ConstraintCombinerPolicy : Gem::Common::ENUMBASETYPE {
    MULTIPLY_INVALID =
        0 // Multiplies all invalid checks (i.e. return values > 1) or returns 0, if all checks are valid
        ,
    ADD_INVALID = 1 // Adds all invalid checks or returns 0, if all checks are valid
};

/** @brief The names of the ways several violated constraints combine, as a configuration file holds them */
constexpr auto gem_enum_names(ConstraintCombinerPolicy) {
    return std::to_array<std::pair<ConstraintCombinerPolicy, std::string_view>>(
        {{ConstraintCombinerPolicy::MULTIPLY_INVALID, "MULTIPLY_INVALID"},
         {ConstraintCombinerPolicy::ADD_INVALID, "ADD_INVALID"}}
    );
}

/******************************************************************************/
/**
 * Selection of policy for evaluation
 */
enum class EvaluationPolicy : Gem::Common::ENUMBASETYPE {
    SIMPLE = 0 // Run evaluation function even for invalid parameter sets
        ,
    WORST_CASE_FOR_INVALID =
        1 // Assign the worst possible value to invalid individuals, evaluate valid solutions as usual
        ,
    SIGMOID =
        2 // Assign the invalidity times the sigmoid barrier to invalid solutions, apply a sigmoid function to valid evaluations
};

/**
 * @brief The names of the evaluation policies, as an individual's JSON report carries them
 */
constexpr auto gem_enum_names(EvaluationPolicy) {
    return std::to_array<std::pair<EvaluationPolicy, std::string_view>>(
        {{EvaluationPolicy::SIMPLE, "SIMPLE"},
         {EvaluationPolicy::WORST_CASE_FOR_INVALID, "WORST_CASE_FOR_INVALID"},
         {EvaluationPolicy::SIGMOID, "SIGMOID"}}
    );
}

// * Note that this might be accompanied by assistance from the optimization algorithm

/******************************************************************************/
namespace OptimizationAlgorithms {

/**
 * How an algorithm with parents chooses the parent of a child that is a copy of one parent (a
 * cross-over child has its own rule: the best parent and another one):
 * - RANDOM (the default) draws it from all parents, each equally likely
 * - BY_RANK draws it by its rank: the better the rank, the more likely; the distance of the
 *   fitness values has no influence
 */
enum class ParentChoice : Gem::Common::ENUMBASETYPE {
    RANDOM = 1,
    BY_RANK = 2
};

/** @brief The names of the parent choices, as a configuration file holds them */
constexpr auto gem_enum_names(ParentChoice) {
    return std::to_array<std::pair<ParentChoice, std::string_view>>(
        {{ParentChoice::RANDOM, "RANDOM"}, {ParentChoice::BY_RANK, "BY_RANK"}}
    );
}

} /* namespace OptimizationAlgorithms */

/******************************************************************************/
/**
 * When a monitor is called (GMonitorBase::observe_())
 */
enum class InfoMode : Gem::Common::ENUMBASETYPE {
    INIT = 0,      ///< at the start of an algorithm
    ITERATION = 1, ///< after a reported iteration (setting report_interval)
    END = 2        ///< at the end of an algorithm
};

constexpr auto gem_enum_names(InfoMode) {
    return std::to_array<std::pair<InfoMode, std::string_view>>(
        {{InfoMode::INIT, "INIT"}, {InfoMode::ITERATION, "ITERATION"}, {InfoMode::END, "END"}}
    );
}

/******************************************************************************/
namespace OptimizationAlgorithms {

/**
 * The selection mode in EA populations. MU_PLUS_NU_SINGLE means that new parents are selected from old
 * parents and their children. MU_COMMA_NU_SINGLE means that new parents are selected from children only.
 * MU_COMMA_NU_KEEP_BEST_SINGLE means that the best parent of the last generation will also become a new parent
 * (unless a child at least as good was found). All other parents are selected from children only.
 * Of a parent and a child of equal fitness the child survives, in this mode and in MU_PLUS_NU_SINGLE.
 * METROPOLIS_SINGLE pairs the i-th parent with the i-th best child, which replaces it if it is at least as
 * good, and otherwise with the Metropolis probability exp(-delta / T) at a temperature T that falls by a
 * constant factor per iteration.
 */
enum class SortingMode : Gem::Common::ENUMBASETYPE {
    MU_PLUS_NU_SINGLE = 0,
    MU_COMMA_NU_SINGLE = 1,
    MU_COMMA_NU_KEEP_BEST_SINGLE = 2,
    MU_PLUS_NU_PARETO = 3,
    MU_COMMA_NU_PARETO = 4,
    METROPOLIS_SINGLE = 5
};

/**
 * @brief The names of the sorting modes, as a configuration file holds them
 */
constexpr auto gem_enum_names(SortingMode) {
    return std::to_array<std::pair<SortingMode, std::string_view>>(
        {{SortingMode::MU_PLUS_NU_SINGLE, "MU_PLUS_NU_SINGLE"},
         {SortingMode::MU_COMMA_NU_SINGLE, "MU_COMMA_NU_SINGLE"},
         {SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE, "MU_COMMA_NU_KEEP_BEST_SINGLE"},
         {SortingMode::MU_PLUS_NU_PARETO, "MU_PLUS_NU_PARETO"},
         {SortingMode::MU_COMMA_NU_PARETO, "MU_COMMA_NU_PARETO"},
         {SortingMode::METROPOLIS_SINGLE, "METROPOLIS_SINGLE"}}
    );
}

} /* namespace OptimizationAlgorithms */

/******************************************************************************/

inline constexpr double DEFAULT_SIGMA_SIGMA =
    0.2; ///< Default width of the gaussian used for sigma adaption
inline constexpr std::uint32_t DEFAULT_SIGMA_ADAPTION_INTERVAL =
    1; ///< Sigma adapts itself at every that many changed values of a group

/******************************************************************************/
// Adaption modes

enum class AdaptionMode : Gem::Common::ENUMBASETYPE {
    ALWAYS = 0,
    WITH_PROBABILITY = 1,
    NEVER = 2
};

/** @brief The names of the adaption modes, as an adaption file holds them */
constexpr auto gem_enum_names(AdaptionMode) {
    return std::to_array<std::pair<AdaptionMode, std::string_view>>(
        {{AdaptionMode::ALWAYS, "ALWAYS"},
         {AdaptionMode::WITH_PROBABILITY, "WITH_PROBABILITY"},
         {AdaptionMode::NEVER, "NEVER"}}
    );
}

/******************************************************************************/

inline constexpr std::size_t DEFAULT_N_NEIGHBORHOODS =
    5; ///< The default number of neighborhoods in swarm algorithms

/******************************************************************************/
namespace OptimizationAlgorithms {

/**
 * Specifies different update rules in swarms
 */
enum class UpdateRule : Gem::Common::ENUMBASETYPE {
    LINEAR = 0,
    CLASSIC = 1
};

/** @brief The names of the swarm update rules, as a configuration file holds them */
constexpr auto gem_enum_names(UpdateRule) {
    return std::to_array<std::pair<UpdateRule, std::string_view>>(
        {{UpdateRule::LINEAR, "LINEAR"}, {UpdateRule::CLASSIC, "CLASSIC"}}
    );
}

} /* namespace OptimizationAlgorithms */

/******************************************************************************/

const OptimizationAlgorithms::UpdateRule DEFAULT_UPDATE_RULE =
    OptimizationAlgorithms::UpdateRule::CLASSIC; ///< The default update rule in swarms

/******************************************************************************/

// Re-export the shared numeric enum stream operators (see GCommonEnums.hpp) into
// Gem::Geneva, so that argument-dependent lookup finds them for the optimization
// enums above (and for enums of individuals living in this namespace).
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/

} /* namespace Gem::Geneva */
