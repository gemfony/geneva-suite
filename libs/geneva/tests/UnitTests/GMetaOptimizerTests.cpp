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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "common/GSettings.hpp"
#include "common/GStopRequest.hpp"
#include "common/record/GRecorder.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaOptimizationMonitor.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/testing/GIndividualTests.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"

using Gem::Tests::populationOf;

using namespace Gem::Geneva;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace Fs = std::filesystem;
using meta_type = Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>;

/** @brief Writes @p text into the file @p path */
void writeFile(Fs::path const &path, std::string const &text) {
    std::ofstream out(path);
    out << text;
}

/**
 * @brief An in-process umbrella whose sub-EA has the configuration @p sub_ea_config: one sub-run, one
 * parent and five children, the target MIN_SOLVER_CALLS that no fitness ends early
 * (a fitness below -1 is never reached), so that its result counts the iterations of the sub-run
 */
std::unique_ptr<meta_type>
inProcessUmbrella(Fs::path const &dir, std::string const &sub_ea_config) {
    writeFile(dir / "GSubEvolutionaryAlgorithm.json", sub_ea_config);
    writeFile(
        dir / "GMetaOptimizerIndividual.json",
        R"({ "n_runs_per_optimization": { "value": 1 }, "fitness_target": { "value": -1.0 },
             "meta_optimization_target": { "value": "MIN_SOLVER_CALLS" },
             "sub_ea_config": { "value": ")" +
            (dir / "GSubEvolutionaryAlgorithm.json").string() + R"(" },
             "init_n_parents": { "value": 1 }, "init_n_children": { "value": 5 } })"
    );
    auto const sub_factory =
        std::make_shared<Individuals::GFunctionIndividualFactory>(dir / "GFunctionIndividual.json");
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        dir / "GMetaOptimizerIndividual.json"
    );
    factory.registerIndividualFactory(sub_factory);
    return factory.get_as<meta_type>();
}

/** @brief The first meta-iteration in which a GStopInSecondIteration requests a stop */
std::uint32_t g_stop_from = 1; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * @brief An umbrella whose evaluation from meta-iteration g_stop_from on (the second, unless a test
 * says otherwise) requests a stop and ends as an interrupted sub-run does; before it returns the
 * square of its one value
 */
class GStopInSecondIteration
  : public Genome::GGenomeT<GStopInSecondIteration>
  , public OA::GMetaUmbrellaI {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GStopInSecondIteration";

    GStopInSecondIteration() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }

    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

    [[nodiscard]] std::size_t maxConcurrentEvaluations() const override {
        return 0;
    }
    [[nodiscard]] double iterationCost(std::uint32_t /* meta_iteration */) const override {
        return 1.;
    }
    [[nodiscard]] std::vector<std::pair<std::string, double>> knobs() const override {
        return {{"x", this->parameterValues<double>().at(0)}};
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        if(this->assignedIteration() >= g_stop_from) {
            Gem::Common::checkThat(std::raise(SIGUSR1) == 0, "SIGUSR1 could not be raised");
            OA::throwSubRunInterrupted(class_name);
        }
        double const x = this->parameterValues<double>().at(0);
        return {x * x};
    }
};

/**
 * @brief A plain algorithm, an EA, that a stop request ends before it evaluates anything: its
 * iteration requests the stop and returns without an evaluation, and it records no bests
 */
class GStopsBeforeEvaluating
  : public OA::GOptimizationAlgorithmT<GStopsBeforeEvaluating, OA::GEvolutionaryAlgorithm> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type & /* self */) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GStopsBeforeEvaluating";
    static constexpr std::string_view oa_algorithm_name = "An EA that stops before it evaluates";

protected:
    Fitness cycleLogic_() override {
        Gem::Common::checkThat(std::raise(SIGUSR1) == 0, "SIGUSR1 could not be raised");
        double const worst = this->population().at(0)->worstCase();
        return {worst, worst};
    }
    void updateGlobalBestsPQ_(
        [[maybe_unused]] Genome::GGenomeFixedSizePriorityQueue &best_individuals
    ) override { /* nothing was evaluated */
    }
    void updateIterationBestsPQ_(
        [[maybe_unused]] Genome::GGenomeFixedSizePriorityQueue &best_individuals
    ) override { /* nothing was evaluated */
    }
};

} // namespace

/******************************************************************************/

