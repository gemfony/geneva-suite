/**
 * @file GCUDAWorker.cpp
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
 * Example cuda-worker -- the Mona-Lisa problem: evolve a set of alpha-blended circle-triangles so
 * that their superimposition resembles a target image. The candidate fitness is the
 * per-pixel/per-channel deviation from the target through a rational saturation function (the
 * fitness measure PIXEL); the measure MULTI_RESOLUTION adds the deviations of the 2x2 and 4x4 block
 * means, the measure SSIM scores the structural similarity of 11x11 windows instead, MS_SSIM
 * that at the image and four halvings of it, FLIP the difference an eye sees between them (key
 * fitness_measure of config/GImageGeneral.json, read in every process with the target).
 *
 * This is a THIN program: the optimization individual (GImageIndividual) AND its evaluation
 * marshaller (GMonaLisaGPUMarshaller) are contributed by ONE runtime-loaded shared object
 * (libGImageIndividual.so), exactly as in the GPU North Star (example loadable-gpu). Nothing
 * problem-specific about the genome or the device marshaller is compiled into this program; it
 * names only the flat-genome base (Genome::GGenome) and the loaded factory. Load and run with:
 *
 *   ./GCUDAWorker --module ./libGImageIndividual.so --consumer batch   (evaluate on the device)
 *   ./GCUDAWorker --module ./libGImageIndividual.so --consumer threads     (CPU cross-check via evaluate())
 *
 * With --external_post_optimization every evaluated candidate is improved by a run of this program
 * on the device of the process that evaluates it (GExternalPostOptimizer; README, "External
 * post-optimization").
 *
 * The evaluation runs on the GPU via courtier's batch consumer (Gem::Courtier::Batch::GBatchConsumerT)
 * and its CUDA backend: a whole generation is packed and scored in ONE bulk kernel launch
 * (runtime-compiled with NVRTC;
 * pixel-parallel so even a small population fills the GPU). The SAME render+score math is also available on
 * the CPU (the individual's evaluate()), so a CPU run cross-checks the GPU. Switch the kernel in
 * config/GCUDABackend.json -- no recompilation needed.
 *
 * The program keeps the two pieces a generic optimizer cannot provide: it loads the target image (which
 * defines the canvas and the fitness reference), and it registers GImageMonitor, which rasterises the current
 * best candidate at the end of each iteration and writes it to ./results/ as a PNG so the picture can be
 * watched converging. GImageMonitor reads the best candidate through the flat-genome base, so it needs no
 * knowledge of the concrete individual type.
 *
 * Because there is no network involved, this example is also a convenient stress-test harness for the
 * courtier framework, the device consumer, and Hap.
 *
 * PARITY-CHECK MODE (config key "parity_check_n", default 0 == off): when set to a positive N, the
 * program does NOT optimise. Instead it draws N random individuals from the loaded factory and, for each,
 * compares the CPU reference fitness (the individual's own evaluate(), the SAME render+score the kernel
 * replicates) against the GPU fitness (the CUDA kernel via the device consumer). It prints per-item and
 * summary RELATIVE errors and a PARITY PASS/FAIL verdict, then exits with 0 (pass) or 1 (fail). The kernel
 * and evaluate() take the same steps and sum in the same fixed order (GMonaLisaProblem.hpp); what remains
 * is the rounding of single operations (fused multiply-adds on the device, the device sine and cosine),
 * which can put a pixel lying exactly on an edge on the other side. The verdict is therefore a fraction
 * of items within a tolerance, not an exact match.
 */

// Standard headers
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Geneva headers
#include "common/GChecks.hpp"
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFactory.hpp"
#include "geneva/oa/GExternalPostOptimizer.hpp"

// Example-local headers (host-side rendering + the device marshaller; both header-only, no dependency on
// the concrete individual, which lives in the runtime module).
#include "GImageMonitor.hpp"
#include "GImageScalar.hpp"
#include "GMonaLisaGPUMarshaller.hpp"
#include "GMonaLisaProblem.hpp"

