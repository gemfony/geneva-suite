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
 * ([.meta-stop-...]), has a CTest entry of its own and runs in a process of its own
 * (GStopCase.hpp), as a stop request cannot be cleared.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <iostream>
#include <limits>
#include <mutex>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSettings.hpp"
#include "common/GStopRequest.hpp"
#include "common/record/GCsvSink.hpp"
#include "common/record/GRecorder.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaOptimizationMonitor.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/testing/GIndividualTests.hpp"
#include "weft/testing/GDecimalCommaLocale.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "GStopCase.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GCapturedStream.hpp"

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

using meta_factory_type = Genome::GIndividualFactoryT<meta_type>;

/**
 * @brief Writes the configuration of an in-process umbrella into @p dir: its sub-EA has the
 * configuration @p sub_ea_config; one sub-run with one parent in a population of six (the knobs'
 * start values), the target MIN_SOLVER_CALLS that no fitness ends early (a fitness below -1 is never
 * reached), so that its result counts the iterations of the sub-run
 * @param dir The directory @param sub_ea_config The sub-EA's configuration file
 * @param knobs The tuning description's knobs beyond the two of the population
 * @return The umbrella's configuration file
 */
Fs::path inProcessConfig(
    Fs::path const &dir,
    std::string const &sub_ea_config,
    std::string const &knobs = ""
) {
    writeFile(dir / "GSubEvolutionaryAlgorithm.json", sub_ea_config);
    writeFile(
        dir / "GMetaOptimizerTuning.json",
        R"({ "knobs": [
            { "file": "GSubEvolutionaryAlgorithm.json", "key": "population/n_parents", "type": "int",
              "lower": 1, "upper": 3, "init": 1 },
            { "file": "GSubEvolutionaryAlgorithm.json", "key": "population/size", "type": "int",
              "lower": 6, "upper": 20, "init": 6 })" +
            knobs + " ] }"
    );
    writeFile(
        dir / "GMetaOptimizerIndividual.json",
        R"({ "n_runs_per_candidate": { "value": 1 }, "fitness_target": { "value": -1.0 },
             "meta_optimization_target": { "value": "MIN_SOLVER_CALLS" },
             "tuning_file": { "value": ")" +
            (dir / "GMetaOptimizerTuning.json").string() + R"(" },
             "sub_individual_config": { "value": ")" +
            (dir / "GFunctionIndividual.json").string() + R"(" },
             "sub_adaption_config": { "value": ")" +
            (dir / "GSubAdaption.json").string() + R"(" },
             "sub_ea_config": { "value": ")" +
            (dir / "GSubEvolutionaryAlgorithm.json").string() + R"(" } })"
    );
    return dir / "GMetaOptimizerIndividual.json";
}

/** @brief An in-process umbrella of inProcessConfig() @return It */
std::unique_ptr<meta_type> inProcessUmbrella(
    Fs::path const &dir,
    std::string const &sub_ea_config,
    std::string const &target = "MIN_SOLVER_CALLS"
) {
    auto const config = inProcessConfig(dir, sub_ea_config);
    auto doc = Gem::Common::parseJsonFile(config);
    doc.as_object()["meta_optimization_target"] = boost::json::object{{"value", target}};
    Gem::Common::writeJsonFile(config, doc);
    meta_factory_type factory(config);
    return factory.get_as<meta_type>();
}

/** @brief The labels of an umbrella's knobs @param u The umbrella @return Them, in their order */
std::vector<std::string> labelsOf(meta_type const &u) {
    std::vector<std::string> labels;
    for(auto const &knob : u.knobs()) {
        labels.push_back(knob.first);
    }
    return labels;
}

/// The knobs of the default tuning description, for the files of inProcessConfig()
constexpr std::array<std::string_view, 4> DEFAULT_KNOBS{
    "GSubEvolutionaryAlgorithm.json:population/n_parents",
    "GSubEvolutionaryAlgorithm.json:amalgamation_probability",
    "GSubEvolutionaryAlgorithm.json:learning_rate_c",
    "GSubAdaption.json:defaults/double/sigma"
};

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
    [[nodiscard]] std::size_t finalRatingFactor() const override {
        return 0;
    }
    [[nodiscard]] std::vector<double> finalRating() const override {
        return this->evaluate();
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

/** @brief A sphere that counts the calls of its evaluation; the call number failing_call throws */
class GCountedSphere : public Genome::GGenomeT<GCountedSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "MetaOptimizerTestsCountedSphere";

    struct Config {
        std::size_t par_dim = 2; ///< The number of parameters
        static auto keys() {
            return std::make_tuple(
                Gem::Common::setting("par_dim", &Config::par_dim, "Number of parameters")
            );
        }
    };
    static Genome::GGenomeData buildGenome(Config const &c) {
        Genome::GGenomeBuilder b;
        b.add<double>(c.par_dim, Genome::Bounds{-5., 5.}).init(3.);
        return b.build();
    }

    inline static std::atomic<std::uint64_t> calls{0};        ///< The calls since the last reset
    inline static std::atomic<std::uint64_t> failing_call{0}; ///< The call that throws (0: none)

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        Gem::Common::checkThat(++calls != failing_call, "this call fails, as the test asks");
        double sum = 0.;
        for(double const x : this->parameterValues<double>()) {
            sum += x * x;
        }
        return {sum};
    }
};