TEST_CASE("Meta-optimizer: the sub-EA stops as its configuration file says", "[geneva][meta]") {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-sub-ea");
    // max_iterations 3, no stall limit: three iterations of six evaluations, which the umbrella counts
    // as (3 + 1) * 5 + 1 solver calls; the sub-EA's max_iterations is the one bound
    auto umbrella = inProcessUmbrella(
        dir.path(),
        R"({ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } })"
    );
    umbrella->process();
    CHECK(umbrella->rawFitness(0) == 21.);
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: the settings round-trip through their file and the serialization",
    "[geneva][meta][settings]"
) {
    Individuals::GMetaOptimizerSettings values;
    values.n_runs_per_optimization = 3;
    values.fitness_target = -1.5;
    values.mo_target = Individuals::MetaOptimizationTarget::MIN_SOLVER_CALLS;
    values.sub_ea_config = "./elsewhere/GSubEA.json";
    REQUIRE(not(values == Individuals::GMetaOptimizerSettings{}));

    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-settings");
    SECTION("through the configuration file") {
        Gem::Common::writeSettings(dir.path() / "settings.json", values);
        CHECK(
            Gem::Common::readSettings<Individuals::GMetaOptimizerSettings>(
                dir.path() / "settings.json"
            ) == values
        );
    }

    SECTION("through the factory, which reads the individual's file") {
        auto umbrella = inProcessUmbrella(dir.path(), "{}");
        CHECK(umbrella->metaSettings().n_runs_per_optimization == 1);
        CHECK(umbrella->metaSettings().fitness_target == -1.);
        CHECK(
            umbrella->metaSettings().mo_target ==
            Individuals::MetaOptimizationTarget::MIN_SOLVER_CALLS
        );
        CHECK(
            umbrella->metaSettings().sub_ea_config ==
            (dir.path() / "GSubEvolutionaryAlgorithm.json").string()
        );
    }

    SECTION("through the serialization of the individual") {
        meta_type meta;
        meta.setMetaSettings(values);
        meta.settings().max_mode = Gem::Geneva::MaxMode::MAXIMIZE; // the genome's settings, too
        for(const auto mode :
            {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
            meta_type restored;
            restored.fromString(meta.toString(mode), mode);
            CHECK(restored.metaSettings() == values);
            CHECK(restored.settings().max_mode == Gem::Geneva::MaxMode::MAXIMIZE);
        }
    }
}

TEST_CASE(
    "Meta-optimizer: check() refuses settings that do not fit; the target sets the results",
    "[geneva][meta][settings]"
) {
    meta_type meta;
    Individuals::GMetaOptimizerSettings bad;
    bad.n_runs_per_optimization = 0;
    CHECK_THROWS_WITH(bad.check(), ContainsSubstring("sub-optimizations is 0"));
    CHECK_THROWS_WITH(meta.setMetaSettings(bad), ContainsSubstring("sub-optimizations is 0"));
    CHECK(meta.metaSettings() == Individuals::GMetaOptimizerSettings{}); // nothing taken over

    // The multi-criterion target has two results, the others one
    Individuals::GMetaOptimizerSettings mc;
    mc.mo_target = Individuals::MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS;
    meta.setMetaSettings(mc);
    CHECK(meta.numberOfResults() == 2);
    meta.setMetaSettings(Individuals::GMetaOptimizerSettings{});
    CHECK(meta.numberOfResults() == 1);

    // A file with a value that does not fit is refused by the factory
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-bad-settings");
    writeFile(
        dir.path() / "GMetaOptimizerIndividual.json",
        R"({ "n_runs_per_optimization": { "value": 0 } })"
    );
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        dir.path() / "GMetaOptimizerIndividual.json"
    );
    factory.registerIndividualFactory(
        std::make_shared<Individuals::GFunctionIndividualFactory>(
            dir.path() / "GFunctionIndividual.json"
        )
    );
    CHECK_THROWS_WITH(factory.get_as<meta_type>(), ContainsSubstring("sub-optimizations is 0"));

    // A target changed through metaSettings() alone is refused when the individual is evaluated,
    // and so is a value that does not fit
    auto umbrella = inProcessUmbrella(dir.path(), "{}");
    umbrella->metaSettings().mo_target =
        Individuals::MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS;
    CHECK_THROWS_WITH(umbrella->process(), ContainsSubstring("setMetaSettings()"));
    auto second = inProcessUmbrella(dir.path(), "{}");
    second->metaSettings().n_runs_per_optimization = 0;
    CHECK_THROWS_WITH(second->process(), ContainsSubstring("sub-optimizations is 0"));
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: a sub-run cut short by a stop request is not scored",
    "[.meta-stop-in-process]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-stop");
    auto umbrella = inProcessUmbrella(dir.path(), R"({ "max_iterations": { "value": 50 } })");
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
    auto const meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = 4;
    meta->settings().n_parents = 2;
    meta->settings().max_iterations = 10;
    meta->settings().report_interval = 0;
    meta->settings().sorting_mode = OA::SortingMode::MU_COMMA_NU_SINGLE;
    GStopInSecondIteration const src;
    meta->push_back(src.clone());
    meta->setAdaptionConfig(src.testAdaptionConfig());

    // Every umbrella of the second iteration was interrupted: the run ends on the stop request with
    // the population of the first iteration, all of it evaluated, none of it in error, its best
    // parent in front (were the interrupted children replaced by clones of the last parent, the
    // comma selection would make that one the best parent)
    REQUIRE_NOTHROW(meta->optimize());
    CHECK(Gem::Common::stopRequested());
    CHECK(meta->iteration() == 2);
    REQUIRE(meta->size() == 4);
    for(auto const &ind : *meta) {
        CHECK(ind->is_processed());
        CHECK(not ind->has_errors());
    }
    CHECK(populationOf(*meta).at(0)->fitness() == meta->bestGlobalFitness());
}

