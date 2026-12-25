/**
 * @file effort_quality_front.cpp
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
 * The front between effort and quality of an evolutionary algorithm, found by a meta-optimization
 * with two criteria and drawn by dietrich.
 *
 * A meta-EA searches four settings of an EA -- the size of its population, its parents, its
 * iterations and the start value of its step width -- on a test function with many local minima. Its
 * target MC_MIN_SOLVER_BEST_FITNESS gives every candidate two results, the mean best fitness of its
 * sub-runs and their mean number of solver calls, and a Pareto mode keeps the candidates no other one
 * beats in both. What a user learns from this front: the best result a given number of solver calls
 * buys, and the settings that reach it. A point is chosen by the calls one can pay for, or where the
 * front becomes flat, beyond which more calls gain little.
 *
 * A front of noisy results is made of the lucky ones: a candidate stands on it because its few
 * sub-runs went well. Therefore every point is evaluated anew, several times, with fresh sub-runs, and
 * the figure shows both: the front as the search found it, and what its points are worth. The full run
 * makes 50 sub-runs per candidate. With them the points above a mean fitness of 0.5 hold within some
 * ten to twenty percent, few within forty. Towards the high end of the calls the mean depends on the
 * rare sub-run that ends in a local minimum, and a point may be ten times worse than it was found:
 * there the front evaluated anew counts.
 *
 * For comparison the same settings are searched with the single criterion MIN_SOLVER_CALLS, the calls
 * per success for one fitness that was chosen beforehand. It gives one point, drawn as a star.
 *
 * Without an argument the program makes a small run, which is registered as a test; the argument
 * "full" makes the run for the figure. Both write the ROOT macro effort-quality-front.C and the
 * configuration files of the sub-runs (config/) into the working directory.
 *
 * NOTE on reproducibility: Geneva's random numbers are not reproducible from a seed
 * (DEVELOPMENT-INVARIANTS.md, Invariant 18), so a rerun finds a different -- but statistically
 * equivalent -- front.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GGlobalDefines.hpp"
#include "common/GJsonIO.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"

using namespace Gem::Geneva;
using namespace Gem::Dietrich;

namespace {

using Umbrella = Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>;
using Individuals::MetaOptimizationTarget;

/// The umbrellas evaluated at once, and the threads that evaluate the sub-individuals
constexpr unsigned int N_THREADS = 4;

/** What a run costs: the small one is the test, the full one draws the figure */
struct RunSize {
    std::uint32_t meta_iterations; ///< the iterations of the meta-EA
    std::size_t population;        ///< the population of the meta-EA
    std::size_t parents;           ///< the parents of the meta-EA
    std::size_t sub_runs;          ///< the sub-runs per candidate
    std::size_t checks;            ///< how often each point of the front is evaluated anew
    int max_iterations;            ///< the upper end of the knob max_iterations
    double fitness_target;         ///< the fitness of the comparison with one criterion
};

constexpr RunSize SMALL{
    .meta_iterations = 3,
    .population = 12,
    .parents = 4,
    .sub_runs = 3,
    .checks = 3,
    .max_iterations = 20,
    .fitness_target = 10.
};
constexpr RunSize FULL{
    .meta_iterations = 15,
    .population = 40,
    .parents = 12,
    .sub_runs = 50,
    .checks = 10,
    .max_iterations = 200,
    .fitness_target = 0.1
};

/** One candidate: its two results and its knobs */
struct Candidate {
    double calls = 0.;         ///< the mean number of solver calls of its sub-runs
    double fitness = 0.;       ///< the mean best fitness of its sub-runs
    std::vector<double> knobs; ///< the values of its knobs, in the order of the tuning description

    /** @brief Orders candidates by their calls, then by the rest */
    auto operator<=>(const Candidate &) const = default;
};

/** @brief The values of an umbrella's knobs @param u The umbrella @return The values */
std::vector<double> knobValues(Umbrella const &u) {
    std::vector<double> values;
    for(auto const &[label, value] : u.knobs()) {
        values.push_back(value);
    }
    return values;
}

/** @brief The results and the knobs of an evaluated umbrella @param u It @return The candidate */
Candidate candidateOf(Umbrella const &u) {
    return {.calls = u.rawFitness(1), .fitness = u.rawFitness(0), .knobs = knobValues(u)};
}

/******************************************************************************/
/** A pluggable monitor that keeps every candidate the meta-EA evaluated, for the figure's background. */
class GCandidateMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GCandidateMonitor, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The candidates are run state, not configuration: the member list is empty */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated functions */
    static constexpr std::string_view class_name = "GCandidateMonitor";

    /** @brief The candidates seen, each once @return They, by ascending calls */
    [[nodiscard]] std::set<Candidate> const &candidates() const {
        return candidates_;
    }

