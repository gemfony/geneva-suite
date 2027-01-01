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
 * Every registered algorithm on problems that are hard for its arithmetic (GStressProblems.hpp): noise,
 * plateaus, single points that are NaN, infinite or a limit of the type, tiny and huge values, badly scaled
 * directions and invalid regions, over ranges that hold only a few numbers of their type, over huge
 * ones and without bounds, for all types of parameters; each run with valid settings of the algorithm
 * drawn at random. Beside them stand fixed problems: the limits of the types as bounds and as start
 * values, and those that once broke an algorithm. A newly registered algorithm enters by being
 * registered. Nothing is said about how good the result is. What holds for every run:
 *
 *   1. It ends within CASE_LIMIT, without a crash and without an exception. It may end early
 *      (earlyEnd()) only if an evaluation failed: NaN and the best value possible (failed()).
 *   2. Every parameter value evaluate() reads is finite and within its bounds, and a fixed parameter
 *      keeps its value. The start individuals are evaluated, as many as the algorithm uses
 *      (startIndividualsUsed()), except by the parameter scan, whose points are those of its scan.
 *   3. The best individual reported was evaluated, with the fitness it reports, no evaluation gave a
 *      better one, and bestGlobalFitness() is its fitness; the same agreement holds for the best of the
 *      last iteration, except of a scan whose last points all failed. With two criteria and a Pareto mode, no
 *      evaluation dominates a member of an archive without a limit; one with a limit forgets. The error
 *      estimation hands on the best it was given, and its probes are not among the bests (its class
 *      documentation): of it the best is only asked not to be worse than the start. A run whose
 *      evaluations all failed reports no best.
 *   4. The run state in a checkpoint is finite and within its limits (checkState()).
 *   5. The evaluations counted, nEvaluations(), are those the algorithm asked for, and max_evaluations is
 *      kept by them. One that the consumer repeats after an error (max_failed_retries) is not counted
 *      again, as both document.
 *   6. A run resumed from a checkpoint in the middle goes on, and 1 to 5 hold for it. How many of the
 *      evaluations came before the checkpoint is known only where every one is counted. Elsewhere (an
 *      invalid region under a policy that does not evaluate it, or repetitions after an error) the
 *      best is held against what the resumed part evaluated, and the count is not compared.
 *   7. A run resumed from its final checkpoint, under the limits it ended by, evaluates nothing.
 *   8. A second optimize() of the same object behaves as the first: 1 to 5 hold for it, and it makes as
 *      many iterations, unless a limit on evaluations or a failed evaluation ends one of the two. A run
 *      of cgd also ends when no starting point can go on, and those without a start individual are drawn
 *      anew; a run of cmaes or sepcma ends when its search cannot go on: their iterations are not
 *      compared. The archive of the bests goes on through both runs;
 *      bestGlobalFitness() starts anew, so that the two are not compared.
 *
 * The problems are drawn from a seeded engine; the random numbers of the algorithms cannot be repeated.
 * A failure therefore prints the whole case, the problem and the run as C++ text, which becomes a fixed
 * case as it is. G_STRESS_RUNS=<n> in the environment sets how many problems each algorithm gets.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "GArchiveNumbers.hpp"
#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "GRandomInputs.hpp"
#include "GStressProblems.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Fs = std::filesystem;
namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using namespace Gem::Geneva::Tests;
using Gem::Geneva::EvaluationPolicy;
using Gem::Geneva::MaxMode;

namespace {

/// The time after which a run counts as hanging; it takes a few milliseconds
constexpr std::chrono::seconds CASE_LIMIT{60};

/** How an algorithm runs on a problem */
struct StressRun {
    std::string mnemonic;
    std::string settings = "{}"; ///< The text of its settings file
    std::uint32_t max_iterations = 25;
    std::size_t n_starts = 1; ///< The start individuals: the problem's start, the others at random
    bool resume = false;      ///< Whether it is resumed from its checkpoints as well
    bool again = false;       ///< Whether the same object runs a second time
};

/**
 * @brief A run as the C++ text that makes it, in lines that Catch2 does not wrap
 * @param r The run @return The text
 */
std::string describe(StressRun const &r) {
    return std::format(
        "{{.mnemonic = \"{}\",\n .settings = R\"({})\",\n .max_iterations = {}, .n_starts = {}, "
        ".resume = {}, .again = {}}},",
        r.mnemonic,
        r.settings,
        r.max_iterations,
        r.n_starts,
        r.resume,
        r.again
    );
}

using algorithm_factory = OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>;
using algorithm_ptr = std::shared_ptr<OA::GOptimizationAlgorithmBase>;

/** @brief The factories of all registered algorithms @return They */
std::vector<std::shared_ptr<algorithm_factory>> allFactories() {
    std::vector<std::shared_ptr<algorithm_factory>> factories;
    for(auto const &provider : Gem::Geneva::oaFactoryStore()->values()) {
        factories.push_back(std::dynamic_pointer_cast<algorithm_factory>(provider));
        REQUIRE(factories.back());
    }
    REQUIRE(factories.size() >= 10);
    return factories;
}

/** @brief A fresh algorithm, set as a run says @param run The run @return It */
algorithm_ptr makeAlgorithm(StressRun const &run) {
    auto const factories = allFactories();
    auto const factory = std::ranges::find(factories, run.mnemonic, &algorithm_factory::mnemonic);
    REQUIRE(factory != factories.end());
    const Fs::path file = "settings.json"; // in the scratch directory
    std::ofstream(file) << run.settings;
    auto algorithm = (*factory)->provideWith({{"settings", file}});
    auto &settings = algorithm->settings();
    settings.max_iterations = run.max_iterations;
    settings.max_stall_iterations = 0;
    settings.n_adaption_threads = 2;
    settings.report_interval = 0;
    settings.emit_termination_reason = false;
    settings.checkpoint_interval = run.resume ? 5 : 0;
    settings.checkpoint_directory = "checkpoints";
    settings.checkpoint_overwrite = false;
    return algorithm;
}

/******************************************************************************/
/** What a run is checked against */
struct RunRecord {
    StressRun run;
    StressProblem problem;
    std::vector<point_type> starts; ///< The values of the start individuals
    std::vector<Evaluation>
        evaluations; ///< Those of the run, a resumed one's with what came before
    /**
     * The first evaluation that certainly counts for the bests: those before it, of a resumed run, may have
     * been made after the checkpoint. Only a run with 0 can compare the count.
     */
    std::size_t certain_from = 0;
    std::size_t n_earlier = 0; ///< The evaluations of an earlier run of the same object
    /// Whether the object ran before, perhaps without an evaluation; its archive goes on
    bool second = false;
    std::vector<std::string> failures; ///< What did not hold

