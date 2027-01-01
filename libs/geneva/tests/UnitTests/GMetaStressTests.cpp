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
 * The in-process meta-optimization on hard sub-problems (GStressProblems.hpp): one candidate evaluated
 * alone, for each target, and a small GMetaEvolutionaryAlgorithm that evaluates several at once. The
 * sub-runs are short. The recorder sees every evaluation of the sub-problem, so that the value of a
 * candidate is known:
 *
 *   - an exception leaves neither a candidate that had values nor the meta-run;
 *   - every parameter value a sub-problem reads is finite and within its bounds;
 *   - a candidate's best fitness is the mean of the bests its sub-runs evaluated, negated for a
 *     sub-problem that is maximized; its solver calls are those made;
 *   - with the target MIN_SOLVER_CALLS its value is the calls of all sub-runs divided by the number of
 *     those that reached the fitness target, and the worst case if none did;
 *   - with a target that counts calls no failure of a sub-run is an error of the candidate; with
 *     BEST_FITNESS only a sub-run without any value is;
 *   - the best candidate of the meta-run has the best value of all its sub-runs.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "GRandomInputs.hpp"
#include "GStressProblems.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using namespace Gem::Geneva::Tests;
using Gem::Geneva::EvaluationPolicy;
using Gem::Geneva::MaxMode;

namespace {

using candidate_type = Gem::Geneva::Individuals::GMetaOptimizerIndividualT<GStressIndividual>;

/// The evaluations of a complete sub-run at the start of the knobs: a parent, three times five children
constexpr std::size_t COMPLETE_RUN = 16;

/**
 * @brief The start candidate of a meta-optimization, with its files in the working directory: sub-runs
 * of three iterations, with one parent among six
 * @param recorder The recorder, which holds the sub-problem @param target The target
 * @param n_runs The number of sub-runs @param fitness_target The fitness target; none: one that no
 * sub-problem reaches, so that a sub-run makes all its iterations
 * @return The candidate
 */
std::unique_ptr<candidate_type> startCandidate(
    GEvaluationRecorder const &recorder,
    std::string_view target,
    std::size_t n_runs = 1,
    std::optional<double> fitness_target = std::nullopt
) {
    std::ofstream("sub_ea.json") << R"({"max_iterations": {"value": 3},
        "max_stall_iterations": {"value": 0}, "n_adaption_threads": {"value": 1}})";
    std::ofstream("tuning.json") << R"({"knobs": [
        {"file": "sub_ea.json", "key": "population/n_parents", "type": "int",
         "lower": 1, "upper": 3, "init": 1},
        {"file": "sub_ea.json", "key": "population/size", "type": "int",
         "lower": 6, "upper": 12, "init": 6}]})";
    std::ofstream("sub_problem.json")
        << std::format(R"({{"recorder": {{"value": {}}}}})", recorder.id());
    bool const maximized = recorder.problem().max_mode == MaxMode::MAXIMIZE;
    std::ofstream("candidate.json") << std::format(
        R"({{"n_runs_per_candidate": {{"value": {}}}, "fitness_target": {{"value": {}}},
             "meta_optimization_target": {{"value": "{}"}}, "tuning_file": {{"value": "tuning.json"}},
             "sub_individual_config": {{"value": "sub_problem.json"}},
             "sub_adaption_config": {{"value": ""}},
             "sub_ea_config": {{"value": "sub_ea.json"}}}})",
        n_runs,
        std::format("{:.17g}", fitness_target.value_or(maximized ? 1e308 : -1e308)),
        target
    );
    return Genome::GIndividualFactoryT<candidate_type>("candidate.json").get_as<candidate_type>();
}

/** @brief Whether an evaluation of a sub-problem failed @param r The recorder @return Whether one did */
bool anyFailed(GEvaluationRecorder const &r) {
    return std::ranges::any_of(r.evaluations(), [&](Evaluation const &e) {
        return failed(e, r.problem().max_mode);
    });
}

/**
 * @brief The best value among evaluations, as a meta-fitness: negated if the problem is maximized
 * @param mode The direction of the problem @param evaluations The evaluations
 * @return It, if there is one
 */
