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
 * Compares the ways the evolutionary algorithm's global archive of a Pareto mode is trimmed: by the
 * primary criterion, by crowding distance, and not at all. Each runs the EA in MUPLUSNU_PARETO on the
 * benchmark problems ZDT1, ZDT2 and DTLZ2 several times and reports the hypervolume of the final
 * archive against the hypervolume of the problem's true front, the size of the archive, and the time
 * an iteration spends in the update of the archive. The result is evidence for choosing a trim, not
 * a test with a bar: the program fails only when a run ends without an archive.
 *
 * Usage: GParetoArchiveTrim [runs [iterations [archive size]]], by default 10 runs of 500 iterations
 * with an archive of 20.
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iostream>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaInitializer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GParetoTools.hpp"

using namespace Gem::Geneva;
using Individuals::GParetoBenchmarkIndividual;
using Individuals::paretoBenchmark;

namespace {

/** The reference value of every criterion: the true fronts lie within [0, 1] on each */
constexpr double REFERENCE = 1.1;

/** An EA that measures the time its global archive's update takes */
class GTimedArchiveEA : public OA::GEvolutionaryAlgorithm {
public:
    /** The time spent in the update of the global archive so far */
    [[nodiscard]] std::chrono::duration<double> updateTime() const {
        return update_time_;
    }
    /** The number of updates of the global archive so far */
    [[nodiscard]] std::size_t nUpdates() const {
        return n_updates_;
    }

protected:
    /** The EA's update of the global archive, timed */
    void updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override {
        auto const start = std::chrono::steady_clock::now();
        OA::GEvolutionaryAlgorithm::updateGlobalBestsPQ_(best_individuals);
        update_time_ += std::chrono::steady_clock::now() - start;
        ++n_updates_;
    }

private:
    std::chrono::duration<double> update_time_{0.}; ///< The time spent in the updates
    std::size_t n_updates_ = 0;                     ///< The number of updates
};

/** A benchmark problem and the number of parameters it runs with */
struct Problem {
    paretoBenchmark problem;
    std::size_t n_parameters;
};

/** A way of trimming the archive */
struct Trim {
    std::string_view name;
    paretoArchiveTrim trim;
    bool bounded;
};

/** The hypervolume the true front of a problem dominates up to REFERENCE on every criterion */
double trueFrontHypervolume(paretoBenchmark problem) {
    double const r = REFERENCE;
    switch(problem) {
    case paretoBenchmark::
        ZDT1: // f2 = 1 - sqrt(f1): the integral of r - f2 over [0, 1] plus the strip beyond
        return ((r - 1.) * r) + (r - 1.) + (2. / 3.);
    case paretoBenchmark::ZDT2: // f2 = 1 - f1^2
        return ((r - 1.) * r) + (r - 1.) + (1. / 3.);
    case paretoBenchmark::DTLZ2: // the box minus the eighth of the unit ball
        return (r * r * r) - (std::numbers::pi / 6.);
    }
    return 0.;
}

/** What one run leaves behind */
struct RunResult {
    double hypervolume;
    std::size_t archive_size;
    double update_seconds_per_iteration;
};

/** One run of the EA on a problem, with the archive trimmed as given */
RunResult
runOnce(Problem const &p, Trim const &t, std::uint32_t iterations, std::size_t archive_size) {
    GParetoBenchmarkIndividual const src(p.problem, p.n_parameters);
    auto ea = std::make_shared<GTimedArchiveEA>();
    ea->settings().population_size = 150;
    ea->settings().n_parents = 50;
    ea->settings().max_iterations = iterations;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->settings().sorting_mode = sortingMode::MUPLUSNU_PARETO;
    ea->settings().pareto_archive_trim = t.trim;
    ea->settings().n_record_best_individuals = t.bounded ? archive_size : 0;
    ea->push_back(src.clone());
    ea->setAdaptionConfig(src.buildAdaptionConfig());
    ea->optimize();

    std::vector<std::vector<double>> points;
    for(auto const &ind : ea->getBestGlobalIndividuals<Genome::GGenome>()) {
        std::vector<double> f;
        for(std::size_t c = 0; c < ind->numberOfResults(); ++c) {
            f.push_back(minOnly_transformed_fitness(*ind, c));
        }
        points.push_back(std::move(f));
    }
    std::vector<double> const reference(
        GParetoBenchmarkIndividual::numberOfCriteria(p.problem),
        REFERENCE
    );
    return {
        OA::hypervolume(points, reference),
        points.size(),
        ea->nUpdates() > 0 ? ea->updateTime().count() / static_cast<double>(ea->nUpdates()) : 0.
    };
}

/** Mean, standard deviation, minimum and maximum of a series */
struct Stats {
    double mean;
    double sd;
    double min;
    double max;
};

Stats statsOf(std::vector<double> const &v) {
    double sum = 0.;
    for(double const x : v) {
        sum += x;
    }
    double const mean = sum / static_cast<double>(v.size());
    double sq = 0.;
    for(double const x : v) {
        sq += (x - mean) * (x - mean);
    }
    double const sd = v.size() > 1 ? std::sqrt(sq / static_cast<double>(v.size() - 1)) : 0.;
    auto const [lo, hi] = std::ranges::minmax(v);
    return {mean, sd, lo, hi};
}

/** A positive number from the command line, or the default */
std::size_t argOr(int argc, char **argv, int i, std::size_t def) {
    if(argc <= i) {
        return def;
    }
    long const v = std::strtol(argv[i], nullptr, 10);
    return v > 0 ? static_cast<std::size_t>(v) : def;
}

} // namespace