using namespace Gem::Geneva;
namespace Batch = Gem::Courtier::Batch;

namespace {

/******************************************************************************/
/**
 * GPU/CPU parity check for example cuda-worker (entered when the config key "parity_check_n" is >
 * 0).
 *
 * It cross-checks the CUDA kernel against the individual's own evaluate() on IDENTICAL genomes:
 *   1. Draw @p n random individuals from the loaded content-creator factory (base interface -- the concrete
 *      type stays in the module).
 *   2. Clone each genome for the GPU BEFORE evaluating on the CPU (both process() calls store their
 *      result on the item, so the two paths must run on separate copies of the same genome).
 *   3. CPU reference: run each individual's own evaluation via the public process() path (which invokes
 *      evaluate() and stores the result) and read rawFitness(0) -- exactly what a CPU consumer does.
 *   4. GPU: build the marshaller + batch consumer directly (the same GBatchConsumerT the "batch" mnemonic
 *      builds) and evaluate the whole batch in one bulk launch via processBatch(); read rawFitness(0) back.
 *   5. Report per-item and summary RELATIVE errors and a best-of-N PASS/FAIL verdict.
 *
 * Parity is tolerance-based (see the head of the file), so the criterion is a fraction of items within
 * a tolerance -- not an exact match.
 *
 * @param factory The loaded content-creator factory producing random individuals
 * @param n The number of random individuals to check (> 0)
 * @return The process exit code: 0 if parity passes, 1 if it fails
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

int runParityCheck(Gem::Common::GFactoryT<Genome::GGenome> &factory, int n) {
    using Genome::GGenome;

    // The RELATIVE tolerance: the rounding of the result and a few pixels on an edge (the parity
    // test of GImageIndividualTests.cpp states the measured deviations). With the fitness measure
    // pixel such a pixel changes the score by at most 3, on the example's canvas (633 x 577) 2e-5
    // of a score of 150000. With multi_resolution it changes it by up to 3 (1 + w1 + w2) (the
    // weights of the levels, about 4 and 16), with ssim by up to 726 (121 windows, three channels,
    // each in [0, 2]), so there an item can exceed REL_TOL, which PASS_FRACTION allows for. With flip,
    // a mean over the pixels, it changes the score by some 1e-5 of it.
    constexpr double REL_TOL = 1.0e-4;
    // At least this fraction of items must land within REL_TOL for an overall PASS (the search is
    // stochastic, so a fraction, not every item, counts).
    constexpr double PASS_FRACTION = 0.90;
    // Floor for the relative-error denominator, so a near-zero CPU fitness cannot blow the ratio up.
    constexpr double EPS = 1.0e-12;

    GEM_LOGGER << "cuda-worker (Mona-Lisa): PARITY CHECK -- CPU evaluate() vs GPU kernel over " << n
               << " random individuals" << '\n'
               << GEM_LOGGING;

    // Draw n random individuals for the CPU reference and, for each, an independent clone for the GPU so the
    // two paths score IDENTICAL genomes (each process() stores its result on its own item).
    std::vector<std::unique_ptr<GGenome>> cpu_inds;
    std::vector<std::unique_ptr<GGenome>> gpu_batch;
    cpu_inds.reserve(static_cast<std::size_t>(n));
    gpu_batch.reserve(static_cast<std::size_t>(n));
    for(int i = 0; i < n; ++i) {
        auto ind = factory.get();          // a fresh random genome
        gpu_batch.push_back(ind->clone()); // identical-genome copy for the device path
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

    // GPU: build the marshaller + batch consumer directly (the same GBatchConsumerT the "batch" mnemonic
    // builds) and evaluate the whole batch in a single bulk launch. Every item must be evaluated.
    auto const consumer = std::make_shared<Batch::GBatchConsumerT<GGenome, gimage_fp_t>>(
        std::make_unique<MonaLisa::GMonaLisaGPUMarshaller>()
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

    // Per-item relative error, plus per-item report for the first few.
    std::vector<double> rel(static_cast<std::size_t>(n));
    const int n_show = std::min(n, 8);
    for(int i = 0; i < n; ++i) {
        const double denom = std::max(std::abs(fitness_cpu[i]), EPS);
        rel[i] = std::abs(fitness_gpu[i] - fitness_cpu[i]) / denom;
        if(i < n_show) {
            GEM_LOGGER << std::format(
                              "  item {:3d}:  cpu={:.9g}  gpu={:.9g}  rel-err={:.3e}",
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

/******************************************************************************/
/** The post-optimizer's settings: --update_configs writes them, --external_post_optimization reads them */
constexpr char POST_OPTIMIZER_CONFIG_FILE[] = "./config/GExternalPostOptimizer.json";

/** The program's own options */
struct ProgramOptions {
    bool external_post_optimization = false; ///< --external_post_optimization