/** @brief An individual that takes the genome of the knobs a test has built */
class GKnobGenome : public Genome::GGenomeT<GKnobGenome> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "MetaOptimizerTestsKnobGenome";

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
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
    // max_iterations 3, no stall limit: the parent and three times its five children are evaluated; the
    // sub-EA's max_iterations is the one bound
    auto umbrella = inProcessUmbrella(
        dir.path(),
        R"({ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } })",
        "MC_MIN_SOLVER_BEST_FITNESS"
    );
    umbrella->process();
    CHECK(umbrella->rawFitness(1) == 16.);
}

/******************************************************************************/

TEST_CASE("Meta-optimizer: the solver calls are those the sub-run made", "[geneva][meta]") {
    // Compared with the calls of evaluate(). Guards against a count from the number of iterations, which
    // charged one iteration too many and so made large populations look dearer than they are.
    using counted_type = Individuals::GMetaOptimizerIndividualT<GCountedSphere>;
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-calls");
    auto const config = inProcessConfig(
        dir.path(),
        R"({ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } })"
    );
    GCountedSphere::failing_call = 0;
    std::uint64_t expected = 16; // the parent and three times five children, a failed one included
    std::size_t result = 1;      // the second criterion, the calls of a complete sub-run
    auto doc = Gem::Common::parseJsonFile(config);
    doc.as_object()["meta_optimization_target"] =
        boost::json::object{{"value", "MC_MIN_SOLVER_BEST_FITNESS"}};
    SECTION("up to the limit on iterations") {
    }
    SECTION("up to the quality threshold") {
        doc.as_object()["meta_optimization_target"] =
            boost::json::object{{"value", "MIN_SOLVER_CALLS"}};
        doc.as_object()["fitness_target"] = boost::json::object{{"value", 1e6}};
        expected = 6; // reached in the first iteration
        result = 0;
    }
    SECTION("with a failed evaluation, whose slot is filled with a copy") {
        GCountedSphere::failing_call = 8; // a child of the second iteration
    }
    Gem::Common::writeJsonFile(config, doc);
    Genome::GIndividualFactoryT<counted_type> factory(config);
    auto const umbrella = factory.get_as<counted_type>();
    GCountedSphere::calls = 0;
    umbrella->process();
    CHECK(GCountedSphere::calls == expected);
    CHECK(umbrella->rawFitness(result) == static_cast<double>(GCountedSphere::calls));
    GCountedSphere::failing_call = 0;
}

/******************************************************************************/

namespace {
/**
 * @brief An individual whose value follows a script: how each sub-run goes, in their order. A sub-run of
 * inProcessConfig() with three iterations makes 6 evaluations if the first iteration reaches the target
 * and 16 if none does.
 */
class GScripted : public Genome::GGenomeT<GScripted> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "MetaOptimizerTestsScripted";
    enum class Run : std::uint8_t {
        REACHES,
        MISSES,
        FAILS ///< No evaluation has a value; the last of a script
    };

    struct Config {
        bool maximize = false; ///< Whether larger values are better
        static auto keys() {
            return std::make_tuple(
                Gem::Common::setting("maximize", &Config::maximize, "Whether to maximize")
            );
        }
    };
    static Genome::GGenomeData buildGenome(Config const & /* c */) {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        return b.build();
    }
    static void applyConfig(GScripted &ind, Config const &c) {
        ind.settings().max_mode =
            c.maximize ? Gem::Geneva::MaxMode::MAXIMIZE : Gem::Geneva::MaxMode::MINIMIZE;
    }

    /** @brief Starts a script @param runs How the sub-runs go */
    static void play(std::vector<Run> runs) {
        script = std::move(runs);
        n_calls = 0;
        in_run = 0;
        current = 0;
    }
    inline static std::size_t n_calls = 0; ///< All evaluations of the script

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        std::scoped_lock const lock(mutex);
        ++n_calls;
        Run const run = script.at(current);
        if(run != Run::FAILS and ++in_run == (run == Run::REACHES ? 6UZ : 16UZ)) {
            in_run = 0;
            ++current;
        }
        double const sign = this->settings().max_mode == Gem::Geneva::MaxMode::MAXIMIZE ? -1. : 1.;
        switch(run) {
        case Run::REACHES:
            return {sign * 1.};
        case Run::MISSES:
            return {sign * 5.};
        case Run::FAILS:
            break;
        }
        return {std::numeric_limits<double>::quiet_NaN()};
    }

private:
    inline static std::mutex mutex;
    inline static std::vector<Run> script;
    inline static std::size_t in_run = 0;
    inline static std::size_t current = 0;
};