    /** @brief The evaluations that certainly count for the bests @return They */
    [[nodiscard]] auto certain() const {
        return evaluations | std::views::drop(certain_from);
    }

    /** @brief Whether every candidate is evaluated, also one that violates the constraint @return It */
    [[nodiscard]] bool evaluatesAll() const {
        return problem.invalid_share == 0. or problem.eval_policy == EvaluationPolicy::SIMPLE;
    }
    /** @brief How many evaluations made may be repeated ones, which are not counted @return Their number */
    [[nodiscard]] std::size_t repeatedAtMost() const {
        auto const settings = boost::json::parse(run.settings);
        auto const *const retries = findMember(settings, "max_failed_retries");
        if(retries == nullptr or retries->at("value") == 0) {
            return 0;
        }
        return std::ranges::count_if(
            evaluations | std::views::drop(n_earlier),
            [&](Evaluation const &e) { return failed(e, problem.max_mode); }
        );
    }
    /** @brief Whether the run ranks by the Pareto dominance of two criteria @return It */
    [[nodiscard]] bool pareto() const {
        return problem.n_criteria > 1 and run.mnemonic == "ea" and run.settings.contains("PARETO");
    }
};

/** @brief Whether a point keeps to what the problem of a run allows @param r It @param x The point */
bool allowed(RunRecord const &r, point_type const &x) {
    bool ok = x.size() == r.problem.parameters.size();
    for(std::size_t j = 0; ok and j < x.size(); ++j) {
        auto const &par = r.problem.parameters[j];
        ok = std::isfinite(x[j]) and (not par.fixed or x[j] == r.starts.at(0).at(j));
        if(par.bounded) {
            // A floating-point range excludes its upper end, unless both ends are one number
            bool const below = par.type == NumberType::DOUBLE or par.type == NumberType::FLOAT
                                 ? x[j] < par.upper or par.lower == par.upper
                                 : x[j] <= par.upper;
            ok = ok and x[j] >= par.lower and (below or x[j] == par.lower);
        }
    }
    return ok;
}

/** @brief Point 3 with a Pareto archive @param archive Its members @param r The run */
void checkArchive(
    std::vector<std::unique_ptr<GStressIndividual>> const &archive,
    RunRecord &r,
    bool has_limit
) {
    double const sign = r.problem.max_mode == MaxMode::MAXIMIZE ? -1. : 1.;
    for(auto const &member : archive) {
        if(not member->isValid() and not r.evaluatesAll()) {
            continue; // its fitness was assigned
        }
        Evaluation const m{
            .x = member->values(),
            .f = {member->rawFitness(0), member->rawFitness(1)}
        };
        bool known = false;
        for(std::size_t k = 0; k < r.evaluations.size(); ++k) {
            auto const &e = r.evaluations[k];
            known = known or (e.x == m.x and e.f == m.f);
            bool const dominates = k >= r.certain_from and not failed(e, r.problem.max_mode) and
                                   sign * e.f[0] <= sign * m.f[0] and
                                   sign * e.f[1] <= sign * m.f[1] and e.f != m.f;
            // Values of the sigmoid may be equal where the raw ones differ
            if(dominates and not has_limit and r.problem.eval_policy != EvaluationPolicy::SIGMOID) {
                r.failures.push_back(
                    std::format(
                        "{} dominates the member {} of the archive",
                        describe(e),
                        describe(m)
                    )
                );
                return;
            }
        }
        if(not known) {
            r.failures.push_back("a member of the archive was never evaluated so: " + describe(m));
            return;
        }
    }
}

/**
 * @brief The best individual of the last iteration has the fitness bestIterationFitness() says
 * @param algorithm The algorithm, after at least one complete iteration @param r The run
 */
void checkIterationBest(OA::GOptimizationAlgorithmBase const &algorithm, RunRecord &r) {
    double const best =
        algorithm.getBestIterationIndividual<GStressIndividual>()->transformedFitness(0);
    if(best != algorithm.bestIterationFitness().transformed) {
        r.failures.push_back(
            std::format(
                "bestIterationFitness() is {}, the fitness of the best of the iteration {}",
                algorithm.bestIterationFitness().transformed,
                best
            )
        );
    }
}

/** @brief Point 3 @param algorithm The algorithm after its run @param r The run */
void checkBest(OA::GOptimizationAlgorithmBase const &algorithm, RunRecord &r) {
    auto const has_value = [&](Evaluation const &e) { return not failed(e, r.problem.max_mode); };
    std::vector<std::unique_ptr<GStressIndividual>> bests;
    try {
        bests = algorithm.getBestGlobalIndividuals<GStressIndividual>();
    }
    catch(std::exception const &e) {
        if(std::ranges::any_of(r.certain(), has_value)) {
            r.failures.push_back(std::string("no best individual: ") + e.what());
        }
        return;
    }
    if(r.pareto()) {
        checkArchive(bests, r, algorithm.settings().n_record_best_individuals != 0);
        return;
    }
    auto const &best = *bests.at(0);
    Evaluation reported{.x = best.values(), .f = {}};
    for(std::size_t k = 0; k < r.problem.n_criteria; ++k) {
        reported.f.push_back(best.rawFitness(k));
    }
    if((best.isValid() or r.evaluatesAll()) and
       std::ranges::none_of(r.evaluations, [&](Evaluation const &e) {
           return e.x == reported.x and e.f == reported.f;
       })) {
        r.failures.push_back("the best was never evaluated so: " + describe(reported));
    }
    // Before anything better is known, the best known fitness is the worst case, also where all that was
    // evaluated is the infinity beyond it
    double const known =
        std::isinf(best.transformedFitness(0)) ? best.worstCase() : best.transformedFitness(0);
    if(not r.second and algorithm.bestGlobalFitness().transformed != known) {
        r.failures.push_back(
            std::format(
                "bestGlobalFitness() is {}, the fitness of the best individual {}",
                algorithm.bestGlobalFitness().transformed,
                best.transformedFitness(0)
            )
        );
    }
    // The first evaluation of each start: a later one of the same point may give another value
    std::vector<Evaluation const *> at_starts;
    for(auto const &start : r.starts) {
        auto const at = std::ranges::find(r.evaluations, start, &Evaluation::x);
        at_starts.push_back(at == r.evaluations.end() ? nullptr : &*at);
    }
    double const sign = r.problem.max_mode == MaxMode::MAXIMIZE ? -1. : 1.;
    for(auto const &e : r.certain()) {
        bool const is_start = std::ranges::contains(at_starts, &e);
        if((r.run.mnemonic == "errors" and not is_start) or not has_value(e)) {
            continue;
        }
        double const f = r.problem.eval_policy == EvaluationPolicy::SIGMOID
                           ? best.policy()->sigmoidTransform(e.f[0])
                           : e.f[0];
        if(sign * f < sign * best.transformedFitness(0)) {
            r.failures.push_back(
                std::format(
                    "the best reported is {}, but evaluation {} of {} gave {}{}",
                    describe(reported),
                    &e - r.evaluations.data(),
                    r.evaluations.size(),
                    describe(e),
                    is_start ? " at a start" : ""
                )
            );
            break;
        }
    }
}

/******************************************************************************/
/** A number of the run state and the limits it keeps to */
struct StateLimit {
    std::string_view mnemonic;
    std::string_view member; ///< Its name in an archive
    double lowest = std::numeric_limits<double>::lowest();
    double largest = std::numeric_limits<double>::max();
};

/// The run state of the algorithms, as they archive it
constexpr double SMALLEST = std::numeric_limits<double>::denorm_min();
constexpr std::array STATE_LIMITS{
    StateLimit{.mnemonic = "sepcma", .member = "sigma_", .lowest = SMALLEST},
    StateLimit{.mnemonic = "sepcma", .member = "C_", .lowest = SMALLEST},
    StateLimit{.mnemonic = "sepcma", .member = "m_"},
    StateLimit{.mnemonic = "sepcma", .member = "p_sigma_"},
    StateLimit{.mnemonic = "sepcma", .member = "p_c_"},
    StateLimit{.mnemonic = "cmaes", .member = "sigma_", .lowest = SMALLEST},
    StateLimit{.mnemonic = "cmaes", .member = "C_"},
    StateLimit{.mnemonic = "cmaes", .member = "m_"},
    StateLimit{.mnemonic = "cmaes", .member = "p_sigma_"},
    StateLimit{.mnemonic = "cmaes", .member = "p_c_"},
    StateLimit{.mnemonic = "cmaes", .member = "gamma_", .lowest = 0.},
    StateLimit{.mnemonic = "spso2011", .member = "velocities_"},
    StateLimit{.mnemonic = "ea", .member = "global_sigma_", .lowest = 0.},
    StateLimit{.mnemonic = "ea", .member = "p_sigma_"},
    StateLimit{.mnemonic = "ea", .member = "metropolis_t_", .lowest = SMALLEST},
    StateLimit{.mnemonic = "gsa", .member = "chain_step_", .lowest = 1.},
};

/**
 * @brief Records a number of the run state that is outside its limits
 * @param r The run @param what What it is @param v The number @param lowest @param largest The limits
 */
void checkNumber(RunRecord &r, std::string_view what, double v, double lowest, double largest) {
    bool const inside = v >= lowest and v <= largest; // false for NaN
    if(not inside) {
        r.failures.push_back(std::format("{} is {}, not in [{}, {}]", what, v, lowest, largest));
    }
}

/**
 * @brief The run state an algorithm archives, looked at in its archive, because it has no accessors
 * @param algorithm The algorithm @param r The run
 */
void checkArchivedState(OA::GOptimizationAlgorithmBase const &algorithm, RunRecord &r) {
    auto const doc = boost::json::parse(algorithm.toString(Gem::Common::SerializationMode::JSON));
    for(auto const &limit : STATE_LIMITS) {
        if(limit.mnemonic != r.run.mnemonic) {
            continue;
        }
        auto const *const member = findMember(doc, std::string(limit.member));
        REQUIRE(member != nullptr);
        std::vector<double> numbers;
        collectNumbers(*member, numbers);
        CHECK_FALSE(numbers.empty());
        for(double const v : numbers) {
            checkNumber(r, limit.member, v, limit.lowest, limit.largest);
            if(r.run.mnemonic == "spso2011" and algorithm.iteration() > 0) {
                checkNumber(
                    r,
                    "a velocity after the first move",
                    v,
                    -0.2,
                    0.2
                ); // the start is wider
            }
        }
    }
}

/**
 * @brief The step widths of one type of parameter, which the EA keeps with its individuals
 * @param algorithm The algorithm @param config Its adaption configuration
 * @param groups The groups of the type @param tag The type @param r The run
 */
template <typename groups_type>
void checkStepWidths(
    OA::GOptimizationAlgorithmBase const &algorithm,
    OA::GAdaptionConfig const &config,
    groups_type const &groups,
    Genome::ChannelTag tag,
    RunRecord &r
) {
    for(auto const &individual : Gem::Tests::populationOf(algorithm)) {
        auto const sigmas = OA::readAdaptionSigmas(individual->scratch(), config, tag);
        auto sigma = sigmas.begin();
        for(auto const &group : groups) {
            if(group.has_gauss and sigma != sigmas.end()) {
                auto const &gauss = group.gauss;
                checkNumber(r, "a step width", *sigma++, gauss.min_sigma, gauss.max_sigma);
            }
        }
    }
}

/**
 * @brief Point 4: the run state an algorithm has read from a checkpoint
 * @param algorithm The algorithm @param r The run
 */
void checkState(OA::GOptimizationAlgorithmBase const &algorithm, RunRecord &r) {
    checkArchivedState(algorithm, r);
    if(auto const *const swarm = dynamic_cast<OA::GSwarmAlgorithm const *>(&algorithm)) {
        constexpr Genome::AuxKey VELOCITY = 8; // AUX_KEY_SWARM_VELOCITY of GSwarmAlgorithm.cpp
        double const largest = swarm->settings().velocity_range_fraction * (1. + 1e-12);
        for(auto const &particle : Gem::Tests::populationOf(algorithm)) {
            for(double const v : particle->scratch().metaRecords<double>(VELOCITY)) {
                checkNumber(r, "a velocity", v, -largest, largest);
            }
        }
    }
    if(auto const *const config = algorithm.adaptionConfig()) {
        using enum Genome::ChannelTag;
        checkStepWidths(algorithm, *config, config->doubleGroups(), DOUBLE, r);
        checkStepWidths(algorithm, *config, config->floatGroups(), FLOAT, r);
        checkStepWidths(algorithm, *config, config->int32Groups(), INT32, r);
    }
}

/******************************************************************************/
/**
 * @brief Runs an algorithm and checks the points 1 to 5. A run that hangs ends the program, after a
 * message that states the case.
 * @param algorithm The algorithm, ready to run @param offset The iteration it starts with
 * @param before The evaluations of the run before the checkpoint it is resumed from
 * @param recorder The recorder @param r The run
 */
void runAndCheck(
    OA::GOptimizationAlgorithmBase &algorithm,
    std::uint32_t offset,
    std::vector<Evaluation> before,
    GEvaluationRecorder const &recorder,
    RunRecord &r
) {
    std::size_t const n_recorded = recorder.evaluations().size();
    auto const ended = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    {
        const std::jthread watchdog([&r, ended] {
            if(not ended->wait_for(CASE_LIMIT)) {
                std::cerr << "A run hangs\n"
                          << describe(r.run) << '\n'
                          << describe(r.problem) << '\n'
                          << std::flush;
                std::abort();
            }
        });
        try {
            algorithm.optimize(offset);
        }
        catch(std::exception const &e) {
            r.failures.push_back(std::string("optimize() threw: ") + e.what());
        }
        ended->count_down();
    }

    r.evaluations = std::move(before);
    std::ranges::copy(
        recorder.evaluations() | std::views::drop(n_recorded),
        std::back_inserter(r.evaluations)
    );
    if(not recorder.exceptions().empty()) {
        r.failures.push_back(
            std::format(
                "evaluate() could not read its parameters, {} times: {}",
                recorder.exceptions().size(),
                recorder.exceptions().front()
            )
        );
    }
    auto const is_allowed = [&](Evaluation const &e) { return allowed(r, e.x); };
    if(auto const bad = std::ranges::find_if_not(r.evaluations, is_allowed);
       bad != r.evaluations.end()) {
        r.failures.push_back(
            "a point is not finite, out of bounds or not fixed: " + describe(*bad)
        );
    }
    if(algorithm.earlyEnd() and std::ranges::none_of(r.evaluations, [&](Evaluation const &e) {
           return failed(e, r.problem.max_mode);
       })) {
        r.failures.push_back(
            "the run ended early without a failed evaluation: " + *algorithm.earlyEnd()
        );
    }
    std::size_t const made = r.evaluations.size() - r.n_earlier;
    std::size_t const made_once = made - r.repeatedAtMost();
    auto const counted = algorithm.nEvaluations();
    bool const comparable = r.certain_from == 0;
    if(comparable and (counted < made_once or (r.evaluatesAll() and counted > made))) {
        r.failures.push_back(
            std::format("{} evaluations counted, {} to {} made", counted, made_once, made)
        );
    }
    if(auto const limit = algorithm.settings().max_evaluations;
       limit != 0 and (counted > limit or (comparable and made_once > limit))) {
        r.failures.push_back(
            std::format(
                "{} evaluations, {} of them counted, the limit is {}",
                made_once,
                counted,
                limit
            )
        );
    }
    if(r.failures.empty()) {
        checkBest(algorithm, r);
        // An iteration that broke off leaves no bests of its own, nor does a resumed run at its limit, nor
        // an iteration of a scan none of whose points has a value
        bool const only_gaps =
            r.run.mnemonic == "ps" and
            std::ranges::none_of(algorithm, [](auto const &ind) { return ind->is_processed(); });
        if(not algorithm.earlyEnd() and algorithm.iteration() > offset and not only_gaps) {
            checkIterationBest(algorithm, r);
        }
    }
}

/**
 * @brief The checkpoint of the middle of a run: the last one before the final one
 * @return The file and its iteration, none if the run wrote no such checkpoint
 */
std::optional<Fs::path> middleCheckpoint() {
    std::optional<Fs::path> middle;
    std::uint32_t last = 0;
    if(not Fs::exists("checkpoints")) {
        return middle;
    }
    for(auto const &entry : Fs::directory_iterator("checkpoints")) {
        // checkpoint-<mnemonic>-<iteration>-<fitness>-<base name>
        std::string const name = entry.path().filename().string();
        std::string const iteration = name.substr(name.find('-', name.find('-') + 1) + 1);
        if(iteration.starts_with("final")) {
            continue;
        }
        auto const i = static_cast<std::uint32_t>(std::stoul(iteration));
        if(not middle or i > last) {
            middle = entry.path();
            last = i;
        }
    }
    return middle;
}

/** @brief The final checkpoint of a run @return The file, none if the run wrote no such checkpoint */
std::optional<Fs::path> finalCheckpoint() {
    if(Fs::exists("checkpoints")) {
        for(auto const &entry : Fs::directory_iterator("checkpoints")) {
            if(entry.path().filename().string().contains("-final-")) {
                return entry.path();
            }
        }
    }
    return std::nullopt;
}

/** @brief Point 2, the starts @param n_used How many the algorithm uses @param r Its new run */
void checkStarts(std::size_t n_used, RunRecord &r) {
    if(r.run.mnemonic == "ps" or not r.evaluatesAll()) {
        return;
    }
    for(std::size_t k = 0; k < std::min(r.starts.size(), n_used); ++k) {
        if(not std::ranges::contains(r.evaluations, r.starts[k], &Evaluation::x)) {
            r.failures.push_back(std::format("start individual {} was not evaluated", k));
        }
    }
}

/**
 * @brief Point 7 @param file The final checkpoint @param recorder The recorder @param r The run
 */
void checkFinished(Fs::path const &file, GEvaluationRecorder const &recorder, RunRecord &r) {
    algorithm_ptr const finished = makeAlgorithm(r.run);
    finished->settings().checkpoint_interval = 0;
    std::size_t const n_before = recorder.evaluations().size();
    try {
        finished->loadCheckpoint(file);
        finished->optimize(finished->iteration() + 1);
    }
    catch(std::exception const &e) {
        r.failures.push_back(std::string("resumed from the final checkpoint: ") + e.what());
    }
    if(std::size_t const n = recorder.evaluations().size() - n_before; n != 0) {
        r.failures.push_back(
            std::format("resumed from the final checkpoint: {} further evaluations", n)
        );
    }
}

/**
 * @brief Point 8
 * @param algorithm The algorithm after its first run @param recorder The recorder
 * @param r The first run, which becomes the second
 */
void checkAgain(
    OA::GOptimizationAlgorithmBase &algorithm,
    GEvaluationRecorder const &recorder,
    RunRecord &r
) {
    bool const first_ended_early = algorithm.earlyEnd().has_value();
    auto const iterations = algorithm.iteration();
    algorithm.settings().checkpoint_interval = 0;
    r.n_earlier = r.evaluations.size();
    r.second = true;
    runAndCheck(algorithm, 0, r.evaluations, recorder, r);
    // These two end by a criterion of their own as well: when nothing they can do changes a parameter
    bool const ends_itself =
        r.run.mnemonic == "cgd" or r.run.mnemonic == "cmaes" or r.run.mnemonic == "sepcma";
    if(not ends_itself and algorithm.settings().max_evaluations == 0 and not first_ended_early and
       not algorithm.earlyEnd() and algorithm.iteration() != iterations) {
        r.failures.push_back(
            std::format("{} iterations, the first run made {}", algorithm.iteration(), iterations)
        );
    }
    for(auto &failure : r.failures) {
        failure.insert(0, "second run: ");
    }
}

/**
 * @brief Runs an algorithm on a problem, again from its checkpoints, and a second time, as the run says
 * @param run The run @param problem The problem @return What did not hold, empty if everything did
 */
std::vector<std::string> failuresOf(StressRun const &run, StressProblem const &problem) {
    auto const recorder = GEvaluationRecorder::create(problem);
    RunRecord r{.run = run, .problem = problem, .starts = {}, .evaluations = {}, .failures = {}};
    algorithm_ptr const algorithm = makeAlgorithm(run);
    try {
        for(std::size_t k = 0; k < run.n_starts; ++k) {
            auto individual = std::make_unique<GStressIndividual>(*recorder);
            if(k > 0) {
                individual->randomInit(Gem::Geneva::ActivityMode::ADAPTED);
            }
            r.starts.push_back(individual->values());
            algorithm->push_back(std::move(individual));
        }
    }
    catch(std::exception const &e) {
        return {std::string("the problem was refused: ") + e.what()};
    }
    Fs::remove_all("checkpoints");
    std::size_t const n_starts_used = algorithm->startIndividualsUsed().n; // it may grow
    runAndCheck(*algorithm, 0, {}, *recorder, r);
    checkStarts(n_starts_used, r);
    if(auto const file = finalCheckpoint(); file and r.failures.empty()) {
        checkFinished(*file, *recorder, r);
    }
    if(run.again and r.failures.empty()) {
        RunRecord second = r;
        checkAgain(*algorithm, *recorder, second);
        r.failures = second.failures;
    }
    auto const checkpoint = middleCheckpoint();
    if(not r.failures.empty() or not checkpoint) {
        return r.failures;
    }

    algorithm_ptr const resumed = makeAlgorithm(run);
    resumed->settings().checkpoint_interval = 0;
    try {
        resumed->loadCheckpoint(*checkpoint);
        checkState(*resumed, r);
    }
    catch(std::exception const &e) {
        r.failures.push_back(std::string("the checkpoint was not read: ") + e.what());
        return r.failures;
    }
    // Which evaluations came before the checkpoint is known where every one is counted
    std::vector<Evaluation> before = r.evaluations;
    if(r.evaluatesAll() and r.repeatedAtMost() == 0) {
        before.resize(std::min<std::size_t>(before.size(), resumed->nEvaluations()));
    }
    else {
        r.certain_from = before.size();
    }
    runAndCheck(*resumed, resumed->iteration() + 1, std::move(before), *recorder, r);
    for(auto &failure : r.failures) {
        failure.insert(0, "resumed: ");
    }
    return r.failures;
}

/**
 * @brief Runs a case and reports it with its whole description and what was logged if it fails
 * @param run The run @param problem The problem
 */
void check(StressRun const &run, StressProblem const &problem) {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    // Said beforehand, so that the report of a crash states the case as well
    INFO(describe(run) << '\n' << describe(problem));
    auto const failures = failuresOf(run, problem);
    if(failures.empty()) {
        CHECK(failures.empty()); // counts the case
        return;
    }
    for(auto const &failure : failures) {
        UNSCOPED_INFO("- " << failure);
    }
    for(auto const &message : log->messages()) {
        UNSCOPED_INFO("log: " << message);
    }
    FAIL_CHECK("the run broke what must hold for every algorithm");
}

/******************************************************************************/
/** Collects the settings of a file, each by its path */
class GSettingsText {
public:
    /** @brief Sets a value @param path The path of the key, a/b @param value The value */
    template <typename T>
    void set(std::string_view path, T const &value) {
        boost::json::object *at = &root_;
        for(auto slash = path.find('/'); slash != std::string_view::npos; slash = path.find('/')) {
            auto &next = (*at)[path.substr(0, slash)];
            if(not next.is_object()) {
                next.emplace_object();
            }
            at = &next.get_object();
            path.remove_prefix(slash + 1);
        }
        (*at)[path] = boost::json::object{{"value", boost::json::value_from(value)}};
    }
    /** @brief Sets a list @param key The key @param values Its entries */
    void setList(std::string_view key, std::vector<std::string> const &values) {
        root_[key] = boost::json::object{{"value", boost::json::value_from(values)}};
    }
    /** @return The text of the file, one key per line, so that a failure prints it in short lines */
    [[nodiscard]] std::string text() const {
        return lines_(root_, 1);
    }

private:
    /** @brief The keys of an object, each on a line, a group with its keys below it */
    static std::string lines_(boost::json::object const &keys, std::size_t depth) {
        std::string text = "{";
        for(auto const &[key, value] : keys) {
            text += text.size() > 1 ? ",\n" : "\n";
            text += std::string(depth, ' ') + boost::json::serialize(key) + ": ";
            text += value.as_object().contains("value") ? boost::json::serialize(value)
                                                        : lines_(value.as_object(), depth + 1);
        }
        return text + "}";
    }

