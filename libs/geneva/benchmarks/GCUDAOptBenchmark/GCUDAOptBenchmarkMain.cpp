/**
 * @file GCUDAOptBenchmarkMain.cpp
 *
 * Main driver for the GPU-accelerated algorithm comparison benchmark.
 *
 * The whole population of each generation is scored in one bulk, runtime-compiled kernel launch
 * through the unified courtier GPU consumer (Gem::Courtier::GPU::GGPUConsumerT) -- the SAME consumer
 * example cuda-worker uses. No CUDA code is compiled at build time: the kernel
 * (kernels/benchmark_eval.cu via NVRTC) is loaded at run time from config/GGPUConsumer.json. The GPU
 * consumer is device-only (backend cuda); a CPU run uses the individual's own evaluate() via a CPU
 * consumer such as --consumer threads.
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

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "GAlgorithmBenchmarkRunner.hpp"
#include "GBenchmarkGPUMarshaller.hpp"
#include "GBenchmarkResultWriter.hpp"
#include "common/GCommandLineParser.hpp" // registerCLParameter()
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/gpu/GGPUConsumer.hpp"
#include "geneva/GGenevaInitializer.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Benchmarks;

/******************************************************************************/
/**
 * @brief Reads BenchmarkConfig from a JSON config file via Gem::Common::GParserBuilder.
 *
 * The benchmark uses the same configuration facility as the rest of Geneva (Inv 1) rather than a
 * hand-rolled reader: a missing file is created with defaults, and the layout stays consistent with
 * every other Geneva config. The array of algorithm entries is expressed as three equal-length,
 * parallel string vectors (@c algo_tags / @c algo_mnemonics / @c algo_config_files), the @c i-th
 * element of each describing one AlgorithmEntry, since GParserBuilder models homogeneous vectors
 * rather than arrays of heterogeneous records.
 *
 * @param config_file The path to the configuration file to read (created with defaults if absent)
 * @return A populated BenchmarkConfig
 */
static BenchmarkConfig loadConfig(const std::string &config_file) {
    BenchmarkConfig cfg;

    // The three parallel vectors describing the algorithm entries. Their defaults reproduce the
    // canonical ea/sa/swarm comparison, so a freshly created config runs a meaningful benchmark.
    std::vector<std::string> algo_tags{"ea_default", "sa_default", "swarm_default"};
    std::vector<std::string> algo_mnemonics{"ea", "sa", "swarm"};
    std::vector<std::string> algo_config_files{
        "config/GEvolutionaryAlgorithm.json",
        "config/GSimulatedAnnealing.json",
        "config/GSwarmAlgorithm.json"
    };

    Gem::Common::GParserBuilder gpb;

    gpb.registerFileParameter("benchmark_function", cfg.function_name, cfg.function_name)
        << "The GFunctionIndividual demo function to optimize (e.g. PARABOLA)";
    gpb.registerFileParameter("n_runs", cfg.n_runs, cfg.n_runs)
        << "The number of independent runs per algorithm entry";
    gpb.registerFileParameter("n_dimensions", cfg.n_dimensions, cfg.n_dimensions)
        << "The parameter dimension of the optimization problem";
    gpb.registerFileParameter(
        "individual_config",
        cfg.individual_config_file,
        cfg.individual_config_file
    ) << "The path to the GFunctionIndividual configuration file";
    gpb.registerFileParameter("output_dir", cfg.output_dir, cfg.output_dir)
        << "The directory into which the output CSV files are written";
    gpb.registerFileParameter("batch_size", cfg.batch_size, cfg.batch_size)
        << "The GPU consumer batch size (0 = flush by timeout)";
    gpb.registerFileParameter("flush_timeout_ms", cfg.flush_timeout_ms, cfg.flush_timeout_ms)
        << "The GPU consumer flush timeout in milliseconds (used when batch_size == 0)";

    gpb.registerFileParameter("algo_tags", algo_tags, algo_tags)
        << "Free labels for the algorithm entries, one per entry (e.g. ea_pop100)";
    gpb.registerFileParameter("algo_mnemonics", algo_mnemonics, algo_mnemonics)
        << "Algorithm mnemonics, one per entry: ea, sa, swarm, gd or cgd";
    gpb.registerFileParameter("algo_config_files", algo_config_files, algo_config_files)
        << "Algorithm-specific config file paths, one per entry";

    gpb.parseConfigFile(config_file);

    if(algo_tags.size() != algo_mnemonics.size() || algo_tags.size() != algo_config_files.size()) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The algo_tags (" << algo_tags.size() << "), algo_mnemonics ("
            << algo_mnemonics.size() << ") and algo_config_files (" << algo_config_files.size()
            << ") vectors must all have the same length." << '\n'
        );
    }

    cfg.algorithms.clear();
    for(std::size_t i = 0; i < algo_tags.size(); ++i) {
        cfg.algorithms.push_back(
            AlgorithmEntry{
                .tag = algo_tags[i],
                .mnemonic = algo_mnemonics[i],
                .config_file = algo_config_files[i]
            }
        );
    }

    return cfg;
}

