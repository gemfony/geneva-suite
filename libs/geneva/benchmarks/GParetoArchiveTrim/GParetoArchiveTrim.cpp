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
 * Measures the trim of the evolutionary algorithm's global archive of a Pareto mode by hypervolume
 * contribution against the unbounded archive, which keeps every non-dominated individual. Both run
 * the EA in MU_PLUS_NU_PARETO on the benchmark problems ZDT1, ZDT2, DTLZ2 with three and DTLZ2 with
 * five criteria several times; the
 * program reports the hypervolume of the final archive against the hypervolume of the problem's true
 * front, the size of the archive, and the time an iteration spends in the update of the archive;
 * then, per problem, the p-value of a Mann-Whitney U test of the hypervolumes of the two archives.
 * The result is evidence of what the bound costs, not a test with a bar: the program fails only when
 * a run ends without an archive.
 *
 * Usage: GParetoArchiveTrim [runs [ZDT iterations [DTLZ2 iterations [archive size]]]], by default 20
 * runs, 2000 iterations on ZDT1 and ZDT2, 500 on each DTLZ2, an archive of 20.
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
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GParetoTools.hpp"

using namespace Gem::Geneva;
using Individuals::GParetoBenchmarkIndividual;
using Individuals::ParetoBenchmark;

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

/**
 * A benchmark problem, the number of its criteria, and the numbers of parameters and of iterations
 * it runs with
 */
struct Problem {
    ParetoBenchmark problem;
    std::size_t n_criteria;
    std::size_t n_parameters;
    std::uint32_t iterations;
};

/** The name of a problem with its number of criteria, as the tables show it */
std::string nameOf(Problem const &p) {
    return std::format("{} ({})", Gem::Common::enumName(p.problem), p.n_criteria);
}

/** An archive: trimmed by hypervolume contribution, or unbounded */
struct Trim {
    std::string_view name;
    bool bounded;
};