    boost::json::object root_;
};

/**
 * @brief Random valid settings of an algorithm: small, now and then the smallest it accepts. An
 * algorithm not named here runs with its defaults.
 * @param engine The engine @param mnemonic The algorithm @param problem The problem it will run on
 * @return The text of the settings file
 */
// NOLINTBEGIN(readability-function-size): a table, one block per algorithm
std::string
randomSettings(engine_type &engine, std::string const &mnemonic, StressProblem const &problem) {
    GSettingsText s;
    bool const smallest = chance(engine, 0.2);
    auto const size = [&](std::size_t lo, std::size_t hi) {
        return smallest ? lo : uniformInt<std::size_t>(engine, lo, hi);
    };
    auto const real = [&](double lo, double hi) { return uniform(engine, lo, hi); };
    auto const magnitude = [&](double lo, double hi) { return std::pow(10., real(lo, hi)); };
    auto const one_of = [&](std::vector<std::string> const &names) {
        return names.at(uniformInt<std::size_t>(engine, 0, names.size() - 1));
    };
    auto const flag = [&] { return chance(engine, 0.5); };

    s.set("submission/max_failed_retries", uniformInt(engine, 0, 2));
    std::size_t const n_bests = std::array{0, 1, 10}.at(uniformInt<std::size_t>(engine, 0, 2));
    s.set("n_record_best_individuals", n_bests);
    if(mnemonic == "acor") {
        auto const archive = size(2, 12);
        s.set("archive_size", archive);
        s.set("n_ants", size(1, archive));
        s.set("q", magnitude(-4., 1.));
        s.set("xi", magnitude(-2., 1.));
    }
    else if(mnemonic == "ea") {
        auto const parents = size(1, 4);
        s.set("population/n_parents", parents);
        s.set("population/size", parents + size(parents, 10));
        s.set(
            "sorting_mode",
            one_of(
                {"MU_PLUS_NU_SINGLE",
                 "MU_COMMA_NU_SINGLE",
                 "MU_COMMA_NU_KEEP_BEST_SINGLE",
                 "METROPOLIS_SINGLE",
                 "MU_PLUS_NU_PARETO",
                 "MU_COMMA_NU_PARETO"}
            )
        );
        s.set("step_control", one_of({"SELF_ADAPT", "SELF_ADAPT_SCALED", "ONE_FIFTH", "CSA"}));
        s.set("parent_choice", one_of({"RANDOM", "BY_RANK"}));
        s.set("recombine_sigma", flag());
        s.set("amalgamation_probability", flag() ? 0. : real(0., 1.));
        s.set("learning_rate_c", magnitude(-1., 1.));
        s.set("stall_counter_threshold", uniformInt(engine, 0, 3));
        s.set("metropolis_temperature", magnitude(-300., 300.));
        s.set("metropolis_cooling", real(0.01, 0.99));
        if(chance(engine, 0.2)) {
            s.set("population_growth/growth_rate", 2);
            s.set("population_growth/max_population_size", 30);
        }
    }
    else if(mnemonic == "swarm") {
        s.set("neighborhoods/count", size(1, 4));
        s.set("neighborhoods/members", size(2, 5));
        for(auto const *const factor : {"c_personal", "c_neighborhood", "c_global", "c_velocity"}) {
            s.set(factor, real(0., 3.));
        }
        s.set("velocity_range_fraction", real(0.001, 1.));
        s.set("update_rule", one_of({"LINEAR", "CLASSIC"}));
        s.set("random_fill_up", flag());
        s.set("repulsion_threshold", uniformInt(engine, 0, 3));
    }
    else if(mnemonic == "spso2011") {
        s.set("swarm_size", size(2, 12));
        s.set("n_informed", size(1, 5));
    }
    else if(mnemonic == "sepcma") {
        auto const lambda = size(4, 12);
        s.set("lambda", lambda);
        s.set("mu", size(1, lambda));
        s.set("use_diagonal_cma", flag());
        s.set("initial_sigma", magnitude(-6., 1.));
    }
    else if(mnemonic == "cmaes") {
        s.set("lambda", size(4, 12));
        s.set("initial_sigma", magnitude(-6., 1.));
    }
    else if(mnemonic == "gsa") {
        s.set("n_chains", size(1, 5));
        s.set("qv", smallest ? 1. : real(1., 2.99));
        s.set("qa", smallest ? 1. : real(-10., 3.));
        s.set("t0", flag() ? 0. : magnitude(-6., 6.));
        s.set("reannealing_threshold", uniformInt(engine, 0, 5));
        s.set("cooling_timescale", smallest ? 1. : real(1., 10.));
        s.set("cooling", one_of({"TSALLIS", "GEOMETRIC"}));
        s.set("alpha", real(0.01, 0.99));
    }
    else if(mnemonic == "nm") {
        s.set("n_simplices", size(1, 3));
        s.set("alpha", real(0.1, 3.));
        s.set("gamma", real(1.01, 5.));
        s.set("rho", real(0.01, 0.99));
        s.set("sigma", real(0.01, 0.99));
        s.set("initial_edge", magnitude(-6., 1.));
        s.set("rebuild_threshold", uniformInt(engine, 0, 3));
    }
    else if(mnemonic == "cgd") {
        s.set("n_starting_points", size(1, 3));
        s.set("finite_step", magnitude(-9., 3.));
        s.set("first_step", magnitude(-9., 3.));
        s.set(
            "direction_rule",
            one_of(
                {"CONJUGATE_PR_PLUS",
                 "STEEPEST_DESCENT",
                 "CONJUGATE_FR",
                 "CONJUGATE_HS",
                 "CONJUGATE_DY",
                 "LBFGS"}
            )
        );
        s.set("lbfgs_memory", size(1, 5));
        s.set("central_differences", flag());
    }
    else if(mnemonic == "errors") {
        s.set("result_file", nullptr);
        auto const mode = one_of({"DIAGONAL", "FULL", "MINOS"});
        s.set("mode", mode);
        s.set("error_definition", magnitude(-6., 6.));
        s.set("first_step", magnitude(-6., 3.));
        s.set("ellipse_check", flag());
        auto const n_fp = std::ranges::count_if(problem.parameters, [](StressParameter const &p) {
            return p.type <= NumberType::FLOAT and not p.fixed;
        });
        if(n_fp > 1 and mode != "DIAGONAL" and chance(engine, 0.3)) {
            s.setList("contour_pairs", {"0,1"});
            s.set("contour_points", 4);
        }
    }
    else if(mnemonic == "ps") {
        s.set("population/size", size(1, 20));
        s.set("scan_mode", one_of({"RANDOM", "GRID", "AROUND_START"}));
        s.set("scan_sigma", magnitude(-6., 1.));
        s.set("scan_sigma_absolute", flag());
        s.set("scan_flip_probability", real(0., 1.));
    }
    // MINOS and contours cannot state their evaluations; the largest first iteration here has fewer than 300
    if(chance(engine, 0.3) and not s.text().contains("MINOS") and
       not s.text().contains("contour")) {
        s.set("max_evaluations", uniformInt(engine, 300, 600));
    }
    return s.text();
}
// NOLINTEND(readability-function-size)

/******************************************************************************/
/**
 * @brief Problems of one parameter with the limits of a floating-point type as bounds and starts
 * @return The problems, each a bowl without noise
 */
template <typename T>
std::vector<StressProblem> floatingPointLimits() {
    using limits = std::numeric_limits<T>;
    constexpr auto TYPE = std::is_same_v<T, double> ? NumberType::DOUBLE : NumberType::FLOAT;
    constexpr T MAX = limits::max();
    constexpr T MIN = limits::min();
    constexpr T DENORM = limits::denorm_min();
    std::vector<StressProblem> problems;
    auto const add = [&problems](bool bounded, T lower, T upper, T start) {
        problems.push_back(
            {.parameters = {
                 {.type = TYPE, .bounded = bounded, .lower = lower, .upper = upper, .start = start}
             }}
        );
    };
    std::vector<std::pair<T, T>> const ranges{
        {T(0), MAX},
        {limits::lowest(), T(0)},
        {-MAX / 2, MAX / 2},
        {std::nextafter(MAX / 2, T(0)), MAX / 2},
        {T(0), MIN},
        {MIN, 2 * MIN},
        {DENORM, MIN},
        {T(0), DENORM},
        {-DENORM, DENORM},
    };
    for(auto const &[lower, upper] : ranges) {
        T const largest = std::nextafter(upper, lower);
        add(true, lower, upper, lower);
        if(largest != lower) {
            add(true, lower, upper, largest);
        }
    }
    for(T const start : {MAX / 2, -MAX / 2, MIN, DENORM}) { // beyond them the builder refuses
        add(false, T(-1), T(1), start);
    }
    return problems;
}

/**
 * @brief Problems with the limits of int32 as bounds and starts, beside a double, which the
 * algorithms that move only floating-point parameters need
 * @return The problems, each a bowl without noise
 */
std::vector<StressProblem> integerLimits() {
    constexpr double MIN = std::numeric_limits<std::int32_t>::min();
    constexpr double MAX = std::numeric_limits<std::int32_t>::max();
    std::vector<StressProblem> problems;
    for(auto const &[lower, upper] :
        {std::pair{MIN, MAX}, std::pair{MIN, MIN + 1.}, std::pair{MAX - 1., MAX}}) {
        for(double const start : {lower, upper}) {
            problems.push_back(
                {.parameters = {
                     {.lower = -5., .upper = 5., .start = 4.},
                     {.type = NumberType::INT32, .lower = lower, .upper = upper, .start = start}
                 }}
            );
        }
    }
    return problems;
}

/** @brief Small settings of an algorithm @param mnemonic The algorithm @return The text of its file */
std::string smallSettings(std::string const &mnemonic) {
    GSettingsText s;
    if(mnemonic == "acor") {
        s.set("archive_size", 8);
        s.set("n_ants", 4);
    }
    else if(mnemonic == "ea") {
        s.set("population/size", 8);
    }
    else if(mnemonic == "errors") {
        s.set("result_file", nullptr);
    }
    else if(mnemonic == "ps") {
        s.set("population/size", 10);
    }
    else if(mnemonic == "spso2011") {
        s.set("swarm_size", 8);
    }
    else if(mnemonic == "swarm") {
        s.set("neighborhoods/count", 2);
        s.set("neighborhoods/members", 4);
    }
    return s.text();
}

/**
 * @brief Runs every registered algorithm on every problem, minimized and maximized, with small settings
 * @param problems The problems
 */
void runAll(std::vector<StressProblem> const &problems) {
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress");
    for(auto const &factory : allFactories()) {
        for(StressProblem problem : problems) {
            for(MaxMode const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
                problem.max_mode = mode;
                check(
                    {.mnemonic = factory->mnemonic(),
                     .settings = smallSettings(factory->mnemonic())},
                    problem
                );
            }
        }
    }
}

/**
 * @brief Runs a part of the algorithms on random problems with random settings
 * @param part The part, 0 to 2
 */
void runRandom(std::size_t part) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress");
    auto const runs =
        Gem::Common::environmentVariableAs<std::size_t>("G_STRESS_RUNS").value_or(300);
    using enum Landscape;
    auto const factories = allFactories();
    for(std::size_t a = part; a < factories.size(); a += 3) {
        for(std::size_t i = 0; i < runs; ++i) {
            auto const problem =
                randomProblem(engine, std::array{NOISE, PLATEAUS, NON_FINITE, LIMITS}.at(i % 4));
            std::string const mnemonic = factories[a]->mnemonic();
            check(
                {.mnemonic = mnemonic,
                 .settings = randomSettings(engine, mnemonic, problem),
                 .max_iterations = uniformInt<std::uint32_t>(engine, 1, 25),
                 .n_starts = chance(engine, 0.3) ? uniformInt<std::size_t>(engine, 2, 6) : 1,
                 .resume = chance(engine, 0.3),
                 .again = chance(engine, 0.3)},
                problem
            );
        }
    }
}

} // namespace

