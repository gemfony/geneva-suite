/**
 * @file GAlgorithmBenchmarkRunner.hpp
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

#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// Geneva headers
#include "common/GCommonEnums.hpp"
#include "common/GLogger.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "geneva/oa/GSwarmAlgorithmPersonalityTraits.hpp"

// Local headers
#include "GBenchmarkRunResult.hpp"

namespace Gem::Geneva::Benchmarks {

/******************************************************************************/
/**
 * @brief Configuration for one algorithm entry in the benchmark.
 */
struct AlgorithmEntry {
    std::string tag;         ///< Free label, e.g. "ea_pop100"
    std::string mnemonic;    ///< Algorithm type: "ea", "gsa", "swarm", "gd", or "cgd"
    std::string config_file; ///< Path to algorithm-specific JSON config
};

/******************************************************************************/
/**
 * @brief Top-level configuration for GAlgorithmBenchmarkRunner.
 */
struct BenchmarkConfig {
    std::string function_name{"PARABOLA"}; ///< GFunctionIndividual demo function name
    std::uint32_t n_dimensions{10};        ///< Parameter dimension
    std::size_t n_runs{30};                ///< Runs per algorithm entry
    std::string individual_config_file{Individuals::GFunctionIndividualFactory().configFile()};
    std::string output_dir{"."};            ///< Directory for output CSV files
    std::vector<AlgorithmEntry> algorithms; ///< Algorithm entries to benchmark
};

/******************************************************************************/
/**
 * @brief Runs sequential multi-algorithm benchmarks using a pre-enrolled consumer.
 *
 * The caller is responsible for:
 *   1. Creating a GGenevaInitializer (must outlive this runner).
 *   2. Registering the process consumer (GConsumerRegistryT::setConsumer) before calling run().
 *
 * The batch consumer (Gem::Courtier::Batch::GBatchConsumerT, the same one example cuda-worker uses) is
 * created and registered as the process consumer by the caller; each algorithm submits through it
 * automatically. The runner itself is pure C++ and free of any CUDA build-time dependency (the
 * kernel is runtime-compiled by the consumer's backend).
 *
 * For each algorithm entry and each run, the algorithm is created fresh via the
 * appropriate factory, a GFunctionIndividual is added, and optimize() is called.
 * The result of a run is read from the algorithm after optimize() has returned, so it does not
 * depend on the algorithm's report_interval (which also decides whether its monitors are called).
 */
class GAlgorithmBenchmarkRunner {
public:
    /**
     * @brief Constructs the runner. The batch consumer must already be registered as the process
     * consumer (GConsumerRegistryT::setConsumer) before run() is called; each algorithm submits
     * through it automatically.
     */
    explicit GAlgorithmBenchmarkRunner(BenchmarkConfig cfg);

    /**
     * @brief Runs the full benchmark and returns aggregated results per tag.
     * Prints per-run progress to stdout.
     */
    std::vector<GAlgorithmBenchmarkResult> run();

    /**
     * @brief Materializes every configuration this benchmark owns without running it.
     *
     * Touches the individual configuration and each configured algorithm's configuration exactly as
     * run() would (via GFunctionIndividual::readConfig and makeAlgorithm), so that with GParserBuilder
     * in update-in-place mode they are created-if-absent and rewritten in canonical form. Used by the
     * --update_configs path; no consumer / device is required.
     */
    void emitConfigs();

private:
    [[nodiscard]] GBenchmarkRunResult runOne(
        const AlgorithmEntry &entry,
        std::uint32_t run_idx,
        const Individuals::GFunctionIndividual::Config &ind_cfg
    ) const;

    static std::unique_ptr<OA::GOptimizationAlgorithmBase>
    makeAlgorithm(const AlgorithmEntry &entry);

    static TerminationReason terminationReason(OA::GOptimizationAlgorithmBase const &algorithm);

    static GAlgorithmBenchmarkResult aggregate(
        const std::string &tag,
        const std::string &func_name,
        std::uint32_t n_dims,
        const std::vector<GBenchmarkRunResult> &runs
    );

    BenchmarkConfig cfg_;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Benchmarks */