int main(int argc, char **argv) {
    std::size_t const runs = argOr(argc, argv, 1, 10);
    auto const iterations = static_cast<std::uint32_t>(argOr(argc, argv, 2, 500));
    std::size_t const archive_size = argOr(argc, argv, 3, 20);

    GenevaInitializer const gi;
    // One consumer per process; the evaluations are cheap, so one thread serves them
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.nThreads = 1},
        consumerModules()
    );

    std::vector<Problem> const problems{
        {paretoBenchmark::ZDT1, 10},
        {paretoBenchmark::ZDT2, 10},
        {paretoBenchmark::DTLZ2, 7}
    };
    std::vector<Trim> const trims{
        {"primary", paretoArchiveTrim::PRIMARY, true},
        {"crowding", paretoArchiveTrim::CROWDING, true},
        {"unbounded", paretoArchiveTrim::PRIMARY, false}
    };

    std::cout << std::format(
        "{} runs of {} iterations each, population 150 with 50 parents, MUPLUSNU_PARETO, archive "
        "size {}, reference point {} on every criterion\n\n",
        runs,
        iterations,
        archive_size,
        REFERENCE
    );
    std::cout << std::format(
        "| problem | trim | hypervolume mean | sd | min | max | of the true front | archive size "
        "| update ms per iteration |\n"
        "|---|---|---|---|---|---|---|---|---|\n"
    );

    bool all_held = true;
    for(auto const &p : problems) {
        double const true_hv = trueFrontHypervolume(p.problem);
        for(auto const &t : trims) {
            std::vector<double> hv;
            std::vector<double> sizes;
            std::vector<double> update_ms;
            for(std::size_t r = 0; r < runs; ++r) {
                RunResult const res = runOnce(p, t, iterations, archive_size);
                all_held = all_held && res.archive_size > 0;
                hv.push_back(res.hypervolume);
                sizes.push_back(static_cast<double>(res.archive_size));
                update_ms.push_back(1000. * res.update_seconds_per_iteration);
            }
            Stats const h = statsOf(hv);
            std::cout << std::format(
                "| {} | {} | {:.4f} | {:.4f} | {:.4f} | {:.4f} | {:.1f} % | {:.0f} | {:.3f} |\n",
                Gem::Common::enumName(p.problem),
                t.name,
                h.mean,
                h.sd,
                h.min,
                h.max,
                100. * h.mean / true_hv,
                statsOf(sizes).mean,
                statsOf(update_ms).mean
            );
        }
    }
    std::cout << std::format(
        "\nTrue fronts: ZDT1 {:.4f}, ZDT2 {:.4f}, DTLZ2 {:.4f}\n",
        trueFrontHypervolume(paretoBenchmark::ZDT1),
        trueFrontHypervolume(paretoBenchmark::ZDT2),
        trueFrontHypervolume(paretoBenchmark::DTLZ2)
    );
    return all_held ? 0 : 1;
}
