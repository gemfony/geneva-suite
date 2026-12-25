/**
 * @file GAlgorithmBenchmarkRunner.cpp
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

#include "GAlgorithmBenchmarkRunner.hpp"

#include <algorithm>
#include <iostream>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GStopwatch.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GParentChildAlgorithm.hpp"

namespace Gem::Geneva::Benchmarks {

namespace {

/******************************************************************************/
/**
 * @brief Maps a benchmark-function name (e.g. "PARABOLA", "ackley_canonical") to the corresponding
 * GFunctionIndividual demo function. The names are SolverFunction's names (its gem_enum_names(): the
 * identifiers, and the Gem::Geneva::Benchmarks::FUNC_* ids, 0..14), spelled exactly as in C++, as
 * every enumerator a configuration file names. A plain integer id is also accepted. An unrecognised
 * value is a fatal config error.
 */
Individuals::SolverFunction parseBenchmarkFunction(const std::string &name) {
    if(const auto function = Gem::Common::enumFromName<Individuals::SolverFunction>(name)) {
        return *function;
    }
    // Integer fallback: accept the numbers of the functions as well.
    std::istringstream number(name);
    Individuals::SolverFunction function{};
    if(number >> function && number.peek() == std::char_traits<char>::eof()) {
        return function;
    }
    throw std::invalid_argument(
        "GAlgorithmBenchmarkRunner: unknown benchmarkFunction '" + name + "'"
    );
}

/******************************************************************************/
/**
 * @brief Reads the individual's settings from its configuration file; a missing file is written
 * with the defaults first. The file also holds the base GGenome options, which buildConfigured()
 * reads; they are bound here as well, so that they are not unknown keys of this read.
 */
Individuals::GFunctionIndividual::Config readIndividualConfig(std::string const &config_file) {
    Individuals::GFunctionIndividual::Config config;
    Gem::Common::GParserBuilder gpb;
    Gem::Common::registerFileSettings(gpb, config);
    Individuals::GFunctionIndividual base_options;
    base_options.addConfigurationOptions(gpb);
    gpb.parseConfigFile(config_file);
    return config;
}

} // namespace

/******************************************************************************/

GAlgorithmBenchmarkRunner::GAlgorithmBenchmarkRunner(BenchmarkConfig cfg)
  : cfg_(std::move(cfg)) {
}

/******************************************************************************/
/**
 * @brief Runs the full benchmark over all algorithm entries.
 *
 * Assumes GGenevaInitializer has been created and a consumer has been enrolled
 * with GConsumerRegistryT::setConsumer() by the caller before this is invoked.
 */
std::vector<GAlgorithmBenchmarkResult> GAlgorithmBenchmarkRunner::run() {
    GEM_LOGGER << "GAlgorithmBenchmarkRunner: starting benchmark." << '\n'
               << "  function=" << cfg_.function_name << "  dims=" << cfg_.n_dimensions
               << "  nRuns=" << cfg_.n_runs << '\n'
               << GEM_LOGGING;

    // Individual configuration (shared across all runs). GFunctionIndividual is a flat individual driven
    // by the generic GIndividualFactoryT; this benchmark needs a specific genome DIMENSION, so it builds
    // individuals directly through the static hooks rather than through the factory (whose par_dim is fixed
    // by the config file).
    Individuals::GFunctionIndividual::Config ind_cfg =
        readIndividualConfig(cfg_.individual_config_file);
    ind_cfg.par_dim = cfg_.n_dimensions;

    std::vector<GAlgorithmBenchmarkResult> all_results;
    all_results.reserve(cfg_.algorithms.size());

    for(const auto &entry : cfg_.algorithms) {
        std::vector<GBenchmarkRunResult> raw_runs;
        raw_runs.reserve(cfg_.n_runs);

        GEM_LOGGER << "--- Algorithm: " << entry.tag << " (" << entry.mnemonic << ") ---" << '\n'
                   << GEM_LOGGING;

        for(std::uint32_t r = 0; r < static_cast<std::uint32_t>(cfg_.n_runs); ++r) {
            auto result = runOne(entry, r, ind_cfg);
            std::cout << "  run " << r << "  fitness=" << result.final_fitness
                      << "  iter=" << result.iterations_consumed
                      << "  t=" << result.wall_time_seconds << "s"
                      << "  reason=" << Gem::Common::enumName(result.termination_reason) << '\n';
            raw_runs.push_back(std::move(result));
        }

        all_results.push_back(
            aggregate(entry.tag, cfg_.function_name, cfg_.n_dimensions, raw_runs)
        );
    }

    return all_results;
}