/** The hypervolume the true front of a problem dominates up to REFERENCE on every criterion */
double trueFrontHypervolume(Problem const &p) {
    double const r = REFERENCE;
    switch(p.problem) {
    case ParetoBenchmark::
        ZDT1: // f2 = 1 - sqrt(f1): the integral of r - f2 over [0, 1] plus the strip beyond
        return ((r - 1.) * r) + (r - 1.) + (2. / 3.);
    case ParetoBenchmark::ZDT2: // f2 = 1 - f1^2
        return ((r - 1.) * r) + (r - 1.) + (1. / 3.);
    case ParetoBenchmark::DTLZ2: {
        // The box minus the part of the unit ball in the positive orthant: the volume of the m-ball,
        // pi^(m/2) / Gamma(m/2 + 1), divided by 2^m
        auto const m = static_cast<double>(p.n_criteria);
        double const orthant =
            std::pow(std::numbers::pi, m / 2.) / std::tgamma((m / 2.) + 1.) / std::pow(2., m);
        return std::pow(r, m) - orthant;
    }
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
RunResult runOnce(Problem const &p, Trim const &t, std::size_t archive_size) {
    GParetoBenchmarkIndividual const src(p.problem, p.n_parameters, p.n_criteria);
    auto const ea = std::make_shared<GTimedArchiveEA>();
    ea->settings().population_size = 150;
    ea->settings().n_parents = 50;
    ea->settings().max_iterations = p.iterations;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->settings().sorting_mode = OA::SortingMode::MU_PLUS_NU_PARETO;
    ea->settings().n_record_best_individuals = t.bounded ? archive_size : 0;
    ea->push_back(src.clone());
    ea->setAdaptionRules(
        std::make_shared<const OA::GAdaptionRules>("GParetoBenchmarkIndividual.json")
    );
    ea->optimize();

    std::vector<std::vector<double>> points;
    for(auto const &ind : ea->getBestGlobalIndividuals<Genome::GGenome>()) {
        std::vector<double> f;
        f.reserve(ind->numberOfResults());
        for(std::size_t c = 0; c < ind->numberOfResults(); ++c) {
            f.push_back(minOnlyTransformedFitness(*ind, c));
        }
        points.push_back(std::move(f));
    }
    std::vector<double> const reference(p.n_criteria, REFERENCE);
    return {
        .hypervolume = OA::hypervolume(points, reference),
        .archive_size = points.size(),
        .update_seconds_per_iteration =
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
    return {.mean = mean, .sd = sd, .min = lo, .max = hi};
}

/**
 * The two-sided p-value of the Mann-Whitney U test that two series come from the same distribution:
 * the normal approximation of U with the correction for ties, adequate from about ten values a series
 */
double mannWhitneyP(std::vector<double> const &a, std::vector<double> const &b) {
    // The ranks of all values together, ties sharing the mean of their ranks
    std::vector<std::pair<double, bool>> all;
    all.reserve(a.size());
    for(double const x : a) {
        all.emplace_back(x, true);
    }
    for(double const x : b) {
        all.emplace_back(x, false);
    }
    std::ranges::sort(all);
    auto const n = static_cast<double>(all.size());
    double rank_sum_a = 0.;
    double ties = 0.; // the sum of t^3 - t over the groups of t equal values
    for(std::size_t i = 0; i < all.size();) {
        std::size_t j = i;
        while(j < all.size() && all[j].first == all[i].first) {
            ++j;
        }
        double const mean_rank = (static_cast<double>(i + j) + 1.) / 2.;
        for(std::size_t k = i; k < j; ++k) {
            rank_sum_a += all[k].second ? mean_rank : 0.;
        }
        auto const t = static_cast<double>(j - i);
        ties += (t * t * t) - t;
        i = j;
    }
    auto const na = static_cast<double>(a.size());
    auto const nb = static_cast<double>(b.size());
    double const u = rank_sum_a - (na * (na + 1.) / 2.);
    double const var = na * nb / 12. * ((n + 1.) - ties / (n * (n - 1.)));
    if(var <= 0.) {
        return 1.;
    }
    double const z = std::abs(u - (na * nb / 2.)) / std::sqrt(var);
    return std::erfc(z / std::numbers::sqrt2);
}

/** A positive number from the command line, or the default */
std::size_t argOr(int argc, char *const *argv, int i, std::size_t def) {
    if(argc <= i) {
        return def;
    }
    long const v = std::strtol(argv[i], nullptr, 10);
    return v > 0 ? static_cast<std::size_t>(v) : def;
}

} // namespace

// NOLINTNEXTLINE(readability-function-size) -- single benchmark main: the command line, the runs of every archive and the report, read top to bottom
int main(int argc, char *const *argv) {
    std::size_t const runs = argOr(argc, argv, 1, 20);
    auto const zdt_iterations = static_cast<std::uint32_t>(argOr(argc, argv, 2, 2000));
    auto const dtlz_iterations = static_cast<std::uint32_t>(argOr(argc, argv, 3, 500));
    std::size_t const archive_size = argOr(argc, argv, 4, 20);

    GGenevaInitializer const gi;
    // One consumer per process; the evaluations are cheap, so one thread serves them
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1},
        consumerModules()
    );

    std::vector<Problem> const problems{
        {.problem = ParetoBenchmark::ZDT1,
         .n_criteria = 2,
         .n_parameters = 10,
         .iterations = zdt_iterations},
        {.problem = ParetoBenchmark::ZDT2,
         .n_criteria = 2,
         .n_parameters = 10,
         .iterations = zdt_iterations},
        {.problem = ParetoBenchmark::DTLZ2,
         .n_criteria = 3,
         .n_parameters = 7,
         .iterations = dtlz_iterations},
        {.problem = ParetoBenchmark::DTLZ2,
         .n_criteria = 5,
         .n_parameters = 9,
         .iterations = dtlz_iterations}
    };
    std::vector<Trim> const trims{
        {.name = "hypervolume", .bounded = true},
        {.name = "unbounded", .bounded = false}
    };

    std::cout << std::format(
        "{} runs each, {} iterations on ZDT1 and ZDT2, {} on DTLZ2, population 150 with 50 "
        "parents, "
        "MU_PLUS_NU_PARETO, archive size {}, reference point {} on every criterion\n\n",
        runs,
        zdt_iterations,
        dtlz_iterations,
        archive_size,
        REFERENCE
    );
    std::cout << std::format(
        "| problem | trim | hypervolume mean | sd | min | max | of the true front | archive size "
        "| update ms per iteration |\n"
        "|---|---|---|---|---|---|---|---|---|\n"
    );

    bool all_held = true;
    std::vector<std::vector<std::vector<double>>> hv_of(problems.size()); // per problem and trim
    for(auto const &[p, hv_of_trim] : std::views::zip(problems, hv_of)) {
        double const true_hv = trueFrontHypervolume(p);
        for(auto const &t : trims) {
            std::vector<double> &hv = hv_of_trim.emplace_back();
            std::vector<double> sizes;
            std::vector<double> update_ms;
            for(std::size_t r = 0; r < runs; ++r) {
                RunResult const res = runOnce(p, t, archive_size);
                all_held = all_held && res.archive_size > 0;
                hv.push_back(res.hypervolume);
                sizes.push_back(static_cast<double>(res.archive_size));
                update_ms.push_back(1000. * res.update_seconds_per_iteration);
            }
            Stats const h = statsOf(hv);
            std::cout << std::format(
                "| {} | {} | {:.4f} | {:.4f} | {:.4f} | {:.4f} | {:.1f} % | {:.0f} | {:.3f} |\n",
                nameOf(p),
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
    std::cout << "\nTrue fronts:";
    for(auto const &p : problems) {
        std::cout << std::format(" {} {:.4f}", nameOf(p), trueFrontHypervolume(p));
    }
    std::cout << '\n';

    // Whether two archives differ: a p-value below 0.05 over the pairs (Bonferroni) is marked
    std::size_t const pairs = trims.size() * (trims.size() - 1) / 2;
    auto const n_pairs = static_cast<double>(pairs);
    double const level = 0.05 / n_pairs;
    std::cout << std::format(
        "\nMann-Whitney U, two-sided p-value of the hypervolumes per pair of archives "
        "(* below {:.2g})\n\n| problem | pair | p |\n|---|---|---|\n",
        level
    );
    for(auto const &[p, hv_of_trim] : std::views::zip(problems, hv_of)) {
        for(std::size_t a = 0; a < trims.size(); ++a) {
            for(std::size_t b = a + 1; b < trims.size(); ++b) {
                double const pv = mannWhitneyP(hv_of_trim[a], hv_of_trim[b]);
                std::cout << std::format(
                    "| {} | {} - {} | {:.2g}{} |\n",
                    nameOf(p),
                    trims[a].name,
                    trims[b].name,
                    pv,
                    pv < level ? " *" : ""
                );
            }
        }
    }
    return all_held ? 0 : 1;
}