/**
 * @brief Evaluates one candidate whose sub-runs follow a script, with the target 1 (maximized: -1)
 * @param runs The script @param target The meta-optimization target @param maximize The direction
 * @param summary Receives what is printed, if given
 * @return The candidate
 */
std::unique_ptr<Individuals::GMetaOptimizerIndividualT<GScripted>> scripted(
    std::vector<GScripted::Run> const &runs,
    std::string const &target,
    bool maximize = false,
    std::string *summary = nullptr
) {
    using scripted_type = Individuals::GMetaOptimizerIndividualT<GScripted>;
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-scripted");
    auto const config = inProcessConfig(
        dir.path(),
        R"({ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } })"
    );
    auto doc = Gem::Common::parseJsonFile(config);
    auto const set = [&doc](std::string_view key, boost::json::value const &value) {
        doc.as_object()[key] = boost::json::object{{"value", value}};
    };
    set("n_runs_per_candidate", runs.size());
    set("fitness_target", maximize ? -1. : 1.);
    set("meta_optimization_target", boost::json::value(target));
    Gem::Common::writeJsonFile(config, doc);
    writeFile(
        dir.path() / "GFunctionIndividual.json", // the file inProcessConfig() names
        maximize ? R"({ "maximize": { "value": true } })" : "{}"
    );
    Genome::GIndividualFactoryT<scripted_type> factory(config);
    auto umbrella = factory.get_as<scripted_type>();
    GScripted::play(runs);
    Gem::Common::Testing::GCapturedStream const captured(std::cout);
    umbrella->process();
    if(summary != nullptr) {
        *summary = captured.text();
    }
    return umbrella;
}
} // namespace

TEST_CASE("Meta-optimizer: MIN_SOLVER_CALLS is the solver calls per success", "[geneva][meta]") {
    using enum GScripted::Run;
    constexpr double WORST = std::numeric_limits<double>::max();
    for(bool const maximize : {false, true}) {
        CAPTURE(maximize);
        auto const value = [maximize](std::vector<GScripted::Run> const &runs) {
            return scripted(runs, "MIN_SOLVER_CALLS", maximize)->rawFitness(0);
        };
        // The calls of the sub-runs that miss the target count as well: (4 * 6 + 6 * 16) / 4
        std::string summary;
        auto const four_of_ten = scripted(
            {MISSES, REACHES, MISSES, MISSES, REACHES, REACHES, MISSES, MISSES, REACHES, MISSES},
            "MIN_SOLVER_CALLS",
            maximize,
            &summary
        );
        CHECK(GScripted::n_calls == 120);
        CHECK(four_of_ten->rawFitness(0) == 30.);
        CHECK_THAT(summary, ContainsSubstring("4 of 10 sub-runs reached the target"));

        CHECK(value({REACHES, REACHES}) == 6.);
        // Without a success the worst value, which is no error
        auto const never = scripted({MISSES}, "MIN_SOLVER_CALLS", maximize);
        CHECK(never->is_processed());
        CHECK(never->rawFitness(0) == WORST);
        CHECK(value({FAILS}) == WORST);
        // A success after many calls is better than none after few
        CHECK(value({MISSES, MISSES, MISSES, REACHES}) == 54.);
        // A sub-run that failed costs its calls and throws nothing away
        double const with_failure = value({REACHES, FAILS});
        CHECK(with_failure == static_cast<double>(GScripted::n_calls));
        CHECK(with_failure > 6.);
    }
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: the final rating pools the calls of all its sub-runs",
    "[geneva][meta]"
) {
    // One sub-run per candidate, three in the final rating: 6 + 16 + 16 calls for one success. The
    // mean over three evaluations of one sub-run each would hold two worst values
    using enum GScripted::Run;
    using scripted_type = Individuals::GMetaOptimizerIndividualT<GScripted>;
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-final-pooled");
    auto const config = inProcessConfig(
        dir.path(),
        R"({ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } })"
    );
    auto doc = Gem::Common::parseJsonFile(config);
    doc.as_object()["fitness_target"] = boost::json::object{{"value", 1.}};
    Gem::Common::writeJsonFile(config, doc);
    writeFile(dir.path() / "GFunctionIndividual.json", "{}");
    Genome::GIndividualFactoryT<scripted_type> factory(config);
    auto const umbrella = factory.get_as<scripted_type>();
    CHECK(umbrella->finalRatingFactor() == 3); // the default
    GScripted::play({MISSES, REACHES, MISSES});
    CHECK(umbrella->finalRating() == std::vector<double>{38.});
    GScripted::play({REACHES});
    umbrella->process();
    CHECK(umbrella->rawFitness(0) == 6.); // the search makes one sub-run as before
}