private:
    /** @brief Records the population after an iteration; a parent that stayed is known already */
    void observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when != InfoMode::ITERATION) {
            return;
        }
        for(auto const &ind : algorithm) {
            if(ind->is_processed()) {
                candidates_.insert(candidateOf(dynamic_cast<Umbrella const &>(*ind)));
            }
        }
    }

    std::set<Candidate> candidates_; ///< transient: what the run has evaluated so far
};

/******************************************************************************/
/**
 * @brief Writes the configuration files of the sub-runs: the problem, the EA, its adaption file and
 * the tuning description with the four knobs
 * @param size The size of the run
 */
void writeConfiguration(RunSize const &size) {
    std::filesystem::create_directories("config");
    const auto value = [](boost::json::value v) {
        return boost::json::object{{"value", std::move(v)}};
    };
    // Ackley's function in five dimensions: many local minima around the global one, whose value is 0
    Gem::Common::writeJsonFile(
        "config/problem.json",
        {{"par_dim", value(5)},
         {"min_var", value(-10.)},
         {"max_var", value(10.)},
         {"demo_function", value("ACKLEY_CANONICAL")}}
    );
    // Every sub-run makes all its iterations, so that its solver calls follow from its knobs
    Gem::Common::writeJsonFile(
        "config/ea.json",
        {{"max_stall_iterations", value(0)}, {"n_adaption_threads", value(1)}}
    );
    Gem::Common::writeJsonFile(
        "config/adaption.json",
        {{"defaults", {{"double", {{"sigma", value(0.1)}, {"max_sigma", value(1.)}}}}}}
    );
    //! [effort-quality-knobs]
    const auto knob = [](std::string_view key, double lower, double upper, double init) {
        return boost::json::object{
            {"file", "ea.json"},
            {"key", key},
            {"type", "int"},
            {"lower", lower},
            {"upper", upper},
            {"init", init}
        };
    };
    boost::json::array knobs{
        knob("population/size", 10, 100, 30),
        knob("population/n_parents", 1, 5, 2),
        knob("max_iterations", 2, size.max_iterations, 0.25 * size.max_iterations),
        {{"file", "adaption.json"},
         {"key", "defaults/double/sigma"},
         {"type", "double"},
         {"scale", "log"},
         {"lower", 0.001},
         {"upper", 0.5},
         {"init", 0.05}}
    };
    Gem::Common::writeJsonFile("config/tuning.json", {{"knobs", std::move(knobs)}});
    //! [effort-quality-knobs]
}

/******************************************************************************/
/**
 * @brief The umbrella a meta-optimization starts from
 * @param size The size of the run @param target What it optimizes for
 * @return The umbrella
 */
std::unique_ptr<Umbrella> startUmbrella(RunSize const &size, MetaOptimizationTarget target) {
    Individuals::GMetaOptimizerSettings const settings{
        .tuning_file = "config/tuning.json",
        .n_runs_per_candidate = size.sub_runs,
        .fitness_target = size.fitness_target,
        .mo_target = target,
        .sub_ea_config = "config/ea.json",
        .sub_adaption_config = "config/adaption.json",
        .sub_individual_config = "config/problem.json"
    };
    auto umbrella = std::make_unique<Umbrella>();
    umbrella->setGenome(Umbrella::buildGenome(settings));
    Umbrella::applyConfig(*umbrella, settings);
    return umbrella;
}

/**
 * @brief The meta-EA for an umbrella
 * @param size The size of the run @param umbrella The umbrella it starts from
 * @param mode How it selects @return The meta-EA
 */
std::unique_ptr<OA::GMetaEvolutionaryAlgorithm>
metaEA(RunSize const &size, Umbrella const &umbrella, OA::SortingMode mode) {
    //! [effort-quality-meta-ea]
    auto meta = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = size.population;
    meta->settings().n_parents = size.parents;
    meta->settings().max_iterations = size.meta_iterations;
    meta->settings().max_stall_iterations = 0;
    // Selection by both criteria; the parents are discarded, so that a lucky one does not stay
    meta->settings().sorting_mode = mode;
    meta->settings().n_record_best_individuals = 0; // the front of the whole run, all of it
    meta->setNOrchestrationThreads(N_THREADS);
    //! [effort-quality-meta-ea]
    meta->settings().report_interval = 1; // the monitor sees every iteration
    auto adaption = OA::makeAdaptionConfig(umbrella);
    for(std::size_t i = 0; i < adaption.int32Groups().size(); ++i) {
        adaption.groupInt32(i).int32Gauss({.sigma = 0.2, .max_sigma = 0.5});
    }
    for(std::size_t i = 0; i < adaption.doubleGroups().size(); ++i) {
        adaption.groupDouble(i).gauss({.sigma = 0.2, .max_sigma = 0.5});
    }
    meta->setAdaptionConfig(adaption);
    meta->push_back(umbrella.clone());
    return meta;
}