/******************************************************************************/
// The process mode: GMetaOptimizerProgramIndividual runs /bin/sh with a small script as its program

namespace {

/**
 * @brief Records the budget of the run (config/B.json) as its best fitness, as a Geneva program
 * records its own; it also logs its start, with the budget and the switch log_images of
 * config/T.json, and its end to ../../runs.log
 */
constexpr std::string_view BUDGET_AS_FITNESS =
    R"(b=$(sed -n 's/.*"value": *\([0-9][0-9]*\).*/\1/p' config/B.json)
li=$(tr -d ' \n' < config/T.json | sed -n 's/.*"log_images":{"value":\([a-z]*\)}.*/\1/p')
echo "start $b log_images=$li" >> ../../runs.log
mkdir -p records
printf 'rank,global_best\n0,%s\n' "$b" > records/best_fitness.csv
sleep 0.05
echo end >> ../../runs.log
)";

/**
 * @brief Records the knob of the run (config/T.json) as its best fitness: a result that depends on
 * the candidate's parameters alone
 */
constexpr std::string_view KNOB_AS_FITNESS =
    R"(k=$(tr -d ' \n' < config/T.json | sed -n 's/.*"knob":{"value":\([-+.0-9eE]*\)}.*/\1/p')
mkdir -p records
printf 'rank,global_best\n0,%s\n' "$k" > records/best_fitness.csv
)";

/** @brief The knob of programFactory() unless a test names another: a double in [0, 1) */
constexpr std::string_view LINEAR_KNOB =
    R"({ "file": "T.json", "key": "knob", "type": "double", "lower": 0, "upper": 1, "init": 0.5 })";

/**
 * @brief The factory of a process umbrella in @p dir: the program is sh with @p script, the base
 * configuration holds GOptimizer.json, T.json (the knob "knob" and the switch log_images, true, which
 * "fixed" turns off) and B.json (the budget "iterations": start @p start, factor 2, cap 8); the runs
 * take place in dir/runs. @p knob is the knob of the tuning description, @p settings more keys of
 * GMetaOptimizerProgramIndividual.json.
 */
std::unique_ptr<Individuals::GMetaOptimizerProgramIndividualFactory> programFactory(
    Fs::path const &dir,
    std::string_view script,
    std::string_view knob = LINEAR_KNOB,
    int start = 1,
    std::string const &settings = ""
) {
    Fs::create_directories(dir / "base");
    writeFile(dir / "base" / "GOptimizer.json", R"({ "record_best_fitness": { "value": false } })");
    writeFile(
        dir / "base" / "T.json",
        R"({ "knob": { "value": 0.5 }, "log_images": { "value": true } })"
    );
    writeFile(dir / "base" / "B.json", R"({ "iterations": { "value": 1 } })");
    writeFile(dir / "target.sh", std::string(script));
    writeFile(
        dir / "tuning.json",
        R"({ "program": "/bin/sh", "arguments": [")" + (dir / "target.sh").string() +
            R"("], "base_config_directory": ")" + (dir / "base").string() +
            R"(", "fixed": { "T.json": { "log_images": false } }, "knobs": [ )" +
            std::string(knob) +
            R"( ], "budget": { "file": "B.json", "key": "iterations", "start": )" +
            std::to_string(start) + R"(, "factor": 2, "cap": 8 } })"
    );
    writeFile(
        dir / "GMetaOptimizerProgramIndividual.json",
        R"({ "tuning_file": { "value": ")" + (dir / "tuning.json").string() +
            R"(" }, "run_directory": { "value": ")" + (dir / "runs").string() + R"(" })" +
            settings + " }"
    );
    return std::make_unique<Individuals::GMetaOptimizerProgramIndividualFactory>(
        dir / "GMetaOptimizerProgramIndividual.json"
    );
}