/******************************************************************************/

int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string config_file = "config/GCUDAOptBenchmark.json";

    // --update_configs: materialize every config this benchmark owns -- its own config, each configured
    // algorithm's config, the individual config and the GPU consumer config -- from code defaults, then
    // exit without benchmarking. The GPU consumer constructor only loads its config (the backend/kernel
    // are acquired lazily on the first dispatch), so no device is required. Handled before the
    // program-options parser, which would otherwise reject the unregistered switch.
    if(Gem::Common::configEmissionRequested(argc, argv)) {
        Gem::Common::beginConfigEmission();
        Gem::Geneva::GGenevaInitializer const gi;
        BenchmarkConfig const cfg = loadConfig(config_file);
        GAlgorithmBenchmarkRunner(cfg).emitConfigs();
        auto const marshaller = std::make_shared<GBenchmarkGPUMarshaller>();
        // Built only for its constructor, which writes the consumer's configuration
        Gem::Courtier::GPU::GGPUConsumerT<Genome::GGenome> const config_emitter(
            std::string(Gem::Courtier::GPU_CONSUMER_CONFIG_FILE),
            marshaller
        );
        Gem::Common::finishConfigEmission();
        return 0;
    }

    Gem::Common::GParserBuilder options;
    options.registerCLParameter<std::string>(
        "config,c",
        config_file,
        config_file,
        "Path to GCUDAOptBenchmark.json (default: config/GCUDAOptBenchmark.json)"
    );
    if(options.parseCommandLine(argc, argv) == Gem::Common::GCL_HELP_REQUESTED) {
        return 0;
    }

    // A missing config file is created with defaults by GParserBuilder (the Geneva idiom), so there is
    // no need to guard against its absence here.
    BenchmarkConfig cfg;
    try {
        cfg = loadConfig(config_file);
    }
    catch(const std::exception &e) {
        std::cerr << "Failed to parse config '" << config_file << "': " << e.what() << '\n';
        return 1;
    }

    if(cfg.algorithms.empty()) {
        std::cerr << "No algorithm entries in config. Nothing to do." << '\n';
        return 1;
    }

    std::filesystem::create_directories(cfg.output_dir);

    std::cout << "GCUDAOptBenchmark\n"
              << "  function   : " << cfg.function_name << "\n"
              << "  dimensions : " << cfg.n_dimensions << "\n"
              << "  runs/algo  : " << cfg.n_runs << "\n"
              << "  algorithms : " << cfg.algorithms.size() << "\n"
              << "  output dir : " << cfg.output_dir << "\n"
              << '\n';

    // Initialize Geneva — must outlive the runner and all optimization.
    Gem::Geneva::GGenevaInitializer const gi;

    // Build the unified GPU consumer (the SAME GGPUConsumerT example cuda-worker uses) and register
    // it as the process consumer. The whole population is scored in one bulk, runtime-compiled
    // kernel launch; the kernel is selected in config/GGPUConsumer.json (the GPU consumer is
    // device-only).
    auto const marshaller = std::make_shared<GBenchmarkGPUMarshaller>();
    auto const consumer = std::make_shared<Gem::Courtier::GPU::GGPUConsumerT<Genome::GGenome>>(
        std::string(Gem::Courtier::GPU_CONSUMER_CONFIG_FILE),
        marshaller
    );
    Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().setConsumer(consumer);

    GAlgorithmBenchmarkRunner runner(cfg);
    const auto results = runner.run();

    for(const auto &r : results) {
        GBenchmarkResultWriter::writeRawCSV(r, cfg.output_dir);
    }
    GBenchmarkResultWriter::writeSummaryCSV(results, cfg.output_dir);
    GBenchmarkResultWriter::printSummary(results);

    return 0;
}