/******************************************************************************/
/** A point of the front, evaluated anew */
struct CheckedPoint {
    Candidate found;     ///< as the search found it
    double mean = 0.;    ///< the mean of the fitness of its fresh evaluations
    double scatter = 0.; ///< their standard deviation: what one evaluation may be off by
    /// Whether no point with fewer calls is as good when both are evaluated anew
    bool confirmed = false;
};

/**
 * @brief Evaluates umbrellas anew, each several times, every time with fresh sub-runs
 * @param size The size of the run @param points The umbrellas @param target What is measured
 * @return For each umbrella the first result of its evaluations
 */
std::vector<std::vector<double>> evaluateAnew(
    RunSize const &size,
    std::vector<std::unique_ptr<Umbrella>> const &points,
    MetaOptimizationTarget target
) {
    //! [effort-quality-check]
    std::vector<std::unique_ptr<Umbrella>> fresh;
    for(auto const &point : points) {
        for(std::size_t i = 0; i < size.checks; ++i) {
            fresh.push_back(startUmbrella(size, target));
            fresh.back()->setParameterValues<std::int32_t>(point->parameterValues<std::int32_t>());
            fresh.back()->setParameterValues<double>(point->parameterValues<double>());
        }
    }
    // The umbrellas run on a pool of their own, their sub-runs on the consumer, as in the meta-EA
    Gem::Common::Concurrency::GThreadPool pool(N_THREADS);
    pool.for_each_or_rethrow(std::span(fresh), [](auto &umbrella) { umbrella->process(); });
    //! [effort-quality-check]
    std::vector<std::vector<double>> results(points.size());
    for(std::size_t i = 0; i < fresh.size(); ++i) {
        results[i / size.checks].push_back(fresh[i]->rawFitness(0));
    }
    return results;
}

/**
 * @brief The front evaluated anew: which of its points still form one
 * @param size The size of the run @param front The front as the search found it
 * @return Its points by ascending calls
 */
std::vector<CheckedPoint>
checkFront(RunSize const &size, std::vector<std::unique_ptr<Umbrella>> const &front) {
    auto const anew = evaluateAnew(size, front, MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS);
    std::vector<CheckedPoint> points;
    for(std::size_t i = 0; i < front.size(); ++i) {
        auto const [mean, scatter] = Gem::Common::standardDeviation(anew[i]);
        points.push_back({.found = candidateOf(*front[i]), .mean = mean, .scatter = scatter});
    }
    std::ranges::sort(points, {}, &CheckedPoint::found);
    double best = std::numeric_limits<double>::infinity();
    for(auto &p : points) {
        p.confirmed = p.mean < best;
        best = std::min(best, p.mean);
    }
    return points;
}

/** What the single criterion found */
struct SingleResult {
    std::vector<double> knobs; ///< the values of its knobs
    double found = 0.;         ///< the calls per success as the search found them
    double calls = 0.;         ///< the mean of the calls per success, evaluated anew
    double scatter = 0.;       ///< their standard deviation
    double fitness = 0.;       ///< the mean best fitness of its runs when they make all iterations
};

/**
 * @brief Searches the same knobs with one criterion, the calls per success, and evaluates the result
 * anew @param size The size of the run @return The result
 */
SingleResult searchSingleCriterion(RunSize const &size) {
    using enum MetaOptimizationTarget;
    auto const start = startUmbrella(size, MIN_SOLVER_CALLS);
    auto const meta = metaEA(size, *start, OA::SortingMode::MU_COMMA_NU_SINGLE);
    meta->optimize();
    std::vector<std::unique_ptr<Umbrella>> best;
    best.push_back(meta->getBestGlobalIndividual<Umbrella>());

    SingleResult r{.knobs = knobValues(*best.front()), .found = best.front()->rawFitness(0)};
    std::tie(r.calls, r.scatter) =
        Gem::Common::standardDeviation(evaluateAnew(size, best, MIN_SOLVER_CALLS).front());
    r.fitness = Gem::Common::mean(evaluateAnew(size, best, MC_MIN_SOLVER_BEST_FITNESS).front());
    return r;
}