/******************************************************************************/
/**
 * @brief Materializes every configuration this benchmark owns without running it.
 */
void GAlgorithmBenchmarkRunner::emitConfigs() {
    // The shared individual configuration (create-if-absent / rewritten in update-in-place mode).
    (void)readIndividualConfig(cfg_.individual_config_file);

    // Each configured algorithm's configuration, materialized by constructing its factory -- the same
    // call runOne() makes, minus the optimization run.
    for(const auto &entry : cfg_.algorithms) {
        (void)makeAlgorithm(entry);
    }
}

/******************************************************************************/
/**
 * @brief Runs a single optimization and records the result.
 */
GBenchmarkRunResult GAlgorithmBenchmarkRunner::runOne(
    const AlgorithmEntry &entry,
    std::uint32_t run_idx,
    const Individuals::GFunctionIndividual::Config &ind_cfg
) const {
    // Create algorithm from factory + config file
    auto alg = makeAlgorithm(entry);

    // The algorithm submits its populations through the process consumer (the batch consumer the
    // caller registered before run()).

    // Build a fresh individual fully configured the way the factory's get_as<>() would be (base options
    // from the config file), with the benchmark's genome dimension, then set its demo function.
    // benchmarkFunction overrides whatever GFunctionIndividual.json specifies;
    // an unrecognised name is a fatal config error, not a silent fallback.
    auto const ind =
        Individuals::GFunctionIndividual::buildConfigured(ind_cfg, cfg_.individual_config_file);
    ind->setDemoFunction(parseBenchmarkFunction(cfg_.function_name));
    alg->push_back(ind->clone());

    // The genome carries only structure; an adapting algorithm (the EA) takes the adaption file
    // shipped for GFunctionIndividual, which the build places beside the program. The other
    // algorithms adapt nothing.
    if(auto *const par_child = dynamic_cast<OA::GParentChildAlgorithm *>(alg.get())) {
        par_child->setAdaptionRules(
            std::make_shared<const OA::GAdaptionRules>("GFunctionIndividual.json")
        );
    }

    // Time the optimization
    const Gem::Common::GStopwatch stopwatch;
    alg->optimize();
    const double wall_time_seconds = stopwatch.elapsedSeconds();

    GBenchmarkRunResult result;
    result.algorithm_tag = entry.tag;
    result.function_name = cfg_.function_name;
    result.n_dimensions = cfg_.n_dimensions;
    result.run_index = run_idx;
    // The final state is read from the finished algorithm: a monitor would see it only when the
    // algorithm's report_interval is not 0
    result.final_fitness = alg->bestGlobalFitness().raw;
    result.iterations_consumed = alg->iteration();
    result.wall_time_seconds = wall_time_seconds;
    result.termination_reason = terminationReason(*alg);
    result.target_reached = (result.termination_reason == TerminationReason::QUALITY_THRESHOLD);
    return result;
}

/******************************************************************************/
/**
 * @brief Tells why a finished run ended, from the public state of its algorithm.
 *
 * The stall criterion is active when max_stall_iterations is not 0, and the run halts as soon as the
 * stall counter reaches it. A run with a quality threshold that ended before its iteration limit
 * reached the threshold; every other run is counted as ended by its iteration limit.
 *
 * @param algorithm The algorithm after optimize() has returned
 * @return The reason the run ended
 */
TerminationReason
GAlgorithmBenchmarkRunner::terminationReason(OA::GOptimizationAlgorithmBase const &algorithm) {
    auto const &settings = algorithm.settings();
    if(settings.max_stall_iterations != 0u &&
       algorithm.stallCounter() >= settings.max_stall_iterations) {
        return TerminationReason::STALL_THRESHOLD;
    }
    if(settings.quality_threshold.has_value() && algorithm.iteration() < settings.max_iterations) {
        return TerminationReason::QUALITY_THRESHOLD;
    }
    return TerminationReason::MAX_ITERATIONS;
}

