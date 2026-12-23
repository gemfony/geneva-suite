/**
 * @file GFunctionGPUMain.cpp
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

/**
 * @file
 * Example function-gpu -- a stock GFunctionIndividual (the standard benchmark-function individual,
 * e.g. the parabola) evaluated on the GPU through courtier's batch consumer and its CUDA backend,
 * selected purely by "--consumer batch" (config/GBatchConsumer.json: "backend": "cuda").
 *
 * It demonstrates the store-based batch path end-to-end for an ORDINARY library individual (not the
 * image-specific example cuda-worker): the problem contributes nothing but a marshaller
 * (GFunctionGPUMarshaller, which derives Gem::Geneva::GGenomeMarshallerT<double> and adds only the
 * function-id problem constant) via registerMarshaller() before the launcher runs, and the launcher
 * builds + selects the generic GBatchConsumerT like any other consumer. The device kernel
 * (kernels/function_eval.cu, named in config/GCUDABackend.json, runtime-compiled by NVRTC) runs the
 * SAME benchmark-function math as
 * GFunctionIndividual::evaluate() (Gem::Geneva::Benchmarks::eval), so a GPU run and a CPU run
 * (--consumer threads) agree. Because the individual is GPU-blind, "--consumer threads" evaluates it on the CPU
 * with no code change.
 *
 * PARITY-CHECK MODE (config key "parity_check_n" in config/GFunctionGPUGeneral.json, default 0 == off):
 * when set to a positive N, the program does NOT optimize. Instead it draws N random individuals from the
 * factory and, for each, compares the CPU reference fitness (the individual's own evaluate()) against the
 * GPU fitness (the CUDA kernel), prints per-item and summary relative errors and a PASS/FAIL verdict, then
 * exits. The scalar is double, so parity is near-exact; a small relative tolerance with a best-of-N
 * criterion (Inv 18) absorbs any reduction-order rounding.
 */

// Standard headers
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iostream>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <vector>

// Geneva headers
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"
#include "courtier/batch/GMarshallerProviderT.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"

// Example-local headers
#include "GFunctionGPUMarshaller.hpp"

using namespace Gem::Geneva;
namespace Batch = Gem::Courtier::Batch;