    /** @brief The options, in the launcher's command line and help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(setting(
            "external_post_optimization",
            &ProgramOptions::external_post_optimization,
            "Whether every evaluated candidate is improved by a run of this program on the "
            "device of the process that evaluates it, as config/GExternalPostOptimizer.json "
            "says (README, \"External post-optimization\")"
        ));
    }
};

/**
 * The settings of the post-optimizer of this example: the external program is this program with the
 * problem module, on the device (--consumer batch), found in the working directory of the process
 * that evaluates (on a client: the client's), with that process's configuration and the overrides
 * of ./post-optimization.json -- a short evolutionary algorithm, no images --, in a run directory
 * into which the entries of the working directory (the kernels, the pictures, the module) are
 * linked.
 *
 * @return The settings a missing configuration file is written with
 */
GExternalPostOptimizerSettings postOptimizationDefaults() {
    GExternalPostOptimizerSettings settings;
    settings.program = "./GCUDAWorker";
    settings.options = "--module ./libGImageIndividual.so --consumer batch";
    settings.config_overrides = "./post-optimization.json";
    settings.template_directory = ".";
    return settings;
}

} // anonymous namespace

// NOLINTNEXTLINE(readability-function-size) -- example cuda-worker's main(): the program's linear setup script (config parsing, --update_configs, target-image load, client mode, parity-check dispatch, monitor + adaption-config registration, run); splitting would scatter tightly sequential one-shot setup steps
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1

    // ---- example-specific settings, read from a Geneva config file ----------------------------
    // Ordinary config-file parameters parsed through the standard GParserBuilder (which also writes the file
    // with documented defaults on first run). Edit config/GImageGeneral.json and re-run -- no rebuild.
    std::string target_file;
    bool log_images = false;
    bool emit_best_only = false;
    int parity_check_n = 0;
    std::string start_population;
    auto fitness_measure = MonaLisa::FitnessMeasure::PIXEL;

