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
 * @brief Tests of the meta-optimizer: the stop settings of the sub-EA's configuration file hold, a
 * sub-run that a stop request cut short is not scored, and the process mode generates the
 * configuration of its runs, gives every candidate of a meta-iteration the same budget, runs one
 * program at a time and looks ahead at max_duration. A test that requests a stop is hidden
 * ([.meta-stop-...]) and runs in a process of its own (its CTest entry), as a stop request cannot be
 * cleared.
 */

#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GStopRequest.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"

using namespace Gem::Geneva;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;
using meta_type = Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>;

/** @brief Writes @p text into the file @p path */
void writeFile(fs::path const &path, std::string const &text) {
    std::ofstream out(path);
    out << text;
}

/**
 * @brief An in-process umbrella whose sub-EA has the configuration @p sub_ea_config: one sub-run, one
 * parent and five children, the target "minimum number of solver calls" that no fitness ends early
 * (a fitness below -1 is never reached), so that its result counts the iterations of the sub-run
 */
std::unique_ptr<meta_type>
inProcessUmbrella(fs::path const &dir, std::string const &sub_ea_config) {
    writeFile(dir / "GSubEvolutionaryAlgorithm.json", sub_ea_config);
    writeFile(
        dir / "GMetaOptimizerIndividual.json",
        R"({ "n_runs_per_optimization": { "value": 1 }, "fitness_target": { "value": -1.0 },
             "iteration_threshold": { "value": 20 },
             "meta_optimization_target": { "value": "minimum number of solver calls" },
             "sub_ea_config": { "value": ")" +
            (dir / "GSubEvolutionaryAlgorithm.json").string() + R"(" },
             "init_n_parents": { "value": 1 }, "init_n_children": { "value": 5 } })"
    );
    auto sub_factory =
        std::make_shared<Individuals::GFunctionIndividualFactory>(dir / "GFunctionIndividual.json");
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        dir / "GMetaOptimizerIndividual.json"
    );
    factory.registerIndividualFactory(sub_factory);
    return factory.get_as<meta_type>();
}

/**
 * @brief An umbrella whose evaluation in the second meta-iteration requests a stop and ends as an
 * interrupted sub-run does; in the first it returns the square of its one value
 */
class GStopInSecondIteration : public Genome::GGenomeT<GStopInSecondIteration> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GStopInSecondIteration";

    GStopInSecondIteration() {
        Genome::GGenomeBuilder b;
        b.addDoubles(1, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }
    GStopInSecondIteration(const GStopInSecondIteration &) = default;

    [[nodiscard]] std::shared_ptr<OA::GAdaptionConfigBase> buildAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig<OA::GAdaptionConfigBase>(*this);
        cfg->groupDouble(0).gauss(0.5, 0.8, 1e-3, 2., 1.);
        return cfg;
    }

protected:
    std::vector<double> evaluate() override {
        if(this->getAssignedIteration() > 0) {
            std::raise(SIGUSR1);
            OA::throwSubRunInterrupted(class_name);
        }
        double const x = this->parameterValues<double>().at(0);
        return {x * x};
    }
};

} // namespace

/******************************************************************************/

TEST_CASE("Meta-optimizer: the sub-EA stops as its configuration file says", "[geneva][meta]") {
    Gem::Common::GRunDirectory const dir(fs::temp_directory_path(), "geneva-meta-sub-ea");
    // max_iteration 3, no stall limit: three iterations of six evaluations, which the umbrella counts
    // as (3 + 1) * 5 + 1 solver calls; iteration_threshold (20) bounds max_iteration only from above
    auto umbrella = inProcessUmbrella(
        dir.path(),
        R"({ "max_iteration": { "value": 3 }, "max_stall_iteration": { "value": 0 } })"
    );
    umbrella->process();
    CHECK(umbrella->raw_fitness(0) == 21.);
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: a sub-run cut short by a stop request is not scored",
    "[.meta-stop-in-process]"
) {
    Gem::Common::GRunDirectory const dir(fs::temp_directory_path(), "geneva-meta-stop");
    auto umbrella = inProcessUmbrella(dir.path(), R"({ "max_iteration": { "value": 50 } })");
    Gem::Common::installStopHandlers();
    REQUIRE(std::raise(SIGUSR1) == 0);
    REQUIRE(Gem::Common::stopRequested());

    // The sub-run ends after its first iteration; the umbrella has no result
    CHECK_THROWS_WITH(umbrella->process(), ContainsSubstring("interrupted by a stop request"));
    CHECK(umbrella->has_errors());
}