namespace {

/******************************************************************************/
/**
 * @brief GPU/CPU parity check: cross-checks the CUDA kernel against GFunctionIndividual::evaluate().
 *
 * Draws @p n random individuals from the factory and, for each, evaluates it once on the CPU (its own
 * evaluate(), through the public process() path) and once on the GPU (the device kernel, via a directly
 * built GBatchConsumerT -- the same one the "batch" mnemonic builds). It reports per-item and summary relative
 * errors and a best-of-N PASS/FAIL verdict. Because the benchmark functions are defined in double and the
 * kernel evaluates each item with a single sequential sum (like the CPU), agreement is near-exact.
 *
 * @param n The number of random individuals to cross-check
 * @return EXIT_SUCCESS on parity pass, EXIT_FAILURE otherwise
 */
// Summary statistics over the per-item relative errors: logs min/median/mean/max and the within-tolerance
// fraction, and returns that fraction (which drives the pass/fail decision).
double
reportParitySummary(const std::vector<double> &rel, int n, double rel_tol, double pass_fraction) {
    std::vector<double> sorted = rel;
    std::ranges::sort(sorted);
    const double rel_min = sorted.front();
    const double rel_max = sorted.back();
    const double rel_median = sorted[sorted.size() / 2];
    const double rel_mean = std::accumulate(rel.begin(), rel.end(), 0.0) / static_cast<double>(n);
    const auto within = static_cast<std::size_t>(
        std::count_if(rel.begin(), rel.end(), [&](double r) { return r <= rel_tol; })
    );
    const double within_fraction = static_cast<double>(within) / static_cast<double>(n);

    GEM_LOGGER
        << std::format(
               "Parity relative error over {} items:  min={:.3e}  median={:.3e}  mean={:.3e}  "
               "max={:.3e}",
               n,
               rel_min,
               rel_median,
               rel_mean,
               rel_max
           )
        << '\n'
        << std::format(
               "Within tolerance ({:.1e}):  {}/{} = {:.1f}%  (pass threshold {:.0f}%)",
               rel_tol,
               within,
               n,
               100.0 * within_fraction,
               100.0 * pass_fraction
           )
        << '\n'
        << GEM_LOGGING;

    return within_fraction;
}

int runParityCheck(int n) {
    using Genome::GGenome;

    // Double-precision sequential sums on both sides: a tight relative tolerance suffices, with a best-of-N
    // criterion (Inv 18) so a single reduction-order outlier does not fail the whole check.
    constexpr double REL_TOL = 1.0e-9;
    constexpr double PASS_FRACTION = 0.90;
    constexpr double EPS = 1.0e-12; // floor for the relative-error denominator (near-zero fitness)

    GEM_LOGGER << "function-gpu (GFunctionGPU): PARITY CHECK -- CPU evaluate() vs GPU kernel over "
               << n << " random individuals" << '\n'
               << GEM_LOGGING;

    Individuals::GFunctionIndividualFactory f;

    // Draw n random individuals for the CPU reference and, for each, an independent clone for the GPU so the
    // two paths score IDENTICAL genomes (each process() stores its result on its own item).
    std::vector<std::shared_ptr<Individuals::GFunctionIndividual>> cpu_inds;
    std::vector<std::unique_ptr<GGenome>> gpu_batch;
    cpu_inds.reserve(static_cast<std::size_t>(n));
    gpu_batch.reserve(static_cast<std::size_t>(n));
    for(int i = 0; i < n; ++i) {
        auto ind = f.get_as<Individuals::GFunctionIndividual>();
        ind->randomInit(ActivityMode::ALL); // spread the genome across its range (the factory
                                            // hands back the init value, not a random point)
        gpu_batch.push_back(ind->clone());  // identical-genome copy for the device path
        cpu_inds.push_back(std::move(ind));
    }

    // CPU reference: run each individual's own evaluation through the public process() path (the same
    // channel a CPU consumer uses) and read the stored raw fitness.
    std::vector<double> fitness_cpu(static_cast<std::size_t>(n));
    for(int i = 0; i < n; ++i) {
        cpu_inds[i]->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        cpu_inds[i]->process();
        fitness_cpu[i] = cpu_inds[i]->rawFitness(0);
    }

    // GPU: build the marshaller + consumer directly (the same GBatchConsumerT the "batch" mnemonic
    // builds, with the backend of config/GBatchConsumer.json) and evaluate the whole batch in one bulk
    // launch. Every item must be evaluated.
    auto const consumer = std::make_shared<Batch::GBatchConsumerT<GGenome, double>>(
        std::make_shared<FunctionGPU::GFunctionGPUMarshaller>()
    );
    const Gem::Courtier::GBatchOutcome outcome = consumer->processBatch(
        std::span<std::unique_ptr<GGenome>>(gpu_batch.data(), gpu_batch.size()),
        Gem::Courtier::GSubmissionPolicy::allValues()
    );
    if(outcome.anyUnresolved()) {
        std::cerr << "The GPU batch could not be evaluated in full:\n" << outcome.describe();
        return EXIT_FAILURE;
    }

    std::vector<double> fitness_gpu(static_cast<std::size_t>(n));
    for(int i = 0; i < n; ++i) {
        fitness_gpu[i] = gpu_batch[i]->rawFitness(0);
    }

    // Per-item relative error, plus a per-item report for the first few.
    std::vector<double> rel(static_cast<std::size_t>(n));
    const int n_show = std::min(n, 8);
    for(int i = 0; i < n; ++i) {
        const double denom = std::max(std::abs(fitness_cpu[i]), EPS);
        rel[i] = std::abs(fitness_gpu[i] - fitness_cpu[i]) / denom;
        if(i < n_show) {
            GEM_LOGGER << std::format(
                              "  item {:3d}:  cpu={:.12g}  gpu={:.12g}  rel-err={:.3e}",
                              i,
                              fitness_cpu[i],
                              fitness_gpu[i],
                              rel[i]
                          )
                       << '\n'
                       << GEM_LOGGING;
        }
    }

    // Summary statistics over the relative errors (logs the report, returns the within-tolerance fraction).
    const double within_fraction = reportParitySummary(rel, n, REL_TOL, PASS_FRACTION);

    const bool pass = within_fraction >= PASS_FRACTION;
    GEM_LOGGER << (pass ? "PARITY PASS" : "PARITY FAIL") << '\n' << GEM_LOGGING;

    return pass ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // anonymous namespace

/******************************************************************************/
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1

    // ---- example-specific settings, read from a Geneva config file ----------------------------
    int parity_check_n = 0;

    Gem::Common::GParserBuilder gpb;
    gpb.registerFileParameter<int>(
        "parity_check_n",
        parity_check_n,
        0,
        Gem::Common::VAR_IS_SECONDARY,
        "If > 0: run a GPU/CPU parity check over this many random individuals (CPU evaluate() vs "
        "the CUDA"
        " kernel) and exit, instead of optimizing; 0 == off (normal optimization run)"
    );
    gpb.parseConfigFile("./config/GFunctionGPUGeneral.json");

    // ---- contribute the marshaller; select it with "--consumer batch" ---------------------------
    // Registering BEFORE runOptimization() starts the launcher makes the marshaller known when
    // the consumer is chosen: the launcher builds the generic GBatchConsumerT around this
    // marshaller, with the backend config/GBatchConsumer.json names. A CPU run uses the
    // individual's own evaluate() via a CPU consumer (the default "--consumer threads"), no code change.
    Batch::registerMarshaller<FunctionGPU::GFunctionGPUMarshaller>();

    // courtier's launcher (inside runOptimization()) reads the command line and GOptimizer.json.
    return runOptimization(
        argc,
        argv,
        {.optimize = [&](GOptimizer &go) -> int {
            // ---- --update_configs: materialize the configs this example owns, then exit ---------------
            // The files of the batch consumer and its backends are written by its provider.
            if(Gem::Common::GParserBuilder::updateInPlace()) {
                static_cast<void>(Individuals::GFunctionIndividualFactory()
                                      .get_as<Individuals::GFunctionIndividual>());
                // refreshes GOptimizer's own configs, then exits; nothing device-dependent has run
                go.optimize();
            }

            // ---- parity-check mode: cross-check the GPU kernel against the CPU evaluate(), then exit ---
            if(parity_check_n > 0) {
                return runParityCheck(parity_check_n);
            }

            // ---- create the individual factory and wire the optimization ------------------------------
            auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>();
            // How the adapting algorithms (the EA) change the individuals is given with the algorithm,
            // -a "ea(adaption=GFunctionIndividual.json)" (the file Geneva ships, placed beside the program).
            go.registerContentCreator(gfi_ptr);

            // Default algorithm is "ea"; override on the command line (e.g. --optimization_algorithms "gsa").
            go.registerDefaultAlgorithm("ea");

            // Perform the optimization. With "--consumer batch" every generation is scored in one bulk kernel launch.
            auto const p =
                go.optimize().getBestGlobalIndividual<Individuals::GFunctionIndividual>();

            std::cout << "Best result found:" << '\n' << p << '\n';
            return 0;
        }}
    );
}