TEST_CASE(
    "Meta-optimizer: the two criteria leave a sub-run that ended early out",
    "[geneva][meta]"
) {
    using enum GScripted::Run;
    constexpr double WORST = std::numeric_limits<double>::max();
    auto const complete = scripted({MISSES, MISSES, FAILS}, "MC_MIN_SOLVER_BEST_FITNESS");
    CHECK(complete->rawFitness(0) == 5.);
    CHECK(complete->rawFitness(1) == 16.);
    // BEST_FITNESS alone: the mean of the best values, 5, 1 and 5, in the direction of the problem
    CHECK(scripted({MISSES, REACHES, MISSES}, "BEST_FITNESS")->rawFitness(0) == 11. / 3.);
    auto const none = scripted({FAILS}, "MC_MIN_SOLVER_BEST_FITNESS");
    CHECK(none->rawFitness(0) == WORST);
    CHECK(none->rawFitness(1) == WORST);
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: the settings round-trip through their file and the serialization",
    "[geneva][meta][settings]"
) {
    Individuals::GMetaOptimizerSettings values;
    values.n_runs_per_candidate = 3;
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
        CHECK(umbrella->metaSettings().n_runs_per_candidate == 1);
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
    bad.n_runs_per_candidate = 0;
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
        R"({ "n_runs_per_candidate": { "value": 0 } })"
    );
    meta_factory_type factory(dir.path() / "GMetaOptimizerIndividual.json");
    CHECK_THROWS_WITH(factory.get_as<meta_type>(), ContainsSubstring("sub-optimizations is 0"));
    // The key of an earlier version is refused with its name now
    writeFile(dir.path() / "former.json", R"({ "n_runs_per_optimization": { "value": 1 } })");
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<Individuals::GMetaOptimizerSettings>(dir.path() / "former.json"),
        ContainsSubstring("is called \"n_runs_per_candidate\" now")
    );

    // A target changed through metaSettings() alone is refused when the individual is evaluated,
    // and so is a value that does not fit
    auto umbrella = inProcessUmbrella(dir.path(), "{}");
    umbrella->metaSettings().mo_target =
        Individuals::MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS;
    CHECK_THROWS_WITH(umbrella->process(), ContainsSubstring("setMetaSettings()"));
    auto second = inProcessUmbrella(dir.path(), "{}");
    second->metaSettings().n_runs_per_candidate = 0;
    CHECK_THROWS_WITH(second->process(), ContainsSubstring("sub-optimizations is 0"));
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer: a sub-run cut short by a stop request is not scored",
    "[.meta-stop-in-process]"
) {
    if(not Gem::Tests::inProcessOfItsOwn("[.meta-stop-in-process]")) {
        return;
    }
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
    if(not Gem::Tests::inProcessOfItsOwn("[.meta-stop-meta-ea]")) {
        return;
    }
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-stop-second");
    Gem::Common::installStopHandlers();
    auto const meta = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = 4;
    meta->settings().n_parents = 2;
    meta->settings().max_iterations = 10;
    meta->settings().report_interval = 0;
    meta->settings().checkpoint_interval = 1000;
    meta->settings().checkpoint_directory = dir.path() / "checkpoints";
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
    // Guards also against a dropped iteration that uses up one of max_iterations, or counts as one
    // without improvement: a run resumed from the final checkpoint makes it again
    CHECK(meta->iteration() == 1);
    CHECK(meta->stallCounter() == 0);
    auto const files = Fs::directory_iterator(dir.path() / "checkpoints");
    auto const resumed = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    resumed->loadCheckpoint(files->path());
    CHECK(files->path().filename().string().contains("-final-"));
    CHECK(resumed->iteration() == 0); // the last one that ran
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
printf 'rank,global_best\n0,%s\n' "$b" > records/run_best_fitness.csv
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
printf 'rank,global_best\n0,%s\n' "$k" > records/run_best_fitness.csv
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

TEST_CASE("Meta-optimizer process mode: the final rating makes more runs", "[geneva][meta]") {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-final-program");
    auto factory = programFactory(
        dir.path(),
        BUDGET_AS_FITNESS,
        LINEAR_KNOB,
        1,
        R"(, "n_runs_per_candidate": { "value": 2 }, "final_rating_factor": { "value": 2 })"
    );
    auto const umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
    CHECK(umbrella->finalRatingFactor() == 2);
    umbrella->setAssignedIteration(2);
    CHECK(umbrella->finalRating() == std::vector<double>{4.}); // the budget of iteration 2
    std::string const log = Gem::Common::loadTextDataFromFile(dir.path() / "runs.log");
    std::istringstream lines(log);
    std::size_t starts = 0;
    for(std::string line; std::getline(lines, line);) {
        starts += line.starts_with("start") ? 1 : 0;
    }
    CHECK(starts == 4);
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
        CHECK_THAT(
            tuningRefusal(
                "cap",
                [](Fs::path const &, Object &t) { t["budget"].as_object()["cap"] = 5e9; }
            ),
            ContainsSubstring("The budget needs cap <= 4294967295")
        );
        for(double const upper : {3e9, 2.5}) {
            CHECK_THAT(
                tuningRefusal(
                    "int32",
                    [upper](Fs::path const &, Object &t) {
                        auto &knob = t["knobs"].as_array()[0].as_object();
                        knob["type"] = "int";
                        knob["lower"] = 0;
                        knob["init"] = 1;
                        knob["upper"] = upper;
                    }
                ),
                ContainsSubstring("lower, init and upper are whole numbers of 32 bits")
            );
        }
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
            ContainsSubstring("The configuration directory ") &&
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
        tuningRefusal("runs", none, R"(, "n_runs_per_candidate": { "value": 0 })"),
        ContainsSubstring("n_runs_per_candidate must be at least 1")
    );
    CHECK_THAT(
        tuningRefusal("concurrent", none, R"(, "max_concurrent_runs": { "value": 0 })"),
        ContainsSubstring("max_concurrent_runs must be at least 1")
    );
    CHECK_THAT(
        tuningRefusal("time", none, R"(, "sub_run_startup_allowance": { "value": -1 })"),
        ContainsSubstring(
            "sub_run_startup_allowance and sub_run_time_per_iteration must not be negative"
        )
    );
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: every candidate of a meta-iteration gets its budget",
    "[geneva][meta]"
) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-budget");
    // The runs of the search alone, without those of the final rating
    auto factory = programFactory(
        dir.path(),
        BUDGET_AS_FITNESS,
        LINEAR_KNOB,
        1,
        R"(, "final_rating_factor": { "value": 0 })"
    );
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
    // A run of budget b takes b/5 s: 0.4 s in the first meta-iteration, twice that in the second
    auto factory = programFactory(
        dir.path(),
        "s=0.$(sed -n 's/.*\"value\": *\\([0-9]*\\).*/\\1/p' config/B.json); sleep $s; sleep $s\n" +
            std::string(BUDGET_AS_FITNESS),
        LINEAR_KNOB,
        2
    );
    auto const meta = programMetaEA(*factory);
    meta->settings().max_iterations = 10;
    meta->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::milliseconds(6000)};
    meta->optimize();

    // The first meta-iteration takes four runs of 0.4 s, the second its two children's of 0.8 s. The
    // third would take twice that, 3.2 s, and end at 6.4 s, so the run ends after the second. Without
    // the growth of the budget the third would be expected to end at 4.8 s, and would run. The start of
    // a program adds to each run; the second meta-iteration begins as long as the first took at most 3 s.
    CHECK(meta->iteration() == 2);
    CHECK(meta->lastHalt().value_or(OA::Halt{}).name == "max_duration");
}