template <typename range_type>
std::optional<double> bestOf(MaxMode mode, range_type const &evaluations) {
    double const sign = mode == MaxMode::MAXIMIZE ? -1. : 1.;
    std::optional<double> best;
    for(Evaluation const &e : evaluations) {
        if(not failed(e, mode)) {
            best = std::min(best.value_or(sign * e.f[0]), sign * e.f[0]);
        }
    }
    return best;
}

/** @brief The best value a recorder has seen, as a meta-fitness @param r It @return The value */
std::optional<double> bestOf(GEvaluationRecorder const &r) {
    return bestOf(r.problem().max_mode, r.evaluations());
}

/**
 * @brief The mean of the best values of the sub-runs, which follow one another, each complete
 * @param r The recorder @return It
 */
double meanOfBests(GEvaluationRecorder const &r) {
    std::vector<double> bests;
    std::span<Evaluation const> const all = r.evaluations();
    for(std::size_t from = 0; from < all.size(); from += COMPLETE_RUN) {
        auto const sub_run = all.subspan(from, std::min(COMPLETE_RUN, all.size() - from));
        bests.push_back(bestOf(r.problem().max_mode, sub_run).value_or(NAN));
    }
    return Gem::Common::mean(bests);
}

/** @brief Whether every point read is finite, in its bounds @param r The recorder @return It */
bool allInBounds(GEvaluationRecorder const &r) {
    auto const &parameters = r.problem().parameters;
    return r.exceptions().empty() and
           std::ranges::all_of(r.evaluations(), [&](Evaluation const &e) {
               for(std::size_t j = 0; j < e.x.size(); ++j) {
                   auto const &p = parameters.at(j);
                   if(not std::isfinite(e.x[j]) or
                      (p.bounded and (e.x[j] < p.lower or e.x[j] > p.upper))) {
                       return false;
                   }
               }
               return true;
           });
}

/**
 * @brief A random sub-problem with one criterion and without the sigmoid, which gives
 * a candidate another value than its sub-problem
 * @param engine The engine @param i Chooses what makes it hard
 * @return The problem
 */
StressProblem randomSubProblem(engine_type &engine, std::size_t i) {
    using enum Landscape;
    auto p = randomProblem(engine, std::array{NOISE, PLATEAUS, NON_FINITE, LIMITS}.at(i % 4));
    p.n_criteria = 1;
    if(p.eval_policy == EvaluationPolicy::SIGMOID) {
        p.eval_policy = EvaluationPolicy::WORST_CASE_FOR_INVALID;
    }
    if(p.landscape == NON_FINITE and chance(engine, 0.5)) {
        p.nan_share = uniform(engine, 0.3, 1.); // so many that sub-runs end early
    }
    return p;
}

/**
 * @brief The value of a random evaluation of a short run on a problem, as a target that a run may reach
 * @param problem The problem @param engine The engine @return It, if one is finite
 */
std::optional<double> valueOf(StressProblem const &problem, engine_type &engine) {
    auto const pilot = GEvaluationRecorder::create(problem);
    try {
        startCandidate(*pilot, "BEST_FITNESS")->process();
    }
    catch(std::exception const &) {
        return std::nullopt; // no value at all
    }
    std::vector<double> values;
    for(auto const &e : pilot->evaluations()) {
        if(not failed(e, problem.max_mode) and std::isfinite(e.f[0])) {
            values.push_back(e.f[0]);
        }
    }
    if(values.empty()) {
        return std::nullopt;
    }
    return values[uniformInt<std::size_t>(engine, 0, values.size() - 1)];
}

/** @brief How many problems each test case draws @return The number */
std::size_t runs() {
    return Gem::Common::environmentVariableAs<std::size_t>("G_STRESS_RUNS").value_or(300);
}

} // namespace

