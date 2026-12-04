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
 * A heavy, TIME-BUDGETED comparison of all optimization algorithms on high-dimensional synthetic
 * problems. Every algorithm is given the SAME wall-clock budget (the timed halt criterion,
 * the setting max_duration) with the iteration / stall caps disabled, so the table answers "how far does each
 * algorithm get in T seconds" -- which folds in each algorithm's real per-iteration overhead, not just
 * its sample efficiency. Large populations / swarms / archives / chains are used throughout.
 *
 * This is an opt-in benchmark, NOT part of the normal suite: it is tagged "[.oabench]" (the leading dot
 * hides it from a default run). Invoke explicitly:
 *     ./geneva/tests/UnitTests/GenevaStandardTests "[oabench]"
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GTemplateClassName.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSimulatedAnnealing.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::activityMode;

namespace {

/******************************************************************************/
// The three benchmark objective functions (all minimised, global optimum 0).
enum class BenchFn : int {
    SPHERE = 0,
    RASTRIGIN = 1,
    ROSENBROCK = 2
};

} // namespace

namespace Gem::Common {
template <>
inline constexpr auto enum_names_v<BenchFn> = std::to_array<std::pair<BenchFn, std::string_view>>(
    {{BenchFn::SPHERE, "Sphere"},
     {BenchFn::RASTRIGIN, "Rastrigin"},
     {BenchFn::ROSENBROCK, "Rosenbrock"}}
);
} /* namespace Gem::Common */

namespace {

/**
 * @brief The pure objective value for a vector of parameter values. Accumulated in long double so that
 * a strongly-converged run (e.g. sep-CMA on the sphere, |x_i| ~ 1e-162) does not underflow the
 * sum-of-squares to a misleading exact 0 in double.
 */
double objective(BenchFn fn, const std::vector<double> &x) {
    long double s = 0.L;
    switch(fn) {
    case BenchFn::SPHERE:
        for(double const v : x) {
            s += static_cast<long double>(v) * static_cast<long double>(v);
        }
        return static_cast<double>(s);
    case BenchFn::RASTRIGIN:
        s = 10.L * static_cast<long double>(x.size());
        for(double const v : x) {
            const long double lv = v;
            s += lv * lv - 10.L * std::cos(2.L * std::numbers::pi_v<long double> * lv);
        }
        return static_cast<double>(s);
    case BenchFn::ROSENBROCK:
        for(std::size_t i = 0; i + 1 < x.size(); ++i) {
            const long double a = static_cast<long double>(x[i + 1]) -
                                  static_cast<long double>(x[i]) * static_cast<long double>(x[i]);
            const long double b = 1.L - static_cast<long double>(x[i]);
            s += 100.L * a * a + b * b;
        }
        return static_cast<double>(s);
    }
    return static_cast<double>(s);
}

/******************************************************************************/
/**
 * A flat-genome benchmark individual: N constrained doubles, scored by the selected objective. The
 * constraint box contains the optimum in its interior (so the constrained fold never distorts the
 * search): [-5.12, 5.12] for sphere/Rastrigin (optimum at 0), [-5, 10] for Rosenbrock (optimum at 1).
 * The start value is offset from the optimum so the run has somewhere to go.
 */
template <std::size_t N, BenchFn FN>
class BenchIndividual : public Genome::GGenomeT<BenchIndividual<N, FN>> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"BenchIndividual", N, FN>();

    BenchIndividual() {
        Genome::GGenomeBuilder b;
        if constexpr(FN == BenchFn::ROSENBROCK) {
            b.addDoubles(N, Genome::Bounds{-5., 10.}).init(-1.0);
        }
        else {
            b.addDoubles(N, Genome::Bounds{-5.12, 5.12}).init(4.0);
        }
        this->setGenome(b.build());
    }

    /** @brief A Gauss adaption config (only the EA and classic SA consume one; the others own their update). */
    [[nodiscard]] std::shared_ptr<OA::GAdaptionConfig> buildAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg->groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

protected:
    std::vector<double> evaluate() override {
        auto const v = this->template parameterValues<double>();
        return {objective(FN, v)};
    }
};

/******************************************************************************/
struct Row {
    std::string algo;
    double best;
    std::size_t iterations;
    double seconds;
};

/**
 * @brief Whether algorithm @p tag should run, per the GBENCH_ALGO env var (unset/empty/"all" -> all).
 * Running one algorithm per process isolates each run.
 */
bool want(const char *tag) {
    const char *sel =
        std::getenv("GBENCH_ALGO"); // NOLINT(concurrency-mt-unsafe): nothing sets the environment
    if(sel == nullptr) {
        return true;
    }
    const std::string s(sel);
    return s.empty() || s == "all" || s == tag;
}

/** @brief Sets the timed halt + disables the iteration/stall caps, times optimize(), returns wall-seconds. */
template <typename oa_type>
double timedRun(std::shared_ptr<oa_type> &pop, double budget_s, std::size_t &iterations_out) {
    pop->settings().max_iterations = 1000000000; // effectively unlimited; the timed halt governs
    pop->settings().max_stall_iterations = 0;    // disabled
    pop->settings().report_interval = 1000000000;
    // The time limit is whole seconds (hh:mm:ss), at least one
    pop->settings().max_duration =
        Gem::Common::GHmsDuration{std::chrono::seconds(std::max(1L, std::lround(budget_s)))};
    const auto t0 = std::chrono::steady_clock::now();
    pop->optimize();
    const auto t1 = std::chrono::steady_clock::now();
    iterations_out = pop->getIteration();
    return std::chrono::duration<double>(t1 - t0).count();
}