    Gem::Common::GParserBuilder gpb;
    gpb.registerFileParameter<std::string>(
        "target_image",
        target_file,
        std::string("./pictures/ml-small.png"),
        Gem::Common::VAR_IS_ESSENTIAL,
        "The target image (PNG) the triangle superimposition should resemble;"
        " also defines the canvas resolution"
    );
    gpb.registerFileParameter<MonaLisa::FitnessMeasure>(
        "fitness_measure",
        fitness_measure,
        MonaLisa::FitnessMeasure::PIXEL,
        Gem::Common::VAR_IS_ESSENTIAL,
        "What the fitness measures, for the CPU and the GPU alike (the kernel is compiled for "
        "it):\n"
        "PIXEL: the deviation of each pixel from the target;\n"
        "MULTI_RESOLUTION: in addition that of the means of the 2x2 and 4x4 blocks, each level\n"
        "weighted by its pixel count over its block count;\n"
        "SSIM: instead the sum of 1 - SSIM (Wang et al. 2004) over the 11x11 windows\n"
        "wholly inside the image and the three channels;\n"
        "MS_SSIM: instead the multi-scale SSIM (Wang, Simoncelli, Bovik 2003) at the image\n"
        "and four halvings of it (2x2 means), per channel 1 - MS-SSIM, summed (0 to 3);\n"
        "it needs a target of at least 176 x 176 pixels;\n"
        "FLIP: instead the mean over the pixels of the difference an eye sees when the two images\n"
        "alternate (Andersson et al. 2020, at 67 pixels per degree), 0 to 1"
    );
    gpb.registerFileParameter<bool>(
        "log_images",
        log_images,
        true,
        Gem::Common::VAR_IS_SECONDARY,
        "Whether to write the best candidate image to ./results/ after each iteration"
    );
    gpb.registerFileParameter<bool>(
        "emit_best_only",
        emit_best_only,
        true,
        Gem::Common::VAR_IS_SECONDARY,
        "When logging images, only emit one for iterations that improved the best result"
    );
    gpb.registerFileParameter<int>(
        "parity_check_n",
        parity_check_n,
        0,
        Gem::Common::VAR_IS_SECONDARY,
        "If > 0: run a GPU/CPU parity check over this many random individuals (CPU evaluate() vs "
        "the"
        " CUDA kernel) and exit, instead of optimizing; 0 == off (normal optimization run)"
    );
    gpb.registerFileParameter<std::string>(
        "start_population",
        start_population,
        std::string(),
        Gem::Common::VAR_IS_SECONDARY,
        "A file of start individuals, one per line with its parameter values (empty: none).\n"
        "If the file exists, the run starts from its individuals, unevaluated; if not, the run\n"
        "writes its own start population there, so further runs start alike. The file is\n"
        "written, and the population's id logged, only with log_images and a report_interval\n"
        "of the algorithm other than 0"
    );
    gpb.parseConfigFile("./config/GImageGeneral.json");

    // The program's own options, in the launcher's command line and help text
    ProgramOptions options;