/******************************************************************************/
// Three parts of the algorithms, so that CTest runs them at the same time
TEST_CASE("every algorithm keeps its promises on hard problems (part 1)", "[hard-random-1]") {
    runRandom(0);
}
TEST_CASE("every algorithm keeps its promises on hard problems (part 2)", "[hard-random-2]") {
    runRandom(1);
}
TEST_CASE("every algorithm keeps its promises on hard problems (part 3)", "[hard-random-3]") {
    runRandom(2);
}

/******************************************************************************/
TEST_CASE("the numbers of an archive are read down to the smallest double", "[contract]") {
    // A run on values of this size holds such numbers in its state. Guards against a reader that takes them for
    // numbers out of range
    std::vector<double> numbers;
    collectNumbers(boost::json::parse(R"(["4.9406564584124654e-324", "-1.5", "inf"])"), numbers);
    double const smallest = std::numeric_limits<double>::denorm_min();
    CHECK(numbers == std::vector<double>{smallest, -1.5, std::numeric_limits<double>::infinity()});
}

TEST_CASE("every algorithm keeps its promises at the limits of the types", "[hard-limits]") {
    SECTION("double") {
        runAll(floatingPointLimits<double>());
    }
    SECTION("float") {
        runAll(floatingPointLimits<float>());
    }
    SECTION("int32") {
        runAll(integerLimits());
    }
}