/** @brief Runs all algorithms on one (function, dimension) and prints a table sorted by best fitness. */
template <std::size_t N, BenchFn FN>
// NOLINTNEXTLINE(readability-function-size) -- one gate-driven dispatcher running the full algorithm matrix (each `if(want(tag))` block is an independent, self-contained algorithm run); splitting per algorithm would scatter the shared Row/record()/table-printing machinery
void runMatrix(double budget_s) {
    using Ind = BenchIndividual<N, FN>;
    Ind const proto;
    std::vector<Row> rows;

    auto const record = [&](const std::string &name, auto pop) {
        std::size_t iters = 0;
        const double secs = timedRun(pop, budget_s, iters);
        auto best = pop->template getBestGlobalIndividual<Ind>();
        auto const v = best->template parameterValues<double>();
        rows.push_back({name, objective(FN, v), iters, secs});
    };

    // Each algorithm is gated by the GBENCH_ALGO env var (unset/"all" -> run all). Running one algorithm
    // per process (GBENCH_ALGO=ea, sepcma, ...) gives each run the whole machine for its wall-clock.

    // --- Existing algorithms ---
    if(want("ea")) {
        auto const pop = std::make_shared<OA::GEvolutionaryAlgorithm>();
        pop->settings().population_size = 256;
        pop->settings().n_parents = 64; // (total, nParents)
        pop->push_back(proto.clone());
        pop->setAdaptionConfig(proto.buildAdaptionConfig());
        record("EA", pop);
    }
    if(want("sepcma")) {
        auto const pop =
            std::make_shared<OA::GSepCmaEvolutionStrategy>(); // owns its distribution; auto lambda
        pop->push_back(proto.clone());
        record("sep-CMA-ES", pop);
    }
    if(want("swarm")) {
        auto const pop = std::make_shared<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = 8;
        pop->settings().n_neighborhood_members = 32; // 8 neighborhoods x 32 members
        pop->push_back(proto.clone());
        record("swarm (classic)", pop);
    }
    if(want("sa")) {
        auto const pop = std::make_shared<OA::GSimulatedAnnealing>();
        pop->settings().population_size = 256;
        pop->settings().n_parents = 64; // (total, nParents)
        pop->push_back(proto.clone());
        pop->setAdaptionConfig(proto.buildAdaptionConfig());
        record("SA (classic)", pop);
    }
    // --- New clean-room algorithms ---
    if(want("spso")) {
        auto const pop = std::make_shared<OA::GStandardPSO2011>();
        pop->settings().swarm_size = 128;
        pop->push_back(proto.clone());
        record("SPSO-2011", pop);
    }
    if(want("acor")) {
        auto const pop = std::make_shared<OA::GAntColonyOptimization>();
        pop->settings().archive_size = 100;
        pop->settings().n_ants = 20;
        pop->push_back(proto.clone());
        record("ACOR", pop);
    }
    if(want("gsa")) {
        auto const pop = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        pop->settings().n_chains = 64;
        // Stretch the Tsallis cooling so the chains keep making useful moves across a long,
        // high-dimensional, time-bounded run instead of freezing within the first ~100 steps.
        pop->settings().cooling_timescale = 300.;
        pop->push_back(proto.clone());
        record("Generalized-SA", pop);
    }

    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.best < b.best; });

    std::cout << "\n================ " << Gem::Common::enumName(FN) << "  (n=" << N
              << ", budget=" << budget_s << "s/algo) ================\n";
    std::cout << std::left << std::setw(20) << "algorithm" << std::right << std::setw(16)
              << "best f" << std::setw(12) << "iters" << std::setw(10) << "secs" << "\n";
    std::cout << std::string(58, '-') << "\n";
    for(const Row &r : rows) {
        std::cout << std::left << std::setw(20) << r.algo << std::right << std::setw(16)
                  << std::scientific << std::setprecision(3) << r.best << std::setw(12)
                  << r.iterations << std::setw(10) << std::fixed << std::setprecision(2)
                  << r.seconds << "\n";
    }
    // Machine-parseable rows, so the results of several runs (e.g. one per algorithm) can be collected:
    for(const Row &r : rows) {
        std::cout << "RESULT," << r.algo << "," << Gem::Common::enumName(FN) << "," << N << ","
                  << std::scientific << std::setprecision(6) << r.best << "," << r.iterations << ","
                  << std::fixed << std::setprecision(2) << r.seconds << "\n";
    }
    std::cout.flush();
}

} // namespace

/******************************************************************************/

TEST_CASE(
    "OA benchmark: high-dimensional synthetic functions with an equal time budget",
    "[.oabench]"
) {
    const char *budget_env =
        std::getenv("GBENCH_BUDGET"); // NOLINT(concurrency-mt-unsafe): nothing sets the environment
    const double budget =
        (budget_env != nullptr) ? std::stod(budget_env) : 5.0; // seconds per algorithm per problem

    std::cout << "\n#### Geneva OA benchmark -- equal wall-clock budget per algorithm (timed halt) "
                 "####\n";

    runMatrix<100, BenchFn::SPHERE>(budget);
    runMatrix<100, BenchFn::RASTRIGIN>(budget);
    runMatrix<100, BenchFn::ROSENBROCK>(budget);

    runMatrix<200, BenchFn::SPHERE>(budget);
    runMatrix<200, BenchFn::RASTRIGIN>(budget);
    runMatrix<200, BenchFn::ROSENBROCK>(budget);

    SUCCEED("benchmark completed");
}