/******************************************************************************/

TEST_CASE("Meta-EA: an interrupted meta-iteration is dropped as a whole", "[.meta-stop-meta-ea]") {
    Gem::Common::installStopHandlers();
    auto meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    meta->setPopulationSizes(4, 2);
    meta->setMaxIteration(10);
    meta->setReportIteration(0);
    meta->setSortingScheme(sortingMode::MUCOMMANU_SINGLEEVAL);
    GStopInSecondIteration const src;
    meta->push_back(src.clone());
    meta->setAdaptionConfig(src.buildAdaptionConfig());

    // Every umbrella of the second iteration was interrupted: the run ends on the stop request with
    // the population of the first iteration, all of it evaluated, none of it in error, its best
    // parent in front (were the interrupted children replaced by clones of the last parent, the
    // comma selection would make that one the best parent)
    REQUIRE_NOTHROW(meta->optimize());
    CHECK(Gem::Common::stopRequested());
    CHECK(meta->getIteration() == 2);
    REQUIRE(meta->size() == 4);
    for(auto const &ind : *meta) {
        CHECK(ind->is_processed());
        CHECK(not ind->has_errors());
    }
    CHECK(meta->at(0)->getFitnessTuple() == meta->getBestKnownPrimaryFitness());
}

/******************************************************************************/
// The process mode: GMetaOptimizerProgramIndividual runs /bin/sh with a small script as its program

namespace {

/** @brief Records the budget of the run (config/B.json) as its best fitness, as a Geneva program
 *  records its own; it also logs its start, with the budget, and its end to ../../runs.log */
constexpr std::string_view BUDGET_AS_FITNESS =
    R"(b=$(sed -n 's/.*"value": *\([0-9][0-9]*\).*/\1/p' config/B.json)
echo "start $b" >> ../../runs.log
mkdir -p records
printf 'rank,global_best\n0,%s\n' "$b" > records/best_fitness.csv
sleep 0.05
echo end >> ../../runs.log
)";

/**
 * @brief The factory of a process umbrella in @p dir: the program is sh with @p script, the base
 * configuration holds GOptimizer.json, T.json (the knob @p knob_key, a double in [0, 1)) and B.json
 * (the budget "iterations": start @p start, factor 2, cap 8); the runs take place in dir/runs
 */
std::unique_ptr<Individuals::GMetaOptimizerProgramIndividualFactory> programFactory(
    fs::path const &dir,
    std::string_view script,
    std::string const &knob_key = "knob",
    int start = 1
) {
    fs::create_directories(dir / "base");
    writeFile(dir / "base" / "GOptimizer.json", R"({ "record_best_fitness": { "value": false } })");
    writeFile(dir / "base" / "T.json", R"({ "knob": { "value": 0.5 } })");
    writeFile(dir / "base" / "B.json", R"({ "iterations": { "value": 1 } })");
    writeFile(dir / "target.sh", std::string(script));
    writeFile(
        dir / "tuning.json",
        R"({ "program": "/bin/sh", "arguments": [")" + (dir / "target.sh").string() +
            R"("], "base_config_directory": ")" + (dir / "base").string() +
            R"(", "knobs": [ { "file": "T.json", "key": ")" + knob_key +
            R"(", "type": "double", "lower": 0, "upper": 1, "init": 0.5 } ],
            "budget": { "file": "B.json", "key": "iterations", "start": )" +
            std::to_string(start) + R"(, "factor": 2, "cap": 8 } })"
    );
    writeFile(
        dir / "GMetaOptimizerProgramIndividual.json",
        R"({ "tuning_file": { "value": ")" + (dir / "tuning.json").string() +
            R"(" }, "run_directory": { "value": ")" + (dir / "runs").string() + R"(" } })"
    );
    return std::make_unique<Individuals::GMetaOptimizerProgramIndividualFactory>(
        dir / "GMetaOptimizerProgramIndividual.json"
    );
}

