/**
 * @file GBenchmarkRunResult.hpp
 */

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

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "common/GCommonEnums.hpp"

namespace Gem::Geneva::Benchmarks {

/******************************************************************************/
/**
 * @brief Reason why an optimization run terminated.
 *
 * Maps directly to the three halt criteria available in
 * GOptimizationAlgorithmBase: maximum iterations, stall counter
 * threshold, and quality threshold. Unknown is used when the reason
 * cannot be determined (e.g., if the algorithm object is no longer
 * accessible after the run).
 */
enum class TerminationReason : std::uint8_t {
    MAX_ITERATIONS,    ///< the max_iterations limit reached
    STALL_THRESHOLD,   ///< the max_stall_iterations limit reached without improvement
    QUALITY_THRESHOLD, ///< the quality_threshold target fitness reached
    UNKNOWN
};

} /* namespace Gem::Geneva::Benchmarks */

namespace Gem::Common {
/** @brief The short names of the termination reasons, for CSV output (see enum_names_v) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::Benchmarks::TerminationReason> =
    std::to_array<std::pair<Gem::Geneva::Benchmarks::TerminationReason, std::string_view>>(
        {{Gem::Geneva::Benchmarks::TerminationReason::MAX_ITERATIONS, "max_iter"},
         {Gem::Geneva::Benchmarks::TerminationReason::STALL_THRESHOLD, "stall"},
         {Gem::Geneva::Benchmarks::TerminationReason::QUALITY_THRESHOLD, "target_reached"},
         {Gem::Geneva::Benchmarks::TerminationReason::UNKNOWN, "unknown"}}
    );
} /* namespace Gem::Common */

namespace Gem::Geneva::Benchmarks {

/******************************************************************************/
/**
 * @brief Result data for a single optimization run of one algorithm.
 *
 * Populated by GAlgorithmBenchmarkRunner after each call to alg->optimize().
 * All fields except algorithm_tag and function_name are filled from the
 * optimisation algorithm's post-run state.
 */
struct GBenchmarkRunResult {
    std::string algorithm_tag;     ///< Free label, e.g. "ea_pop100" or "sa_default"
    std::string function_name;     ///< GFunctionIndividual function name, e.g. "PARABOLA"
    std::uint32_t n_dimensions{0}; ///< Parameter dimension used in this run
    std::uint32_t run_index{0};    ///< 0-based index within the N runs for this tag

    double final_fitness{0.0};            ///< Best raw fitness at termination
    std::uint32_t iterations_consumed{0}; ///< Number of iterations executed
    double wall_time_seconds{0.0};        ///< Wall-clock time from optimize() start to end
    TerminationReason termination_reason{TerminationReason::UNKNOWN};
    bool target_reached{false}; ///< true iff termination_reason == QUALITY_THRESHOLD
};

/******************************************************************************/
/**
 * @brief Aggregated results for one algorithm tag over N runs.
 *
 * Computed by GAlgorithmBenchmarkRunner::aggregate() from a
 * vector<GBenchmarkRunResult> using GStandardDeviation<double>.
 *
 * "sigma" fields hold the sample standard deviation (not the standard error
 * of the mean), so that the spread across runs is visible even for small N.
 */
struct GAlgorithmBenchmarkResult {
    std::string algorithm_tag;
    std::string function_name;
    std::uint32_t n_dimensions{0};
    std::size_t n_runs{0};

    double mean_final_fitness{0.0};
    double sigma_final_fitness{0.0};
    double mean_iterations{0.0};
    double sigma_iterations{0.0};
    double mean_wall_time{0.0};
    double sigma_wall_time{0.0};

    /// Fraction of runs that reached the quality threshold (0.0 – 1.0).
    double success_rate{0.0};

    /// Raw per-run data, retained so the result writer can produce raw CSVs.
    std::vector<GBenchmarkRunResult> raw_runs;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Benchmarks */