/******************************************************************************/
TEST_CASE("every algorithm keeps its promises on problems that once broke one", "[hard-limits]") {
    auto const without_bounds = [](NumberType type, double start) {
        return StressParameter{
            .type = type,
            .bounded = false,
            .lower = -1.,
            .upper = 1.,
            .start = start
        };
    };
    runAll({
        // A value that does not curve: the probe of the error estimate at the farther end of the range
        // was rounded to a point behind it
        {.landscape = Landscape::PLATEAUS, .parameters = {{.start = 0.}}, .steps = 0.},
        {.landscape = Landscape::PLATEAUS, .parameters = {{.start = 0.25}}, .steps = 0.},
        // So far from the init range that a sample cannot differ from the mean: sep-CMA-ES took the
        // rounding of the mean for a step and diverged
        {.parameters =
             {without_bounds(NumberType::FLOAT, 1234500044707594240.),
              without_bounds(NumberType::FLOAT, 0.5)}},
        {.parameters =
             {without_bounds(NumberType::DOUBLE, 0.5), without_bounds(NumberType::DOUBLE, 5e20)}},
    });

    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress");
    // A worse child replaced the only parent, the start, whose better value was lost
    check(
        {.mnemonic = "ea", .settings = R"({"sorting_mode": {"value": "METROPOLIS_SINGLE"},
                         "metropolis_temperature": {"value": 1e100},
                         "population": {"n_parents": {"value": 1}, "size": {"value": 2}}})"},
        {.parameters = {{.lower = -5., .upper = 5., .start = -2.}}}
    );
    // A curvature so small that the error is infinite: the check of the ellipse evaluated infinity
    check(
        {.mnemonic = "errors",
         .settings = R"({"ellipse_check": {"value": true}, "result_file": {"value": null}})"},
        {.parameters = {{.bounded = false}}, .scale = 1e-310}
    );
    // A curvature so large that the covariance is too small to invert: MINOS and the contours read an
    // inverse that was not there
    check(
        {.mnemonic = "errors",
         .settings = R"({"mode": {"value": "MINOS"}, "error_definition": {"value": 2e-6},
                         "contour_pairs": {"value": ["0,1"]}, "result_file": {"value": null}})"},
        {.parameters = {{.start = 0.3}, {.start = 0.3}}, .scale = 1e300}
    );
    // Curvatures of 1e300 with noise: MINOS began a search at NaN, which lies in no range. About one run
    // in fifty met it
    for(std::uint64_t salt = 0; salt < 500; ++salt) {
        check(
            {.mnemonic = "errors",
             .settings = R"({"mode": {"value": "MINOS"}, "error_definition": {"value": 1.5e4},
                             "first_step": {"value": 0.5}, "result_file": {"value": null}})"},
            {.landscape = Landscape::NOISE,
             .parameters =
                 {{.start = 0.7},
                  {.start = 0.5},
                  {.bounded = false, .start = 0.7},
                  {.start = 0.576},
                  {.start = 0.85}},
             .noise = 0.66,
             .scale = 1e300,
             .salt = salt}
        );
    }
    // Values near the largest double: the weights of the penalty of cmaes became infinite
    for(int run = 0; run < 50; ++run) {
        check(
            {.mnemonic = "cmaes",
             .settings = R"({"submission": {"max_failed_retries": {"value": 1}},
                             "n_record_best_individuals": {"value": 0}, "lambda": {"value": 4},
                             "initial_sigma": {"value": 8.701350495174005E-6}})",
             .max_iterations = 23,
             .resume = true},
            {.landscape = Landscape::LIMITS,
             .parameters =
                 {{.lower = -1.5751209751734614e+306,
                   .upper = 1.3439708481172944e+214,
                   .start = -1.5751209751734614e+306},
                  {.type = NumberType::FLOAT,
                   .lower = -27723.419921875,
                   .upper = -27723.41796875,
                   .start = -27723.419921875},
                  {.type = NumberType::FLOAT,
                   .fixed = true,
                   .lower = -4.223263740539551,
                   .upper = -4.223263740539551,
                   .start = -4.223263740539551}},
             .limit_share = 0.4135548847247188,
             .scale = 1e+300,
             .conditioning = 0.001210551766727401,
             .salt = 11137386522297041879U}
        );
    }
    // One criterion under a Pareto mode, and more candidates that tie than the archive holds: the trim
    // of the archive did not end
    check(
        {.mnemonic = "ea", .settings = R"({"sorting_mode": {"value": "MU_PLUS_NU_PARETO"},
                         "n_record_best_individuals": {"value": 3},
                         "population": {"size": {"value": 8}}})"},
        {.landscape = Landscape::PLATEAUS, .parameters = {{.start = 0.5}}, .steps = 0.}
    );
    // Every value of two int32 on a grid: the scan built lists of all of them, and their number, 2^64,
    // counted as 0
    StressParameter const any_int{
        .type = NumberType::INT32,
        .lower = std::numeric_limits<std::int32_t>::min(),
        .upper = std::numeric_limits<std::int32_t>::max()
    };
    check(
        {.mnemonic = "ps",
         .settings = R"({"scan_mode": {"value": "GRID"}, "population": {"size": {"value": 5}},
                         "max_evaluations": {"value": 60}})",
         .resume = true},
        {.parameters = {{.start = 0.5}, any_int, any_int}}
    );
}