/******************************************************************************/
TEST_CASE("a candidate of the meta-optimization has the value of its sub-run", "[hard-meta]") {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress-meta");
    GEM_LOGGER.addLogTarget(std::make_shared<Gem::Common::Testing::GCapturedLog>());
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    for(std::size_t i = 0; i < runs(); ++i) {
        auto const recorder = GEvaluationRecorder::create(randomSubProblem(engine, i));
        std::string const target =
            std::array{"BEST_FITNESS", "MIN_SOLVER_CALLS", "MC_MIN_SOLVER_BEST_FITNESS"}.at(i % 3);
        INFO(target << '\n' << describe(recorder->problem()));
        auto const n_runs = uniformInt<std::size_t>(engine, 1, 3);
        auto const mode = recorder->problem().max_mode;
        std::optional<double> fitness_target;
        if(target == "MIN_SOLVER_CALLS" and chance(engine, 0.7)) {
            fitness_target = valueOf(recorder->problem(), engine); // some sub-runs may reach it
        }
        auto const candidate = startCandidate(*recorder, target, n_runs, fitness_target);
        std::string error;
        try {
            candidate->process();
        }
        catch(std::exception const &e) {
            error = e.what();
        }
        INFO("error: " << error);
        auto const &evaluations = recorder->evaluations();
        CHECK(allInBounds(*recorder));
        auto const best = bestOf(*recorder);
        bool const evaluates_all = recorder->problem().eval_policy == EvaluationPolicy::SIMPLE;
        bool const complete = not evaluates_all or evaluations.size() == n_runs * COMPLETE_RUN;
        CAPTURE(evaluations.size(), n_runs, complete);
        if(not error.empty()) {
            // Only with BEST_FITNESS, where a sub-run had no value at all
            CHECK(target == "BEST_FITNESS");
            CHECK(anyFailed(*recorder));
            CHECK(error.contains("No best individual has been recorded"));
            continue;
        }
        constexpr double WORST = std::numeric_limits<double>::max();
        double const value = candidate->rawFitness(0);
        CAPTURE(value, fitness_target.value_or(NAN));
        if(target == "MIN_SOLVER_CALLS") {
            if(not evaluates_all) {
                continue; // an invalid candidate has a value that no evaluation gave
            }
            // In the user's sign: the best of all sub-runs decides whether any of them reached it
            double const sign = mode == MaxMode::MAXIMIZE ? -1. : 1.;
            bool const reached = best and fitness_target and
                                 Gem::Geneva::isBetterOrEqual(sign * *best, *fitness_target, mode);
            if(not reached) {
                CHECK(value == WORST);
                continue;
            }
            auto const calls = static_cast<double>(evaluations.size());
            bool per_success = false;
            for(std::size_t k = 1; k <= n_runs; ++k) {
                per_success = per_success or value == calls / static_cast<double>(k);
            }
            CHECK(per_success);
            continue;
        }
        bool const two_criteria = target == "MC_MIN_SOLVER_BEST_FITNESS";
        if(two_criteria) {
            // Every complete sub-run makes the same number of calls; none complete: the worst case twice
            double const calls = candidate->rawFitness(1);
            CHECK(
                (calls == static_cast<double>(COMPLETE_RUN) or (calls == WORST and value == WORST))
            );
            CHECK((calls != WORST or anyFailed(*recorder)));
        }
        if(evaluates_all) {
            // A sub-run may have ended early in its last iteration; the two criteria leave it out
            if(complete and not(two_criteria and anyFailed(*recorder))) {
                CHECK(value == meanOfBests(*recorder));
            }
            else if(n_runs == 1 and not two_criteria) {
                CHECK(best == value);
            }
        }
    }
}