    // courtier's launcher reads the command line and GOptimizer.json and loads the --module: the
    // module contributes BOTH the individual (claimed as the optimization problem) AND its
    // evaluation marshaller (registered in the marshaller store of GGenome), so "--consumer batch"
    // can build the batch consumer around it. Every process then loads the target image; the
    // submitter optimizes.
    return runOptimization(
        argc,
        argv,
        //! [monalisa-prepare]
        {.user_options = [&](
                             Gem::Common::GParserBuilder &gpb_cl
                         ) { Gem::Common::registerCLSettings(gpb_cl, options); },
         .prepare = [&](Gem::Courtier::ProcessRole) -> std::optional<int> {
             // ---- load the target image (the canvas resolution and the fitness reference) -----
             // The target is process-wide state shared (via the single RTLD_GLOBAL symbol
             // namespace) by the loaded individual's evaluate() (CPU), the loaded marshaller (GPU),
             // and the image monitor below. Every process loads it, the client of a networked run
             // as well as the submitter: it is constant problem data that travels with the job
             // instead of over the wire. A configuration refresh needs no target (and has none
             // when the configs are materialized).
             if(not Gem::Common::GParserBuilder::updateInPlace()) {
                 Gem::Geneva::MonaLisa::loadTarget(target_file, fitness_measure);
                 const auto &tgt = Gem::Geneva::MonaLisa::target();
                 GEM_LOGGER << "cuda-worker (Mona-Lisa): target " << target_file << " ("
                            << tgt.width << "x" << tgt.height << "), fitness measure "
                            << Gem::Common::enumName(tgt.measure) << '\n'
                            << GEM_LOGGING;
             }
             return std::nullopt;
         },
         //! [monalisa-prepare]
         .optimize = [&](GOptimizer &go) -> int {
             // ---- --update_configs: materialize the configs this example owns, then end -------
             // The files of the batch consumer and its backends are written by its provider.
             // GImageGeneral.json was already refreshed by the parse above; go.optimize() then
             // refreshes GOptimizer's own configs and the loaded individual's config, and ends the
             // process.
             // The post-optimizer's configuration is written here as well.
             std::optional<GExternalPostOptimizer> post_optimizer;
             if(options.external_post_optimization or
                Gem::Common::GParserBuilder::updateInPlace()) {
                 post_optimizer.emplace(
                     Gem::Common::readSettings(
                         POST_OPTIMIZER_CONFIG_FILE,
                         postOptimizationDefaults()
                     )
                 );
             }
             if(Gem::Common::GParserBuilder::updateInPlace()) {
                 go.optimize();
             }

             // Pull the loaded problem's factory through the base interface (this program never names the concrete
             // individual type). A hard error if no problem was loaded.
             auto *const factory = go.contentCreator();
             if(factory == nullptr) {
                 std::cerr
                     << "No optimization problem is available. Load the Mona-Lisa problem with"
                     << " --module ./libGImageIndividual.so" << '\n';
                 return 1;
             }

             // ---- parity-check mode: cross-check the GPU kernel against the CPU evaluate(), then exit --
             // Config key "parity_check_n" (0 == off). When positive, do NOT optimize: draw that many random
             // individuals and compare each individual's CPU evaluate() against the device kernel on identical
             // genomes, print the relative errors + a PASS/FAIL verdict, and return the verdict as the exit code.
             if(parity_check_n > 0) {
                 return runParityCheck(*factory, parity_check_n);
             }

             // ---- --external_post_optimization: every evaluated candidate is improved by a run
             // of this program on the device of the process that evaluates it, a client's GPU in a
             // networked run (the post-optimizer travels with the candidate). Only the evolutionary
             // algorithm takes changed candidates.
             if(options.external_post_optimization) {
                 auto *const genome_factory = dynamic_cast<Genome::GGenomeFactory *>(factory);
                 Gem::Common::checkThat(
                     genome_factory != nullptr,
                     "The loaded problem's factory takes no post-processor"
                 );
                 post_optimizer->allowPostProcessingFor("ea");
                 genome_factory->registerPostProcessor(*post_optimizer);
             }

             // ---- the start individuals of start_population, if its file exists ----------------
             if(not start_population.empty() && std::filesystem::exists(start_population)) {
                 std::string const text = Gem::Common::loadTextDataFromFile(start_population);
                 auto const individuals = MonaLisa::readStartPopulation(text);
                 for(auto const &values : individuals) {
                     std::unique_ptr<Genome::GGenome> seed = factory->get();
                     seed->setParameterValues<gimage_fp_t>(values, ActivityMode::ALL);
                     go.push_back(std::move(seed));
                 }
                 GEM_LOGGER << "cuda-worker: " << individuals.size()
                            << " start individuals read from " << start_population << ", id "
                            << MonaLisa::textId(text) << '\n'
                            << GEM_LOGGING;
             }

             // ---- register the image-emitting pluggable optimization monitor --------------------------
             if(log_images) {
                 go.registerMonitor(
                     std::make_shared<GImageMonitor>("./results/", emit_best_only, start_population)
                 );
             }

             // The evolutionary algorithm (ea) takes the main + location Gauss adaptors the loaded factory
             // authors by itself. The from-scratch sep-CMA strategy (sepcma) manages its own search
             // distribution and needs no adaption config.

             // ---- run the optimization with the algorithm chosen by mnemonic --------------------------
             // Default is "ea"; override on the command line to compare against the from-scratch sep-CMA strategy,
             // e.g.  --optimization_algorithms "sepcma".
             go.registerDefaultAlgorithm("ea");

             // Perform the optimization. The per-iteration picture (the useful output) is written by GImageMonitor. The
             // best individual is read back through the flat-genome base, so this program stays problem-agnostic.
             auto best = go.optimize().getBestGlobalIndividual<Genome::GGenome>();

             GEM_LOGGER << "cuda-worker finished. Best fitness: " << best->rawFitness(0) << '\n'
                        << GEM_LOGGING;

             return 0;
         }}
    );
}