/******************************************************************************/
TEST_CASE("a start without room for a step is refused", "[hard-limits]") {
    // Without bounds a step from there leaves the type: algorithms evaluated infinity or NaN
    auto const check = []<typename T>(std::type_identity<T>) {
        constexpr T MAX = std::numeric_limits<T>::max();
        auto const build = [](T lower, T upper, T start) {
            Genome::GGenomeBuilder builder;
            builder.add<T>(Genome::Unbounded<T>{.init_range = {lower, upper}}).init(start);
            static_cast<void>(builder.build());
        };
        for(T const start : {MAX, std::numeric_limits<T>::lowest(), std::nextafter(MAX / 2, MAX)}) {
            CAPTURE(start);
            CHECK_THROWS_WITH(
                build(T(-1), T(1), start),
                Catch::Matchers::ContainsSubstring("has no bounds and starts at")
            );
        }
        CHECK_NOTHROW(build(T(-1), T(1), MAX / 2));
        CHECK_NOTHROW(build(T(-1), T(1), -MAX / 2));
    };
    check(std::type_identity<double>{});
    check(std::type_identity<float>{});
}

/******************************************************************************/
TEST_CASE("a problem without a floating-point parameter runs or is refused", "[hard-limits]") {
    // The algorithms that move integers run; the others say what they need, before any evaluation
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress");
    StressProblem const problem{
        .parameters = {
            {.type = NumberType::INT32, .lower = -10., .upper = 10., .start = 4.},
            {.type = NumberType::BOOL}
        }
    };
    for(auto const &factory : allFactories()) {
        std::string const mnemonic = factory->mnemonic();
        CAPTURE(mnemonic);
        StressRun const run{.mnemonic = mnemonic, .settings = smallSettings(mnemonic)};
        if(mnemonic == "ea" or mnemonic == "ps") {
            check(run, problem);
            continue;
        }
        auto const recorder = GEvaluationRecorder::create(problem);
        auto const algorithm = makeAlgorithm(run);
        algorithm->push_back(std::make_unique<GStressIndividual>(*recorder));
        CHECK_THROWS_WITH(
            algorithm->optimize(),
            Catch::Matchers::ContainsSubstring("floating point parameters")
        );
        CHECK(recorder->evaluations().empty());
    }
}

/******************************************************************************/
TEST_CASE("a case is printed in lines that are not wrapped", "[hard-limits]") {
    // Catch2 breaks a line at 80 columns, also inside a number: such a case could not be copied
    constexpr std::size_t WIDEST = 76; // Catch2 indents by two
    engine_type engine(propertySeed());
    for(auto const &factory : allFactories()) {
        for(std::size_t i = 0; i < 50; ++i) {
            auto const problem = randomProblem(engine, Landscape::NON_FINITE);
            StressRun const run{
                .mnemonic = factory->mnemonic(),
                .settings = randomSettings(engine, factory->mnemonic(), problem)
            };
            for(auto const line :
                std::views::split(describe(run) + "\n" + describe(problem), '\n')) {
                INFO(std::string_view(line));
                CHECK(std::ranges::size(line) <= WIDEST);
            }
        }
    }
}