/** @brief A meta-EA of four umbrellas from @p factory, two parents, comma selection */
std::shared_ptr<OA::GMetaEvolutionaryAlgorithm>
programMetaEA(Individuals::GMetaOptimizerProgramIndividualFactory &factory) {
    auto meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = 4;
    meta->settings().n_parents = 2;
    meta->settings().report_interval = 0;
    meta->settings().sorting_mode = OA::SortingMode::MU_COMMA_NU_SINGLE;
    auto const umbrella = factory.get_as<Individuals::GMetaOptimizerProgramIndividual>();
    meta->push_back(umbrella->clone());
    meta->setAdaptionConfig(
        OA::GAdaptionRules(GENEVA_ADAPTION_DIR "/GMetaOptimizerProgramIndividual.json")
            .resolve(*umbrella)
    );
    return meta;
}

} // namespace

/******************************************************************************/

// Every evaluation runs the program, whose result is the candidate's knob: the copies of a candidate
// must give the same result as the candidate itself.
TEST_CASE("checkIndividual — GMetaOptimizerProgramIndividual", "[geneva][meta][individual-kit]") {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-individual-kit");
    auto factory = programFactory(dir.path(), KNOB_AS_FITNESS);
    Gem::Geneva::Testing::checkIndividual<Individuals::GMetaOptimizerProgramIndividual>(
        {.make_individual = [&] {
            return factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
        }}
    );
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: a knob the file does not hold is refused",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-unknown-key");
    auto factory = programFactory(
        dir.path(),
        BUDGET_AS_FITNESS,
        R"({ "file": "T.json", "key": "no_such_key", "type": "double", "lower": 0, "upper": 1,
             "init": 0.5 })"
    );
    auto const umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
    CHECK_THROWS_WITH(
        umbrella->configFiles(0),
        ContainsSubstring(
            "The override names the parameter \"no_such_key\", which the configuration"
        )
    );
}

/******************************************************************************/

namespace {
namespace Json = boost::json;

/**
 * @brief Makes a process umbrella in a directory of its own, changes its tuning description with
 * @p change (the parsed text), and returns what the factory or the umbrella refuses it with
 * @param tag Names the directory
 * @param change Changes the tuning description
 * @param settings More keys of GMetaOptimizerProgramIndividual.json
 * @param on_files Whether the refusal comes only when the umbrella writes its configuration files
 * @param replacement A text that takes the place of the tuning description, if not empty
 * @return The text of the refusal; empty if there is none
 */
std::string tuningRefusal(
    std::string const &tag,
    std::function<void(Fs::path const &, Json::object &)> const &change,
    std::string const &settings = "",
    bool on_files = false,
    std::string const &replacement = ""
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-tuning-" + tag);
    auto factory = programFactory(dir.path(), BUDGET_AS_FITNESS, LINEAR_KNOB, 1, settings);
    Json::value tuning = Gem::Common::parseJsonFile(dir.path() / "tuning.json");
    change(dir.path(), tuning.as_object());
    writeFile(
        dir.path() / "tuning.json",
        replacement.empty() ? Json::serialize(tuning) : replacement
    );
    try {
        auto const umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
        if(on_files) {
            (void)umbrella->configFiles(0);
        }
    }
    catch(std::exception const &e) {
        return e.what();
    }
    return {};
}

} // namespace