/** @brief A meta-EA of four umbrellas from @p factory, two parents, comma selection */
std::shared_ptr<OA::GMetaEvolutionaryAlgorithm>
programMetaEA(Individuals::GMetaOptimizerProgramIndividualFactory &factory) {
    auto meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    meta->setPopulationSizes(4, 2);
    meta->setReportIteration(0);
    meta->setSortingScheme(sortingMode::MUCOMMANU_SINGLEEVAL);
    auto const umbrella = factory.get_as<Individuals::GMetaOptimizerProgramIndividual>();
    meta->push_back(umbrella->clone());
    meta->setAdaptionConfig(factory.getAdaptionConfig(*umbrella));
    return meta;
}

} // namespace

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: a knob the file does not hold is refused",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(fs::temp_directory_path(), "geneva-meta-unknown-key");
    auto factory = programFactory(dir.path(), BUDGET_AS_FITNESS, "no_such_key");
    auto const umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
    CHECK_THROWS_WITH(umbrella->configFiles(0), ContainsSubstring("\"no_such_key\""));
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: every candidate of a meta-iteration gets its budget",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(fs::temp_directory_path(), "geneva-meta-budget");
    auto factory = programFactory(dir.path(), BUDGET_AS_FITNESS);
    auto meta = programMetaEA(*factory);
    meta->setMaxIteration(3);
    meta->optimize();

    // The budget of meta-iteration g is 2^g, for all its candidates: four runs with 1 (the parents
    // are evaluated in the first iteration), then two children with 2 and two with 4. The runs did
    // not overlap (max_concurrent_runs 1), and every run directory is gone.
    std::vector<std::string> expected;
    for(std::string const budget : {"1", "1", "1", "1", "2", "2", "4", "4"}) {
        expected.push_back("start " + budget);
        expected.emplace_back("end");
    }
    CHECK(Gem::Common::loadTextLinesFromFile(dir.path() / "runs.log") == expected);
    CHECK(fs::is_empty(dir.path() / "runs"));
    // The parents are the best candidates of the last meta-iteration (comma selection)
    CHECK(meta->at(0)->raw_fitness(0) == 4.);
    CHECK(meta->at(1)->raw_fitness(0) == 4.);
}

/******************************************************************************/

TEST_CASE(
    "Meta-EA: a meta-iteration that would end beyond max_duration does not start",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(fs::temp_directory_path(), "geneva-meta-look-ahead");
    // A run of budget b takes b/10 s: 0.2 s in the first meta-iteration, twice that in the second
    auto factory = programFactory(
        dir.path(),
        "sleep 0.$(sed -n 's/.*\"value\": *\\([0-9]*\\).*/\\1/p' config/B.json)\n" +
            std::string(BUDGET_AS_FITNESS),
        "knob",
        2
    );
    auto meta = programMetaEA(*factory);
    meta->setMaxIteration(10);
    meta->setMaxTime(std::chrono::seconds(2));
    meta->optimize();

    // The first meta-iteration takes four runs of 0.2 s; the second would take about twice that
    // again, which ends beyond 2 s by the look-ahead's estimate, so the run ends after the first.
    // Without the look-ahead the second (0.8 s) and the third (1.6 s) would run.
    CHECK(meta->getIteration() == 1);
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: a run ended by a stop request is not scored",
    "[.meta-stop-program]"
) {
    Gem::Common::GRunDirectory const dir(fs::temp_directory_path(), "geneva-meta-stop-program");
    // The program asks for the stop itself, while it runs; the umbrella ends it at once
    auto factory = programFactory(dir.path(), "kill -USR1 $PPID\nexec sleep 30\n");
    auto umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
    Gem::Common::installStopHandlers();

    auto const started = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH(umbrella->process(), ContainsSubstring("interrupted by a stop request"));
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(20));
    CHECK(umbrella->has_errors());
}