/******************************************************************************/
/**
 * @brief Creates an optimization algorithm via the appropriate factory.
 *
 * The algorithm is configured entirely from the JSON config file specified
 * in the AlgorithmEntry. The algorithm submits through the process consumer
 * registered via GConsumerRegistryT::setConsumer().
 */
std::unique_ptr<OA::GOptimizationAlgorithmBase>
GAlgorithmBenchmarkRunner::makeAlgorithm(const AlgorithmEntry &entry) {
    if(entry.mnemonic == "ea") {
        return OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>(entry.config_file)
            .get<OA::GOptimizationAlgorithmBase>();
    }
    if(entry.mnemonic == "gsa") {
        return OA::GOptimizationAlgorithmFactoryT<OA::GGeneralizedSimulatedAnnealing>(
                   entry.config_file
        )
            .get<OA::GOptimizationAlgorithmBase>();
    }
    if(entry.mnemonic == "swarm") {
        return OA::GOptimizationAlgorithmFactoryT<OA::GSwarmAlgorithm>(entry.config_file)
            .get<OA::GOptimizationAlgorithmBase>();
    }
    if(entry.mnemonic == "gd" || entry.mnemonic == "cgd") {
        // The tag "gd" selects the steepest-descent mode of the conjugate gradient descent: produce
        // a CGD and, for "gd", force steepest descent.
        auto p =
            OA::GOptimizationAlgorithmFactoryT<OA::GConjugateGradientDescent>(entry.config_file)
                .get<OA::GOptimizationAlgorithmBase>();
        if(entry.mnemonic == "gd") {
            if(auto *cgd = dynamic_cast<OA::GConjugateGradientDescent *>(p.get())) {
                cgd->settings().gradient_method = OA::GradientMethod::STEEPEST_DESCENT;
            }
        }
        return p;
    }
    throw std::invalid_argument(
        "GAlgorithmBenchmarkRunner::makeAlgorithm: unknown mnemonic '" + entry.mnemonic + "'"
    );
}

/******************************************************************************/
/**
 * @brief Aggregates per-run results using standardDeviation<double>.
 */
GAlgorithmBenchmarkResult GAlgorithmBenchmarkRunner::aggregate(
    const std::string &tag,
    const std::string &func_name,
    std::uint32_t n_dims,
    const std::vector<GBenchmarkRunResult> &runs
) {
    GAlgorithmBenchmarkResult agg;
    agg.algorithm_tag = tag;
    agg.function_name = func_name;
    agg.n_dimensions = n_dims;
    agg.n_runs = runs.size();
    agg.raw_runs = runs;

    if(runs.empty()) {
        return agg;
    }

    const auto fitness =
        runs | std::views::transform([](const GBenchmarkRunResult &r) { return r.final_fitness; }) |
        std::ranges::to<std::vector<double>>();
    const auto iterations = runs | std::views::transform([](const GBenchmarkRunResult &r) {
                                return static_cast<double>(r.iterations_consumed);
                            }) |
                            std::ranges::to<std::vector<double>>();
    const auto wall_time =
        runs |
        std::views::transform([](const GBenchmarkRunResult &r) { return r.wall_time_seconds; }) |
        std::ranges::to<std::vector<double>>();
    const auto success_count =
        std::ranges::count_if(runs, [](const GBenchmarkRunResult &r) { return r.target_reached; });

    auto [mf, sf] = Gem::Common::standardDeviation(fitness);
    auto [mi, si] = Gem::Common::standardDeviation(iterations);
    auto [mw, sw] = Gem::Common::standardDeviation(wall_time);

    agg.mean_final_fitness = mf;
    agg.sigma_final_fitness = sf;
    agg.mean_iterations = mi;
    agg.sigma_iterations = si;
    agg.mean_wall_time = mw;
    agg.sigma_wall_time = sw;
    agg.success_rate = static_cast<double>(success_count) / static_cast<double>(runs.size());

    return agg;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Benchmarks */