TEST_CASE(
    "Meta-optimizer process mode: a tuning description that does not fit is refused with its "
    "reason",
    "[geneva][meta]"
) {
    using Object = Json::object;
    SECTION("it is no object") {
        CHECK_THAT(
            tuningRefusal(
                "array",
                [](Fs::path const &, Object &) {},
                "",
                false,
                "[1]"
            ),
            ContainsSubstring("The tuning description must be a JSON object")
        );
    }
    SECTION("a part it does not know, a part it lacks") {
        CHECK_THAT(
            tuningRefusal("unknown", [](Fs::path const &, Object &t) { t["nonsense"] = 1; }),
            ContainsSubstring("The tuning description has the unknown part \"nonsense\"")
        );
        CHECK_THAT(
            tuningRefusal("missing", [](Fs::path const &, Object &t) { t.erase("program"); }),
            ContainsSubstring("The tuning description has no \"program\"")
        );
    }
    SECTION("a knob without a number or a text it needs") {
        CHECK_THAT(
            tuningRefusal(
                "number",
                [](Fs::path const &, Object &t) {
                    t["knobs"].as_array()[0].as_object().erase("lower");
                }
            ),
            ContainsSubstring("The tuning description lacks the number \"lower\"")
        );
        CHECK_THAT(
            tuningRefusal(
                "text",
                [](Fs::path const &, Object &t) {
                    t["knobs"].as_array()[0].as_object().erase("file");
                }
            ),
            ContainsSubstring("The tuning description lacks the text \"file\"")
        );
    }
    SECTION("a knob of a type or a scale that is none") {
        CHECK_THAT(
            tuningRefusal(
                "type",
                [](Fs::path const &, Object &t) {
                    t["knobs"].as_array()[0].as_object()["type"] = "float";
                }
            ),
            ContainsSubstring("A knob has the type \"float\"; known are \"double\" and \"int\"")
        );
        CHECK_THAT(
            tuningRefusal(
                "scale",
                [](Fs::path const &, Object &t) {
                    t["knobs"].as_array()[0].as_object()["scale"] = "exp";
                }
            ),
            ContainsSubstring("A knob has the scale \"exp\"; known are \"linear\" and \"log\"")
        );
    }
    SECTION("a start value outside the range, no knob, a budget below one") {
        CHECK_THAT(
            tuningRefusal(
                "range",
                [](Fs::path const &, Object &t) {
                    t["knobs"].as_array()[0].as_object()["init"] = 2;
                }
            ),
            ContainsSubstring("The knob T.json:knob needs lower <= init <= upper")
        );
        CHECK_THAT(
            tuningRefusal(
                "noknob",
                [](Fs::path const &, Object &t) { t["knobs"].as_array().clear(); }
            ),
            ContainsSubstring("The tuning description has no knob")
        );
        CHECK_THAT(
            tuningRefusal(
                "budget",
                [](Fs::path const &, Object &t) { t["budget"].as_object()["start"] = 0; }
            ),
            ContainsSubstring("The budget needs start >= 1, factor >= 1 and cap >= 1")
        );
    }
    SECTION("a base configuration directory that lacks a file the tuning names") {
        CHECK_THAT(
            tuningRefusal(
                "nofile",
                [](Fs::path const &, Object &t) {
                    t["fixed"].as_object()["Nope.json"] = Json::object{{"x", 1}};
                },
                "",
                true
            ),
            ContainsSubstring("The base configuration directory ") &&
                ContainsSubstring(" holds no Nope.json")
        );
    }
    SECTION("an override that is no object or does not fit the structure of its file") {
        CHECK_THAT(
            tuningRefusal(
                "override-scalar",
                [](Fs::path const &, Object &t) { t["fixed"].as_object()["T.json"] = 5; },
                "",
                true
            ),
            ContainsSubstring(
                "The override of T.json in the tuning description must be a JSON object"
            )
        );
        CHECK_THAT(
            tuningRefusal(
                "override-structure",
                [](Fs::path const &dir, Object &t) {
                    writeFile(
                        dir / "base" / "G.json",
                        R"({ "checkpoint": { "directory": { "value": "x" } } })"
                    );
                    t["fixed"].as_object()["G.json"] = Json::object{{"checkpoint", 3}};
                },
                "",
                true
            ),
            ContainsSubstring("The override for \"checkpoint\" does not match the structure")
        );
    }
}