/******************************************************************************/

namespace {
/** @brief A sphere of one double whose evaluation takes 100 ms and counts those running beside it */
class GSlowSphere : public Genome::GGenomeT<GSlowSphere> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "MetaTestsSlowSphere";
    static inline std::atomic<int> running{0}; ///< The evaluations that run now
    static inline std::atomic<int> most{0};    ///< The most that ran at the same time

    GSlowSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        int const now = ++running;
        for(int seen = most; seen < now and not most.compare_exchange_weak(seen, now);) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        --running;
        double const x = this->parameterValues<double>().at(0);
        return {x * x};
    }
};
} // namespace

TEST_CASE("Meta-EA: the time limit of the whole run is looked ahead as well", "[geneva][meta]") {
    // The first iteration takes 0.3 s, and one more would end beyond 0.45 s. Guards against a run
    // that is late by a whole iteration, which nothing can break off
    auto const meta = std::make_shared<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = 3;
    meta->settings().n_parents = 1;
    meta->settings().max_iterations = 4;
    meta->settings().max_stall_iterations = 0;
    meta->settings().report_interval = 0;
    meta->setNOrchestrationThreads(1);
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(meta);
    go.push_back(std::make_unique<GSlowSphere>());
    go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::milliseconds(450)});
    go.optimize();
    CHECK(meta->iteration() == 1);
    CHECK(go.lastHalt().value_or(OA::Halt{}).name == "max_run_duration");
}

TEST_CASE("Meta-EA: the look-ahead counts the candidates of the next iteration", "[geneva][meta]") {
    // The first iteration rates the parents and the children, the later ones the children alone. Guards
    // against a run that ends early although its next iteration fits, and one that is late because it
    // counted candidates where all are evaluated at once
    auto const meta = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    meta->settings().population_size = 4;
    meta->settings().n_parents = 2;
    meta->settings().max_iterations = 10;
    meta->settings().max_stall_iterations = 0;
    meta->settings().report_interval = 0;
    std::uint32_t expected = 0;
    std::chrono::milliseconds limit{0};
    SECTION("one after the other: 0.4 s, 0.6 s; a third iteration would end at 0.8 s") {
        meta->setNOrchestrationThreads(1);
        limit = std::chrono::milliseconds(700);
        expected = 2;
    }
    SECTION("all at once: 0.1 s; a second iteration takes as long as the first") {
        meta->setNOrchestrationThreads(4);
        limit = std::chrono::milliseconds(180);
        expected = 1;
    }
    meta->settings().max_duration = Gem::Common::GHmsDuration{limit};
    meta->push_back(std::make_unique<GSlowSphere>());
    meta->optimize();
    CHECK(meta->iteration() == expected);
    CHECK(meta->lastHalt().value_or(OA::Halt{}).name == "max_duration");
}