/** @brief The knobs of a candidate: population, parents, iterations, step width @param knobs Their values @return The text */
std::string knobText(std::vector<double> const &knobs) {
    return std::format(
        "size {:.0f}, #mu {:.0f}, iterations {:.0f}, #sigma {:.2g}",
        knobs.at(0),
        knobs.at(1),
        knobs.at(2),
        knobs.at(3)
    );
}

/******************************************************************************/
/** A point the figure names */
struct NamedPoint {
    PlotMarker marker;   ///< the point and its letter
    std::string meaning; ///< what the letter stands for
};

/** @brief The points that still form a front @param points All points @return They, by their calls */
std::vector<CheckedPoint> confirmedFront(std::vector<CheckedPoint> const &points) {
    std::vector<CheckedPoint> front;
    std::ranges::copy_if(points, std::back_inserter(front), &CheckedPoint::confirmed);
    return front;
}

/**
 * @brief The points the figure names: four spread evenly along the front, and the result of the single
 * criterion, if some sub-run reached its target in every evaluation
 * @param size The size of the run @param front The front, evaluated anew
 * @param single The single criterion's result @return The points
 */
std::vector<NamedPoint> namedPoints(
    RunSize const &size,
    std::vector<CheckedPoint> const &front,
    SingleResult const &single
) {
    std::vector<NamedPoint> named;
    constexpr std::size_t N_NAMED = 4;
    const std::size_t n_named = std::min(N_NAMED, front.size());
    for(std::size_t i = 0; i < n_named; ++i) {
        auto const &p = front[n_named < 2 ? 0 : i * (front.size() - 1) / (n_named - 1)];
        named.push_back(
            {.marker =
                 {.x = p.found.calls,
                  .y = p.mean,
                  .colour = Color::BLUE,
                  .size = 1.5,
                  .label = std::string(1, static_cast<char>('A' + i))},
             .meaning = knobText(p.found.knobs)}
        );
    }
    if(std::isfinite(single.calls)) {
        named.push_back(
            {.marker =
                 {.x = single.calls,
                  .y = size.fitness_target,
                  .shape = Marker::CLOSED_STAR,
                  .colour = Color::RED,
                  .size = 3.,
                  .label = "S"},
             .meaning = std::format("calls per success for {}", size.fitness_target)}
        );
    }
    return named;
}

/**
 * @brief A series of the figure. All series of a pad with error bars are graphs with errors; an error
 * of 0 shows no bar
 * @param name Its legend entry @param mode Points or a line @param colour Its colour
 * @return Its spec
 */
GPlotSpec series(std::string name, GraphPlotMode mode, Color colour) {
    GPlotSpec spec(PlotKind::GRAPH_2D_ERR);
    spec.name = std::move(name);
    spec.columns = {"calls", "calls_error", "fitness", "fitness_error"};
    spec.plot_mode = mode;
    spec.line_colour = colour;
    return spec;
}

/** @brief The series of all candidates, which carries the axes @param title The title @return It */
GPlotSpec cloudSpec(std::string const &title) {
    GPlotSpec spec = series("every candidate of the search", GraphPlotMode::SCATTER, Color::GREY);
    spec.pad_title = title;
    spec.x_label = "solver calls of a run";
    spec.y_label = "mean best fitness";
    spec.x_log = true;
    spec.y_log = true;
    spec.legend = LegendPosition::OUTSIDE_RIGHT; // room for the knobs of the named points
    return spec;
}

/**
 * @brief Draws effort against quality: every candidate, the front as found, its points evaluated anew
 * with their scatter, the front these form, the knobs of four of its points, and the result of the
 * single criterion
 * @param size The size of the run @param candidates Every candidate of the search
 * @param points The points of the front, by their calls @param single The single criterion's result
 */