TEST_CASE(
    "Meta-optimizer process mode: a setting that does not fit is refused with its reason",
    "[geneva][meta]"
) {
    const auto none = [](Fs::path const &, boost::json::object &) {};
    CHECK_THAT(
        tuningRefusal("runs", none, R"(, "n_runs_per_optimization": { "value": 0 })"),
        ContainsSubstring("n_runs_per_optimization must be at least 1")
    );
    CHECK_THAT(
        tuningRefusal("concurrent", none, R"(, "max_concurrent_runs": { "value": 0 })"),
        ContainsSubstring("max_concurrent_runs must be at least 1")
    );
    CHECK_THAT(
        tuningRefusal("time", none, R"(, "sub_run_start_time": { "value": -1 })"),
        ContainsSubstring("sub_run_start_time and sub_run_time_per_iteration must not be negative")
    );
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: every candidate of a meta-iteration gets its budget",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-budget");
    auto factory = programFactory(dir.path(), BUDGET_AS_FITNESS);
    auto const meta = programMetaEA(*factory);
    meta->settings().max_iterations = 3;
    meta->optimize();

    // The budget of meta-iteration g is 2^g, for all its candidates: four runs with 1 (the parents
    // are evaluated in the first iteration), then two children with 2 and two with 4. Every run got
    // the fixed override log_images = false. The runs did not overlap (max_concurrent_runs 1), and
    // every run directory is gone.
    std::vector<std::string> expected;
    for(std::string const budget : {"1", "1", "1", "1", "2", "2", "4", "4"}) {
        expected.push_back("start " + budget + " log_images=false");
        expected.emplace_back("end");
    }
    CHECK(Gem::Common::loadTextLinesFromFile(dir.path() / "runs.log") == expected);
    CHECK(Fs::is_empty(dir.path() / "runs"));
    // The parents are the candidates of the last meta-iteration (comma selection, budget 4); the
    // parents they replaced (budget 2) stay in the children's slots. The run hands its population
    // over ordered by fitness, so these stand first.
    std::vector<double> fitness;
    for(auto const &ind : *meta) {
        fitness.push_back(ind->rawFitness(0));
    }
    CHECK(fitness == std::vector<double>{2., 2., 4., 4.});
}

/******************************************************************************/