namespace {
/** Gives a run a limit in its first iteration */
class GLateMetaLimit final
  : public Gem::Common::GReflectiveInterfaceT<GLateMetaLimit, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "MetaTestsLateLimit";

    OA::GOptimizationAlgorithmSettings *settings = nullptr; ///< Those of the algorithm

private:
    void observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &) override {
        if(when == Gem::Geneva::InfoMode::ITERATION) {
            settings->max_iterations = 1;
        }
    }
};
} // namespace

TEST_CASE("Meta-EA: a run that nothing ends begins with a warning", "[geneva][meta]") {
    // Its look-ahead of a time limit ends nothing where there is no such limit
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
    OA::GMetaEvolutionaryAlgorithm meta;
    auto const limit = std::make_shared<GLateMetaLimit>();
    limit->settings = &meta.settings();
    meta.settings().population_size = 2;
    meta.settings().n_parents = 1;
    meta.settings().max_iterations = 0;
    meta.settings().max_stall_iterations = 0;
    meta.setNOrchestrationThreads(1);
    meta.registerMonitor(limit);
    meta.push_back(std::make_unique<GSlowSphere>());
    meta.optimize();
    CHECK(log->messagesWith({"Nothing but a stop request can end"}).size() == 1);
}

TEST_CASE("Meta-EA: a second run of the same object behaves as the first", "[geneva][meta]") {
    // A run of four iterations with two children takes 0.8 to 0.9 s, so that max_duration ends none
    // of the three, but would end the third if the time of the runs before counted
    OA::GMetaEvolutionaryAlgorithm meta;
    meta.settings().population_size = 3;
    meta.settings().n_parents = 1;
    meta.settings().max_iterations = 4;
    meta.settings().max_stall_iterations = 0;
    meta.settings().report_interval = 0;
    meta.settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(2)};
    meta.setNOrchestrationThreads(1);
    meta.push_back(std::make_unique<GSlowSphere>());
    GSlowSphere::most = 0; // whatever an earlier test case left
    for(int run = 1; run <= 3; ++run) {
        CAPTURE(run);
        meta.optimize();
        CHECK(meta.iteration() == 4);
    }
    CHECK(GSlowSphere::most == 1);

    // The number of threads is a setting of the next run as well
    meta.setNOrchestrationThreads(2);
    meta.optimize();
    CHECK(GSlowSphere::most == 2);
}

/******************************************************************************/