void drawFigure(
    RunSize const &size,
    std::set<Candidate> const &candidates,
    std::vector<CheckedPoint> const &points,
    SingleResult const &single
) {
    const std::string title = "Effort and quality of an evolutionary algorithm";
    GDataLog log(title, 1, 1);
    log.setShowCanvasLabel(false);
    log.setCanvasDimensions(1800, 1000);

    //! [effort-quality-figure]
    GPlotSpec cloud = cloudSpec(title);
    GPlotSpec found =
        series("the front as the search found it", GraphPlotMode::CURVE, Color::ORANGE);
    found.line_style = LineStyle::SHORT_DASHED;
    found.line_width = 2;
    GPlotSpec const anew =
        series("its points evaluated anew, with scatter", GraphPlotMode::SCATTER, Color::BLUE);
    GPlotSpec confirmed = series("the front these points form", GraphPlotMode::CURVE, Color::BLUE);
    confirmed.line_width = 3;
    //! [effort-quality-figure]

    // Each named point is a letter in the pad, whose meaning is an entry of the legend
    auto const front = confirmedFront(points);
    auto const named = namedPoints(size, front, single);
    for(auto const &n : named) {
        cloud.markers.push_back(n.marker);
    }

    const auto cloud_id = log.declareSeries(cloud);
    const auto found_id = log.overlaySeries(cloud_id, found);
    const auto anew_id = log.overlaySeries(cloud_id, anew);
    const auto confirmed_id = log.overlaySeries(cloud_id, confirmed);
    for(auto const &[marker, meaning] : named) {
        const auto id = log.overlaySeries(
            cloud_id,
            series(marker.label + ": " + meaning, GraphPlotMode::SCATTER, marker.colour)
        );
        log.append(id, marker.x, 0., marker.y, 0.);
    }
    for(auto const &c : candidates) {
        log.append(cloud_id, c.calls, 0., c.fitness, 0.);
    }
    for(auto const &p : points) {
        log.append(found_id, p.found.calls, 0., p.found.fitness, 0.);
        log.append(anew_id, p.found.calls, 0., p.mean, p.scatter);
    }
    for(auto const &p : front) {
        log.append(confirmed_id, p.found.calls, 0., p.mean, 0.);
    }
    log.writeToFile("effort-quality-front.C", PlotBackend::ROOT);
}

/**
 * @brief Prints how far each point of the front moved, and the result of the single criterion
 * @param size The size of the run @param n_candidates The number of candidates searched
 * @param points The points of the front @param single The single criterion's result
 */
void printResult(
    RunSize const &size,
    std::size_t n_candidates,
    std::vector<CheckedPoint> const &points,
    SingleResult const &single
) {
    std::cout << std::format(
        "\neffort_quality_front: {} candidates of {} sub-runs each, {} on the front, {} of them "
        "still when evaluated anew ({} evaluations each)\n"
        "   calls     found      anew   scatter  anew/found  shift/scatter\n",
        n_candidates,
        size.sub_runs,
        points.size(),
        std::ranges::count_if(points, &CheckedPoint::confirmed),
        size.checks
    );
    for(auto const &p : points) {
        std::cout << std::format(
            "{:8.0f} {:9.4g} {:9.4g} {:9.3g} {:11.2f} {:14.1f} {} {}\n",
            p.found.calls,
            p.found.fitness,
            p.mean,
            p.scatter,
            p.mean / p.found.fitness,
            (p.mean - p.found.fitness) / p.scatter,
            p.confirmed ? '*' : ' ',
            knobText(p.found.knobs)
        );
    }
    std::cout << std::format(
        "effort_quality_front: one criterion, calls per success for a fitness of {}: found {:.0f}, "
        "anew {:.0f} +/- {:.0f}, with {}; the mean best fitness of these settings is {:.4g}\n"
        "effort_quality_front: wrote effort-quality-front.C\n",
        size.fitness_target,
        single.found,
        single.calls,
        single.scatter,
        knobText(single.knobs),
        single.fitness
    );
}

} // anonymous namespace

/******************************************************************************/

int main(int argc, char **argv) {
    const std::vector<std::string_view> args(argv, argv + argc);
    if(args.size() > 2 || (args.size() == 2 && args[1] != "full")) {
        std::cerr << "Usage: effort_quality_front [full]\n";
        return 1;
    }
    RunSize const &size = args.size() == 2 ? FULL : SMALL;

    GGenevaInitializer const gi;
    // One consumer per process (Invariant 5): the sub-runs of all umbrellas submit to it
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = N_THREADS},
        consumerModules()
    );
    writeConfiguration(size);

    //! [effort-quality-search]
    auto const start = startUmbrella(size, MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS);
    auto const meta = metaEA(size, *start, OA::SortingMode::MU_COMMA_NU_PARETO);
    auto const monitor = std::make_shared<GCandidateMonitor>();
    meta->registerMonitor(monitor);
    meta->optimize();
    // In a Pareto mode the bests of a run are its front
    auto const points = checkFront(size, meta->getBestGlobalIndividuals<Umbrella>());
    //! [effort-quality-search]
    auto const single = searchSingleCriterion(size);

    drawFigure(size, monitor->candidates(), points, single);
    printResult(size, monitor->candidates().size(), points, single);

    // A statistical bar (Invariant 18): the search found a trade-off, and more calls buy quality
    if(points.size() < 2 || not(points.back().mean < points.front().mean)) {
        std::cerr << "effort_quality_front: the front shows no trade-off\n";
        return 1;
    }
    return 0;
}