TEST_CASE(
    "Meta-EA: a meta-iteration that would end beyond max_duration does not start",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-look-ahead");
    // A run of budget b takes b/10 s: 0.2 s in the first meta-iteration, twice that in the second
    auto factory = programFactory(
        dir.path(),
        "sleep 0.$(sed -n 's/.*\"value\": *\\([0-9]*\\).*/\\1/p' config/B.json)\n" +
            std::string(BUDGET_AS_FITNESS),
        LINEAR_KNOB,
        2
    );
    auto const meta = programMetaEA(*factory);
    meta->settings().max_iterations = 10;
    meta->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(2)};
    meta->optimize();

    // The first meta-iteration takes four runs of 0.2 s; the second would take about twice that
    // again, which ends beyond 2 s by the look-ahead's estimate, so the run ends after the first.
    // Without the look-ahead the second (0.8 s) and the third (1.6 s) would run.
    CHECK(meta->iteration() == 1);
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: a run ended by a stop request is not scored",
    "[.meta-stop-program]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-stop-program");
    // The program asks for the stop itself, while it runs; the umbrella ends it at once
    auto factory = programFactory(dir.path(), "kill -USR1 $PPID\nexec sleep 30\n");
    auto umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
    Gem::Common::installStopHandlers();

    auto const started = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH(umbrella->process(), ContainsSubstring("interrupted by a stop request"));
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(20));
    CHECK(umbrella->has_errors());
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: a log-scaled knob is searched as log10 of its value",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-log-knob");
    auto factory = programFactory(
        dir.path(),
        BUDGET_AS_FITNESS,
        R"({ "file": "T.json", "key": "knob", "type": "double", "scale": "log", "lower": 0.0005,
             "upper": 0.05, "init": 0.005 })"
    );
    auto const umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();

    // The genome holds -3.30 .. -1.30, two decades of equal width; the run sees the value itself
    auto const bounds = umbrella->bounds<double>();
    REQUIRE(bounds.size() == 1);
    REQUIRE(bounds[0].has_value());
    auto const b = bounds[0].value_or(Genome::Bounds<double>{});
    CHECK(std::abs(b.lower - std::log10(0.0005)) < 1e-12);
    CHECK(std::abs(b.upper - std::log10(0.05)) < 1e-12);
    CHECK(std::abs(umbrella->parameterValues<double>().at(0) - std::log10(0.005)) < 1e-12);
    REQUIRE(umbrella->knobs().size() == 1);
    CHECK(std::abs(umbrella->knobs()[0].second - 0.005) < 1e-12);
    auto const files = umbrella->configFiles(0);
    auto const t = std::ranges::find(files, Fs::path("config") / "T.json", [](auto const &f) {
        return f.first;
    });
    REQUIRE(t != files.end());
    auto const value =
        Gem::Common::parseJsonString(t->second).at("knob").at("value").to_number<double>();
    CHECK(std::abs(value - 0.005) < 1e-12);

    // A log scale needs a positive range of real numbers
    Gem::Common::GRunDirectory const bad(Fs::temp_directory_path(), "geneva-meta-log-knob-bad");
    auto refused = programFactory(
        bad.path(),
        BUDGET_AS_FITNESS,
        R"({ "file": "T.json", "key": "knob", "type": "double", "scale": "log", "lower": 0,
             "upper": 1, "init": 0.5 })"
    );
    CHECK_THROWS_WITH(
        refused->get_as<Individuals::GMetaOptimizerProgramIndividual>(),
        ContainsSubstring("lower > 0")
    );
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: the time limit of a run follows its budget",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-time-limit");
    auto factory = programFactory(
        dir.path(),
        "exec sleep 30\n",
        LINEAR_KNOB,
        1,
        R"(, "sub_run_start_time": { "value": 0.5 }, "sub_run_time_per_iteration": { "value": 0.25 })"
    );
    auto umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();

    // Budgets 1, 2, 4 and 8: 0.5 s plus a quarter second per iteration, rounded up
    CHECK(umbrella->subRunTimeLimit(0) == std::chrono::seconds(1));
    CHECK(umbrella->subRunTimeLimit(1) == std::chrono::seconds(1));
    CHECK(umbrella->subRunTimeLimit(2) == std::chrono::seconds(2));
    CHECK(umbrella->subRunTimeLimit(3) == std::chrono::seconds(3));

    // A run that takes longer is ended and fails, with the limit in the message
    auto const started = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH(umbrella->process(), ContainsSubstring("the time limit of 1 s was reached"));
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(20));
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: the monitor records the knobs and the fitness of the best candidates",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-monitor");
    Gem::Common::Record::recorder().setDirectory(dir.path() / "records");
    auto factory = programFactory(dir.path(), BUDGET_AS_FITNESS);
    auto const meta = programMetaEA(*factory);
    meta->settings().max_iterations = 2;
    meta->settings().report_interval = 1;
    meta->registerMonitor(std::make_shared<GMetaOptimizationMonitor>());
    meta->optimize();
    Gem::Common::Record::recorder().closeAll();
    Gem::Common::Record::recorder().setDirectory("./records");

    // The two parents of each meta-iteration (the best of its candidates), best first: rank,
    // fitness (the budget of the iteration), the knob
    auto const rows =
        Gem::Common::loadTextLinesFromFile(dir.path() / "records" / "meta_optimization.csv");
    REQUIRE(rows.size() == 1 + 2 + 2);
    CHECK(rows[0].ends_with("rank,fitness,T.json:knob"));
    for(std::size_t i = 1; i < rows.size(); ++i) {
        auto const fields = Gem::Common::splitFields(rows[i], ",");
        REQUIRE(fields.size() == 6);
        CHECK(fields[3] == std::to_string((i - 1) % 2));
        CHECK(fields[4] == (i <= 2 ? "1" : "2"));
    }
    CHECK(Fs::exists(dir.path() / "records" / "meta_optimization.C"));

    // The in-process umbrella states the knobs of the EA's tunable manifest
    meta_type in_process;
    meta_type::addContent(in_process, OA::GEvolutionaryAlgorithm::tunableManifest());
    auto const knobs = in_process.knobs();
    REQUIRE(knobs.size() == OA::GEvolutionaryAlgorithm::tunableManifest().size());
    CHECK(knobs.front() == std::pair<std::string, double>{OA::EaTunable::N_PARENTS, 1.});
}

/******************************************************************************/

TEST_CASE(
    "Meta-EA: an interrupted first meta-iteration is dropped without a checkpoint",
    "[.meta-stop-first]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-stop-first");
    Gem::Common::installStopHandlers();
    g_stop_from = 0;
    auto const meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = 4;
    meta->settings().n_parents = 2;
    meta->settings().max_iterations = 10;
    meta->settings().report_interval = 1;
    meta->settings().checkpoint_interval = 1;
    meta->settings().checkpoint_directory = (dir.path() / "checkpoints").string();
    meta->settings().checkpoint_base_name = "meta.cp";
    // The monitor finds no best candidates in the dropped iteration and records none
    Gem::Common::Record::recorder().setDirectory(dir.path() / "records");
    meta->registerMonitor(std::make_shared<GMetaOptimizationMonitor>());
    GStopInSecondIteration const src;
    meta->push_back(src.clone());
    meta->setAdaptionConfig(src.testAdaptionConfig());

    // The run ends cleanly on the stop request, with the population of the start and no checkpoint
    REQUIRE_NOTHROW(meta->optimize());
    CHECK(Gem::Common::stopRequested());
    CHECK(meta->iteration() == 1);
    CHECK(meta->size() == 4);
    CHECK(not Fs::exists(dir.path() / "checkpoints"));
    Gem::Common::Record::recorder().closeAll();
}