/******************************************************************************/
TEST_CASE("a meta-optimization with several candidates at once keeps its promises", "[hard-meta]") {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress-meta");
    GEM_LOGGER.addLogTarget(std::make_shared<Gem::Common::Testing::GCapturedLog>());
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    for(std::size_t i = 0; i < std::max<std::size_t>(runs() / 4, 1); ++i) {
        auto const recorder = GEvaluationRecorder::create(randomSubProblem(engine, i));
        INFO(describe(recorder->problem()));
        OA::GMetaEvolutionaryAlgorithm meta;
        meta.settings().population_size = 5;
        meta.settings().n_parents = 1;
        meta.settings().max_iterations = 3;
        meta.settings().max_stall_iterations = 0;
        meta.settings().report_interval = 0;
        meta.settings().emit_termination_reason = false;
        meta.settings().max_evaluations = 13; // the parent and three times four children
        meta.setNOrchestrationThreads(3);
        meta.push_back(startCandidate(*recorder, "BEST_FITNESS"));
        CHECK_NOTHROW(meta.optimize());

        CHECK(allInBounds(*recorder));
        CHECK(meta.nEvaluations() <= 13);
        bool const any_failed = anyFailed(*recorder);
        CHECK((any_failed or not meta.earlyEnd()));
        std::unique_ptr<candidate_type> best;
        try {
            best = meta.getBestGlobalIndividual<candidate_type>();
        }
        catch(std::exception const &) {
            CHECK(any_failed); // no candidate has a result
            continue;
        }
        if(recorder->problem().eval_policy != EvaluationPolicy::SIMPLE) {
            continue; // an invalid candidate has a value that no evaluation gave
        }
        auto const best_value = bestOf(*recorder);
        CHECK(best_value == best->rawFitness(0));
    }
}

/******************************************************************************/
TEST_CASE("a meta-run that counts solver calls survives sub-runs that fail", "[hard-meta]") {
    // One evaluation in fifty has no value, and a candidate makes ten sub-runs. A sub-run that ended early
    // once threw its candidate away, and with the start candidate the whole meta-run
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress-meta");
    GEM_LOGGER.addLogTarget(std::make_shared<Gem::Common::Testing::GCapturedLog>());
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    for(std::string_view const target : {"MIN_SOLVER_CALLS", "MC_MIN_SOLVER_BEST_FITNESS"}) {
        bool any_failed = false;
        for(std::size_t run = 0; run < 20; ++run) {
            CAPTURE(target, run);
            auto const recorder = GEvaluationRecorder::create(
                {.landscape = Landscape::NON_FINITE,
                 .parameters =
                     {{.lower = -5., .upper = 5., .start = 4.},
                      {.lower = -5., .upper = 5., .start = 4.}},
                 .nan_share = 0.02}
            );
            OA::GMetaEvolutionaryAlgorithm meta;
            meta.settings().population_size = 5;
            meta.settings().n_parents = 1;
            meta.settings().max_iterations = 3;
            meta.settings().max_stall_iterations = 0;
            meta.settings().report_interval = 0;
            meta.settings().emit_termination_reason = false;
            meta.push_back(startCandidate(*recorder, target, 10, 1.));
            CHECK_NOTHROW(meta.optimize());
            CHECK_FALSE(meta.earlyEnd().has_value());
            CHECK(meta.iteration() == 3);
            any_failed = any_failed or anyFailed(*recorder);
        }
        CHECK(any_failed); // the case was really met
    }
}

/******************************************************************************/
TEST_CASE("the summary of a candidate shows the values of its sub-problem", "[hard-meta]") {
    // A maximized best enters the minimized meta-fitness negated; the user reads it as evaluate() gave it
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress-meta");
    GEM_LOGGER.addLogTarget(std::make_shared<Gem::Common::Testing::GCapturedLog>());
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    for(auto const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
        bool const maximized = mode == MaxMode::MAXIMIZE;
        CAPTURE(maximized);
        auto const recorder = GEvaluationRecorder::create(
            {.max_mode = mode,
             .parameters = {{.lower = -5., .upper = 5., .start = 4.}},
             .scale = 100.}
        );
        auto const candidate = startCandidate(*recorder, "BEST_FITNESS");
        std::string summary;
        {
            Gem::Common::Testing::GCapturedStream const captured(std::cout);
            candidate->process();
            summary = captured.text();
        }
        double const raw = candidate->rawFitness(0);
        auto const printed = [](double x) {
            std::ostringstream text;
            text << x;
            return text.str();
        };
        CHECK(raw == bestOf(*recorder));
        CHECK_THAT(
            summary,
            Catch::Matchers::ContainsSubstring(
                "a best evaluation of " + printed(maximized ? -raw : raw) + " +/-"
            ) && Catch::Matchers::ContainsSubstring("will return the value " + printed(raw))
        );
        CHECK(summary.contains("the sub-problem is maximized") == maximized);
    }
}
