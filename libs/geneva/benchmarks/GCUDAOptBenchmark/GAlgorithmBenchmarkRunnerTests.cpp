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

// The check of the benchmark runner's result: a run reports the state its algorithm ended in, also
// when the algorithm's settings switch its reports (and with them its monitors) off. It runs on the
// process's default consumer, the local threads; no GPU is needed. The case tagged [gpu] compares the
// kernel with the function on the CPU and is registered only where the host has a device.

#include <catch2/catch_test_macros.hpp>

// Standard header files go here
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "common/GSettings.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"
#include "courtier/batch/GCUDABackendT.hpp"
#include "geneva/individuals/GBenchmarkFunctions.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

#include "GAlgorithmBenchmarkRunner.hpp"
#include "GFunctionGPUMarshaller.hpp" // of the example function-gpu

// Guards against every run being reported with fitness 0, iteration 0 and an unknown reason
// when the algorithm's report_interval is 0.
TEST_CASE(
    "GAlgorithmBenchmarkRunner: a run without reports is reported with its final state",
    "[benchmark]"
) {
    constexpr std::uint32_t N_ITERATIONS = 3;
    Gem::Geneva::OA::GSwarmAlgorithmSettings settings;
    settings.max_iterations = N_ITERATIONS;
    settings.max_stall_iterations = 0;
    settings.report_interval = 0;
    std::filesystem::path const file = "config/runner-test-swarm.json";
    std::filesystem::create_directories(file.parent_path());
    std::filesystem::remove(file); // writeSettings() does not overwrite
    Gem::Common::writeSettings(file, settings);

    Gem::Geneva::Benchmarks::BenchmarkConfig config;
    config.n_dimensions = 2;
    config.n_runs = 1;
    config.algorithms = {{.tag = "swarm", .mnemonic = "swarm", .config_file = file.string()}};

    auto const results = Gem::Geneva::Benchmarks::GAlgorithmBenchmarkRunner(config).run();
    REQUIRE(results.size() == 1);
    REQUIRE(results.front().raw_runs.size() == 1);
    auto const &run = results.front().raw_runs.front();
    CHECK(run.iterations_consumed == N_ITERATIONS);
    CHECK(run.termination_reason == Gem::Geneva::Benchmarks::TerminationReason::MAX_ITERATIONS);
    // The parabola is 0 only at the origin, which a random start of a short run does not hit
    CHECK(run.final_fitness > 0.);
}

// The kernel repeats the formulas of GBenchmarkFunctions.hpp. Guards against a function that one of
// the two lacks: the kernel would answer 0 for it, which looks like a perfect result.
TEST_CASE(
    "The kernel gives the CPU's value of every function and an error for an unknown one",
    "[gpu]"
) {
    namespace Batch = Gem::Courtier::Batch;
    using namespace Gem::Geneva;
    using Individuals::SolverFunction;
    std::filesystem::path const file = "config/kernel-test-GCUDABackend.json";
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file) << R"({ "kernel_path": { "value": ")" << GEM_FUNCTION_KERNEL << R"(" } })";
    Batch::GBatchConsumerT<Genome::GGenome, double> consumer(
        std::make_shared<FunctionGPU::GFunctionGPUMarshaller>(),
        std::make_unique<Batch::GCUDABackendT<double>>(file)
    );

    Individuals::GFunctionIndividualFactory factory("config/kernel-test-GFunctionIndividual.json");
    auto const evaluated = [&](SolverFunction function) {
        std::vector<std::unique_ptr<Genome::GGenome>> batch;
        for(double const x : {0.3, -1.7, 2.9}) {
            auto const ind = factory.get_as<Individuals::GFunctionIndividual>();
            ind->setDemoFunction(function);
            std::vector<double> values(ind->countParameters<double>(), x);
            values.front() = 0.5;
            ind->setParameterValues<double>(values);
            batch.push_back(ind->clone());
        }
        (void)consumer.processBatch(
            std::span<std::unique_ptr<Genome::GGenome>>(batch),
            Gem::Courtier::GSubmissionPolicy::allValues()
        );
        return batch;
    };
    for(auto const function : Gem::Common::Detail::enum_values_v<SolverFunction>) {
        CAPTURE(Gem::Common::enumName(function));
        for(auto const &ind : evaluated(function)) {
            REQUIRE(ind->is_processed());
            auto const x = ind->parameterValues<double>();
            double const cpu =
                Benchmarks::eval(static_cast<int>(function), x.data(), static_cast<int>(x.size()));
            CHECK(std::abs(ind->rawFitness(0) - cpu) <= 1e-9 * std::max(1., std::abs(cpu)));
        }
    }
    for(auto const &ind : evaluated(static_cast<SolverFunction>(99))) {
        CHECK(ind->has_errors());
    }
}