/******************************************************************************/

TEST_CASE(
    "GOptimizer: a run stopped before anything was evaluated ends without a result",
    "[.optimizer-stop-unevaluated]"
) {
    Gem::Common::installStopHandlers();
    auto const algorithm = std::make_shared<GStopsBeforeEvaluating>();
    algorithm->settings().population_size = 4;
    algorithm->settings().n_parents = 2;
    algorithm->settings().max_iterations = 10;
    algorithm->settings().report_interval = 0;
    GStopInSecondIteration const src;
    algorithm->setAdaptionConfig(src.testAdaptionConfig());

    GOptimizer go;
    go.push_back(src.clone());
    go.addAlgorithm(algorithm);

    // A regular end without a result: optimize() returns, GOptimizer holds no individual, and
    // asking for the bests says that there are none
    REQUIRE_NOTHROW(go.optimize());
    CHECK(Gem::Common::stopRequested());
    CHECK(go.empty());
    auto const none = ContainsSubstring("No best individual has been recorded");
    CHECK_THROWS_WITH(go.getBestGlobalIndividual<Genome::GGenome>(), none);
    CHECK_THROWS_WITH(go.getBestGlobalIndividuals<Genome::GGenome>(), none);
    CHECK_THROWS_WITH(go.getBestIterationIndividual<Genome::GGenome>(), none);
    CHECK_THROWS_WITH(go.getBestIterationIndividuals<Genome::GGenome>(), none);
}

/******************************************************************************/
// A re-keyed meta factory registers the knobs' defaults from the manifest, not the values of the
// file it read before
TEST_CASE(
    "Meta-optimizer: a re-keyed factory takes the knobs' defaults from the manifest",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-rekey");
    auto umbrella = inProcessUmbrella(dir.path(), R"({ "max_iterations": { "value": 1 } })");
    REQUIRE(umbrella);
    // inProcessUmbrella() read init_n_children 5; a factory re-keyed to an absent file writes it
    // with the manifest's start value
    double manifest_children = -1.;
    for(const auto &knob : OptimizationAlgorithms::GEvolutionaryAlgorithm::tunableManifest()) {
        if(knob.configKey() == "n_children") {
            manifest_children = knob.init;
        }
    }
    REQUIRE(manifest_children != 5.);
    auto const sub_factory = std::make_shared<Individuals::GFunctionIndividualFactory>(
        dir.path() / "GFunctionIndividual.json"
    );
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        dir.path() / "GMetaOptimizerIndividual.json"
    );
    factory.registerIndividualFactory(sub_factory);
    (void)factory.get_as<meta_type>();
    const auto fresh = dir.path() / "GMetaOptimizerIndividual-fresh.json";
    factory.setConfigFile(fresh);
    (void)factory.get_as<meta_type>();
    const auto doc = Gem::Common::parseJsonFile(fresh);
    CHECK(doc.at("init_n_children").at("default").to_number<double>() == manifest_children);
}

/******************************************************************************/
// Every concrete factory supplies clone(); the meta factory's clone is another factory with the same
// configuration file that produces meta-individuals. Whether the clone shares the factory of the
// sub-individuals cannot be seen through the public interface: the meta factory never changes that
// factory after registering it, and registerIndividualFactory() replaces the clone's own pointer.
TEST_CASE(
    "Meta-optimizer: a clone of the factory is another factory that produces with the same file",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-clone");
    REQUIRE(inProcessUmbrella(dir.path(), R"({ "max_iterations": { "value": 1 } })"));
    auto const sub_factory = std::make_shared<Individuals::GFunctionIndividualFactory>(
        dir.path() / "GFunctionIndividual.json"
    );
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        dir.path() / "GMetaOptimizerIndividual.json"
    );
    factory.registerIndividualFactory(sub_factory);

    auto const copy = factory.clone();
    REQUIRE(copy);
    CHECK(copy.get() != &factory);
    CHECK(copy->configFile() == factory.configFile());
    CHECK(copy->get_as<meta_type>() != nullptr);
}