TEST_CASE(
    "Meta-optimizer process mode: a run ended by a stop request is not scored",
    "[.meta-stop-program]"
) {
    if(not Gem::Tests::inProcessOfItsOwn("[.meta-stop-program]")) {
        return;
    }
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
    "Meta-optimizer: a log-scaled knob at a bound has the value of the bound",
    "[geneva][meta]"
) {
    // 10^log10(b) is just below b for about one bound in twelve. Guards against a run that is given a
    // value outside the range of its knob
    for(int i = 1; i < 1000; ++i) {
        double const bound = 0.001 * i;
        std::vector<Individuals::GMetaKnob> const knobs{
            {.file = "T.json",
             .key = "knob",
             .is_integer = false,
             .is_log = true,
             .lower = bound,
             .upper = 10.,
             .init = bound}
        };
        GKnobGenome genome;
        genome.setGenome(Individuals::metaKnobGenome(knobs));
        CHECK(Individuals::metaKnobValues(genome, knobs).front() >= bound);
    }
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
        R"(, "sub_run_startup_allowance": { "value": 0.5 }, "sub_run_time_per_iteration": { "value": 0.25 })"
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

namespace {

/**
 * @brief The fitness a process umbrella reads from a run that records @p csv
 * @param csv The content of records/run_best_fitness.csv
 * @return The fitness
 * @throws GException if the umbrella refuses the file
 */
double fitnessRecordedAs(std::string const &csv) {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-recorded");
    writeFile(dir.path() / "recorded.csv", csv);
    auto factory = programFactory(
        dir.path(),
        "mkdir -p records\ncp " + (dir.path() / "recorded.csv").string() +
            " records/run_best_fitness.csv\n"
    );
    auto const umbrella = factory->get_as<Individuals::GMetaOptimizerProgramIndividual>();
    umbrella->process();
    return umbrella->rawFitness(0);
}

} // namespace

TEST_CASE(
    "Meta-optimizer process mode: the recorded best fitness is read as the recorder wrote it",
    "[geneva][meta]"
) {
    SECTION("the last row of rank 0 counts") {
        CHECK(fitnessRecordedAs("rank,global_best\n0,3.5\n1,7\n0,2.5\n1,6\n") == 2.5);
    }
    SECTION("a value below the smallest normal number, as of a run that ended almost at 0") {
        CHECK(fitnessRecordedAs("rank,global_best\n0,1e-310\n") == 1e-310);
    }
    SECTION("a last row cut before its line break does not count: its number may be cut, too") {
        CHECK(fitnessRecordedAs("rank,global_best\n0,2.5\n0,1") == 2.5);
        CHECK_THROWS_WITH(
            fitnessRecordedAs("rank,global_best\n0,1"),
            ContainsSubstring("run_best_fitness.csv") && ContainsSubstring("holds no row of rank 0")
        );
    }
    SECTION("a comma inside a quoted text does not separate fields") {
        CHECK(fitnessRecordedAs("algorithm,rank,global_best\n\"EA, tuned\",0,2.5\n") == 2.5);
    }
    SECTION("a field that is no number is refused with the file and the field") {
        CHECK_THROWS_WITH(
            fitnessRecordedAs("rank,global_best\n0,2.5x\n"),
            ContainsSubstring("run_best_fitness.csv") && ContainsSubstring("\"2.5x\"")
        );
    }
    SECTION("a file without the two columns is refused") {
        CHECK_THROWS_WITH(
            fitnessRecordedAs("rank,fitness\n0,2.5\n"),
            ContainsSubstring("has no columns rank and global_best")
        );
    }
}

// Hidden: it needs a C locale the host may lack, so it runs as a CTest entry of its own, which
// shows as not run where none is installed
TEST_CASE(
    "Meta-optimizer process mode: the recorded best fitness does not follow LC_NUMERIC",
    "[.meta-c-locale]"
) {
    Gem::Weft::Testing::GDecimalCommaLocale const comma;
    if(not comma.cLocaleHasDecimalComma()) {
        SKIP("no locale with a decimal comma is installed for LC_NUMERIC");
    }
    CHECK(fitnessRecordedAs("rank,global_best\n0,2.5\n") == 2.5);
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
    std::ifstream in(dir.path() / "records" / "meta_optimization.csv");
    std::vector<std::vector<std::string>> rows;
    while(auto row = Gem::Common::Record::readCsvRow(in)) {
        REQUIRE(row->size() == 6);
        rows.push_back(std::move(*row));
    }
    REQUIRE(rows.size() == 1 + 2 + 2);
    CHECK(rows[0][3] == "rank");
    CHECK(rows[0][4] == "fitness");
    CHECK(rows[0][5] == "T.json:knob");
    for(std::size_t i = 1; i < rows.size(); ++i) {
        CHECK(rows[i][3] == std::to_string((i - 1) % 2));
        CHECK(rows[i][4] == (i <= 2 ? "1" : "2"));
    }
    CHECK(Fs::exists(dir.path() / "records" / "meta_optimization.C"));

    // The in-process umbrella states the knobs of its tuning description, as "FILE:KEY"
    auto const in_process = inProcessUmbrella(dir.path(), "{}");
    auto const knobs = in_process->knobs();
    REQUIRE(knobs.size() == 2);
    CHECK(
        knobs.front() ==
        std::pair<std::string, double>{"GSubEvolutionaryAlgorithm.json:population/n_parents", 1.}
    );
}

/******************************************************************************/

TEST_CASE(
    "Meta-EA: an interrupted first meta-iteration is dropped without a checkpoint",
    "[.meta-stop-first]"
) {
    if(not Gem::Tests::inProcessOfItsOwn("[.meta-stop-first]")) {
        return;
    }
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-stop-first");
    Gem::Common::installStopHandlers();
    g_stop_from = 0;
    auto const meta = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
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
    CHECK(meta->iteration() == 0);
    CHECK(meta->size() == 4);
    CHECK(not Fs::exists(dir.path() / "checkpoints"));
    CHECK(meta->settings().checkpoint_interval == 1); // the user's setting is left as it was
    Gem::Common::Record::recorder().closeAll();
}

/******************************************************************************/

TEST_CASE(
    "GOptimizer: a run stopped before anything was evaluated ends without a result",
    "[.optimizer-stop-unevaluated]"
) {
    if(not Gem::Tests::inProcessOfItsOwn("[.optimizer-stop-unevaluated]")) {
        return;
    }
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
// The in-process umbrella reads the format of the program form: each knob is a key of the sub-EA's
// configuration, which it sets, or of its adaption file; a knob the settings do not have, of
// another file, or a part only the program form reads is refused; a missing description is
// written with the default
TEST_CASE("Meta-optimizer: the in-process knobs are keys of the sub-EA's files", "[geneva][meta]") {
    Gem::Common::GRunDirectory const dir(Fs::temp_directory_path(), "geneva-meta-keys");
    std::string const sub_ea =
        R"({ "max_iterations": { "value": 2 }, "max_stall_iterations": { "value": 0 } })";

    SECTION("a key of the adaption file is set in its content") {
        writeFile(
            dir.path() / "adaption.json",
            R"({ "defaults": { "double": { "sigma": { "value": 0.1 } } } })"
        );
        auto const config = inProcessConfig(
            dir.path(),
            sub_ea,
            R"(, { "file": "adaption.json", "key": "defaults/double/sigma", "type": "double",
                   "lower": 0.001, "upper": 1, "init": 0.2, "scale": "log" })"
        );
        auto doc = Gem::Common::parseJsonFile(config);
        doc.as_object()["sub_adaption_config"] =
            boost::json::object{{"value", (dir.path() / "adaption.json").string()}};
        doc.as_object()["meta_optimization_target"] =
            boost::json::object{{"value", "MC_MIN_SOLVER_BEST_FITNESS"}};
        Gem::Common::writeJsonFile(config, doc);
        meta_factory_type factory(config);
        auto umbrella = factory.get_as<meta_type>();
        REQUIRE(umbrella->knobs().size() == 3);
        CHECK(std::abs(umbrella->knobs().back().second - 0.2) < 1e-9);
        umbrella->process();
        CHECK(umbrella->rawFitness(1) == 11.); // the parent and twice its five children
    }

    SECTION("a knob that does not fit is refused") {
        auto const refused = [&dir, &sub_ea](std::string const &knob) {
            meta_factory_type factory(inProcessConfig(dir.path(), sub_ea, knob));
            return factory.get_as<meta_type>();
        };
        CHECK_THROWS_WITH(
            refused(R"(, { "file": "GSubEvolutionaryAlgorithm.json", "key": "population/sizes",
                           "type": "int", "lower": 1, "upper": 2, "init": 1 })"),
            ContainsSubstring("There is no setting \"population/sizes\"")
        );
        CHECK_THROWS_WITH(
            refused(R"(, { "file": "GSubEvolutionaryAlgorithm.json", "key": "sorting_mode",
                           "type": "int", "lower": 0, "upper": 2, "init": 1 })"),
            ContainsSubstring("is not a number")
        );
        CHECK_THROWS_WITH(
            refused(R"(, { "file": "other.json", "key": "x", "type": "int", "lower": 1,
                           "upper": 2, "init": 1 })"),
            ContainsSubstring("neither the sub-EA's configuration")
        );
        writeFile(dir.path() / "GMetaOptimizerTuning.json", R"({ "program": "x", "knobs": [] })");
        meta_factory_type factory(dir.path() / "GMetaOptimizerIndividual.json");
        CHECK_THROWS_WITH(factory.get_as<meta_type>(), ContainsSubstring("\"knobs\" only"));
    }

    SECTION("a missing description is written with the default, and the adaption file it needs") {
        auto const config = inProcessConfig(dir.path(), sub_ea);
        Fs::remove(dir.path() / "GMetaOptimizerTuning.json");
        meta_factory_type factory(config);
        auto const umbrella = factory.get_as<meta_type>();
        REQUIRE(Fs::exists(dir.path() / "GMetaOptimizerTuning.json"));
        // The size of the population is fixed: with equal iterations it would stand for the effort
        CHECK(std::ranges::equal(labelsOf(*umbrella), DEFAULT_KNOBS));
        // The start values are the settings a sub-EA has without the knobs
        OA::GEvolutionaryAlgorithmSettings const ea;
        CHECK(umbrella->knobs()[2].second == ea.learning_rate_c);
        CHECK(std::abs(umbrella->knobs()[3].second - OA::GaussSettings{}.sigma) < 1e-9);
        Individuals::GFunctionIndividual const sub =
            *Genome::GIndividualFactoryT<Individuals::GFunctionIndividual>(
                 dir.path() / "GFunctionIndividual.json"
            )
                 .get_as<Individuals::GFunctionIndividual>();
        CHECK(
            OA::GAdaptionRules(dir.path() / "GSubAdaption.json").resolve(sub) ==
            OA::defaultAdaptionConfig(sub)
        );
    }

    SECTION("the knob learning_rate_c sets the rate at which the sub-EA adapts its step widths") {
        auto const config = inProcessConfig(dir.path(), sub_ea);
        Fs::remove(dir.path() / "GMetaOptimizerTuning.json");
        meta_factory_type factory(config);
        auto umbrella = factory.get_as<meta_type>();
        umbrella->setParameterValues<double>(
            std::vector<double>{0., std::log10(4.), std::log10(0.003)}
        );
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
        umbrella->process();
        // Two groups of one value with an automatic rate: 4/2
        auto const rates = log->messagesWith({"automatic sigma_sigma"});
        REQUIRE(rates.size() == 1);
        CHECK_THAT(
            rates.front(),
            ContainsSubstring("is 2 on 2 floating-point group(s) whose sigma learns") and
                ContainsSubstring("learning_rate_c 4 ")
        );
    }

    SECTION("without an adaption file the default has no knob of one") {
        auto const config = inProcessConfig(dir.path(), sub_ea);
        Fs::remove(dir.path() / "GMetaOptimizerTuning.json");
        auto doc = Gem::Common::parseJsonFile(config);
        doc.as_object()["sub_adaption_config"] = boost::json::object{{"value", ""}};
        Gem::Common::writeJsonFile(config, doc);
        meta_factory_type factory(config);
        auto umbrella = factory.get_as<meta_type>();
        CHECK(std::ranges::equal(labelsOf(*umbrella), DEFAULT_KNOBS | std::views::take(3)));
        CHECK_FALSE(Fs::exists(dir.path() / "GSubAdaption.json"));
        CHECK_NOTHROW(umbrella->process());
    }
}
