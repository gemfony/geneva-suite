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
 * Tests of the library individuals' settings descriptions: every Config round-trips through its
 * file, and a value that does not fit is refused (check()), never corrected. Every configuration
 * file the tree ships is read by the class that owns it.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GArchiveNamed.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GSerializableFunctionObjectT.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GSettingsKeyTests.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/genome/GProblemPolicy.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "weft/GArchivePolymorphic.hpp"

namespace Individuals = Gem::Geneva::Individuals;
using Catch::Matchers::ContainsSubstring;

namespace {

using Gem::Common::Testing::scratchPath;

/** Writes @p config to a file and reads it back into a default-constructed Config */
template <typename config_type>
config_type roundTrip(const std::string &tag, const config_type &config) {
    const auto path = scratchPath(tag + ".json");
    Gem::Common::writeSettings(path, config);
    return Gem::Common::readSettings<config_type>(path);
}

} // namespace

TEST_CASE(
    "Every configuration file the tree ships is read by the class that owns it",
    "[settings]"
) {
    // Guards against a shipped file that keeps a key that has a new name: it would be read only by
    // a user. Not here: config-overrides.json, which the build applies to the files the programs
    // write (GConfigOverlay refuses a key they do not hold), and post-optimization.json, applied by
    // the tests of its examples.
    namespace Fs = std::filesystem;
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    // A copy is read, so that nothing can write into the source tree
    const auto read = []<typename settings_type>(const Fs::path &file, const settings_type &) {
        const auto copy = scratchPath("shipped.json");
        Fs::copy_file(file, copy, Fs::copy_options::overwrite_existing);
        CHECK_NOTHROW(Gem::Common::readSettings<settings_type>(copy));
        Fs::remove(copy);
    };
    const auto read_adaption = [](const Fs::path &file) {
        const auto root = Gem::Common::parseJsonFile(file).as_object(); // a copy
        const auto names = [&root](const char *key) {
            std::vector<std::string> found{""};
            if(const auto *const entries = root.if_contains(key)) {
                for(const auto &entry : entries->as_object()) {
                    found.emplace_back(entry.key());
                }
            }
            return found;
        };
        // The entries of the labels and containers are read only when a group is resolved
        CHECK_NOTHROW([&] {
            const OA::GAdaptionRules rules(file);
            for(const auto &label : names("labels")) {
                for(const auto &container : names("containers")) {
                    (void)rules.settingsFor("double", label, container);
                }
            }
        }());
    };

    const Fs::path root = Fs::path(GENEVA_ADAPTION_DIR).parent_path();
    std::size_t n_files = 0;
    for(const std::string directory :
        {"adaption", "project-template", "examples", "benchmarks", "docprograms"}) {
        for(const auto &entry : Fs::recursive_directory_iterator(root / directory)) {
            const std::string name = entry.path().filename().string();
            if(entry.path().extension() != ".json" || name == "config-overrides.json" ||
               name == "post-optimization.json") {
                continue;
            }
            INFO(entry.path().string());
            ++n_files;
            if(directory == "adaption" || name.ends_with("Adaption.json") ||
               name.ends_with("_adaption.json")) {
                read_adaption(entry.path());
            }
            else if(name == "GEvolutionaryAlgorithm.json") {
                read(entry.path(), OA::GEvolutionaryAlgorithmSettings{});
            }
            else if(name == "GMetaOptimizerProgramIndividual.json") {
                read(entry.path(), Individuals::GMetaOptimizerProgramIndividual::Config{});
            }
            else {
                FAIL_CHECK("no class is named here that reads this file");
            }
        }
    }
    CHECK(n_files >= 15);
}

TEST_CASE("The library individuals' Configs round-trip through their files", "[geneva][settings]") {
    {
        Individuals::GFunctionIndividual::Config c;
        c.par_dim = 7;
        c.min_var = -3.;
        CHECK(roundTrip("function", c).par_dim == 7);
        CHECK(roundTrip("function", c).min_var == -3.);
    }
    {
        Individuals::GDelayIndividual::Config c;
        c.may_crash = true;
        c.throw_probability = 0.5;
        c.delays = "(0,1)";
        const auto r = roundTrip("delay", c);
        CHECK(r.may_crash);
        CHECK(r.throw_probability == 0.5);
        CHECK(r.delays == "(0,1)");
    }
    {
        Individuals::GExternalEvaluatorIndividual::Config c;
        c.evaluation_time_limit.value = std::chrono::seconds(90);
        c.program_name = "./other.py";
        const auto r = roundTrip("external", c);
        CHECK(r.evaluation_time_limit.value == std::chrono::seconds(90));
        CHECK(r.program_name == "./other.py");
    }
    {
        Individuals::GLineFitIndividual::Config c;
        c.data_file = "points.txt";
        CHECK(roundTrip("linefit", c).data_file == "points.txt");
    }
    {
        Individuals::GMetaOptimizerProgramIndividual::Config c;
        c.n_runs_per_candidate = 3;
        CHECK(roundTrip("program", c).n_runs_per_candidate == 3);
    }
    {
        Individuals::GNeuralNetworkIndividual::Config c;
        c.min_var = -0.25;
        CHECK(roundTrip("network", c).min_var == -0.25);
    }
}

TEST_CASE(
    "The meta-optimizer's program mode refuses a key of an earlier version with its name now",
    "[geneva][settings]"
) {
    const auto path = scratchPath("former-program-key.json");
    for(const auto &[former, key] :
        {std::pair<std::string, std::string>{"n_runs_per_optimization", "n_runs_per_candidate"},
         std::pair<std::string, std::string>{"sub_run_start_time", "sub_run_startup_allowance"}}) {
        CAPTURE(former);
        std::ofstream(path) << R"({ ")" << former << R"(": { "value": 1 } })";
        CHECK_THROWS_WITH(
            Gem::Common::readSettings<Individuals::GMetaOptimizerProgramIndividual::Config>(path),
            ContainsSubstring("is called \"" + key + "\" now")
        );
        std::filesystem::remove(path);
    }
}

TEST_CASE(
    "GDelayIndividual refuses a throw likelihood below zero or above one",
    "[geneva][settings]"
) {
    const auto path = scratchPath("delay-likelihood.json");
    std::ofstream(path) << R"({ "throw_behaviour": { "may_throw": { "value": true },
                                "throw_probability": { "value": 1.5 } } })";
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<Individuals::GDelayIndividual::Config>(path),
        ContainsSubstring("The throw_probability of GDelayIndividual is 1.5; it must lie in [0, 1]")
    );
    // The pair keeps its group key in the file
    std::filesystem::remove(path);
    (void)Gem::Common::readSettings<Individuals::GDelayIndividual::Config>(path);
    const std::string text = Gem::Common::loadTextDataFromFile(path);
    CHECK(text.contains("\"throw_behaviour\""));
}

TEST_CASE(
    "A re-keyed individual factory takes its defaults from a fresh Config",
    "[geneva][settings]"
) {
    // The first file sets par_dim; the second file has no par_dim, the third does not exist: both
    // must give the Config's own default, not the first file's value
    const auto first = scratchPath("rekey-first.json");
    const auto second = scratchPath("rekey-second.json");
    const auto third = scratchPath("rekey-third.json");
    std::ofstream(first) << R"({ "par_dim": { "value": 7 } })";
    std::ofstream(second) << R"({ "min_var": { "value": -5.0 } })";
    const std::size_t def_dim = Individuals::GFunctionIndividual::Config{}.par_dim;
    REQUIRE(def_dim != 7);

    Individuals::GFunctionIndividualFactory factory(first);
    CHECK(
        factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>().size() == 7
    );

    factory.setConfigFile(second);
    CHECK(
        factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>().size() ==
        def_dim
    );

    factory.setConfigFile(third);
    CHECK(
        factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>().size() ==
        def_dim
    );
    const auto doc = Gem::Common::parseJsonFile(third);
    CHECK(doc.at("par_dim").at("default").to_number<std::size_t>() == def_dim);
}

// The products of the factory start at random values within the init range of their file, not in its
// middle: the middle of the range is the optimum of most benchmark functions, so a run seeded there
// would report success without a search. Of 20 products of 4 parameters, not one may have all its
// values at the middle, and their values differ from each other.
TEST_CASE("GFunctionIndividual's factory draws every product at random", "[geneva][settings]") {
    const auto file = scratchPath("random-start.json");
    std::ofstream(file) << R"({ "par_dim": { "value": 4 }, "min_var": { "value": -2.0 }, )"
                        << R"("max_var": { "value": 6.0 } })";
    Individuals::GFunctionIndividualFactory factory(file);

    std::set<std::vector<double>> products;
    for(int i = 0; i < 20; ++i) {
        auto const values =
            factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>();
        REQUIRE(values.size() == 4);
        CHECK(values != std::vector<double>(4, 2.)); // 2 is the middle of [-2, 6)
        for(double const x : values) {
            CHECK(x >= -2.);
            CHECK(x < 6.);
        }
        products.insert(values);
    }
    CHECK(products.size() == 20);
}

TEST_CASE(
    "GFunctionIndividual refuses a setting that does not fit its function",
    "[geneva][settings]"
) {
    using Individuals::GFunctionIndividual;
    const auto config_file = scratchPath("function-individual-refusals.json");

    // A function of at least two dimensions, given fewer
    for(const auto function :
        {Individuals::SolverFunction::ROSENBROCK, Individuals::SolverFunction::ACKLEY}) {
        GFunctionIndividual::Config config;
        config.par_dim = 1;
        config.demo_function = function;
        CHECK_THROWS_WITH(
            GFunctionIndividual::buildConfigured(config, config_file),
            ContainsSubstring("function " + Gem::Common::enumName(function)) &&
                ContainsSubstring("requires at least 2 dimensions, but the genome has only 1")
        );
    }

    // A parameter type that is none of the types (a value set in code: the file names a type)
    GFunctionIndividual::Config config;
    config.p_t = static_cast<Individuals::ParameterType>(99);
    CHECK_THROWS_WITH(
        GFunctionIndividual::buildGenome(config),
        ContainsSubstring("Found invalid parameter_type: ")
    );
}

TEST_CASE(
    "The benchmark individual of the Pareto fronts refuses what its problem does not take",
    "[geneva][settings]"
) {
    using Individuals::GParetoBenchmarkIndividual;
    using Individuals::ParetoBenchmark;
    CHECK_THROWS_WITH(
        GParetoBenchmarkIndividual(ParetoBenchmark::ZDT1, 4, 3),
        ContainsSubstring("the problem ZDT1 does not take 3 criteria")
    );
    CHECK_THROWS_WITH(
        GParetoBenchmarkIndividual(ParetoBenchmark::DTLZ2, 1, 3),
        ContainsSubstring("the problem DTLZ2 takes at least ") &&
            ContainsSubstring(" parameters, not 1")
    );
    CHECK_THROWS_WITH(
        GParetoBenchmarkIndividual(ParetoBenchmark::DTLZ2, 5, 1),
        ContainsSubstring("the problem DTLZ2 does not take 1 criteria")
    );
}

TEST_CASE("The line fit reads its data points from its file", "[geneva][settings][linefit]") {
    using Individuals::GLineFitIndividual;
    using Points = std::vector<std::tuple<double, double>>;
    const auto file = scratchPath("line-fit-points.dat");
    std::ofstream(file) << "# x y\n0 2\n\n  1\t 5.5  \n   # an indented comment\n\t\n-2.5e0 +8\r\n";
    GLineFitIndividual ind(Points{{7., 7.}}); // replaced, not kept
    GLineFitIndividual::applyConfig(ind, {.data_file = file});
    CHECK(ind == GLineFitIndividual(Points{{0., 2.}, {1., 5.5}, {-2.5, 8.}}));

    // An empty path is a dry run without points
    GLineFitIndividual::applyConfig(ind, {});
    CHECK(ind == GLineFitIndividual(Points{}));

    // A line that is not two numbers: taking the first two for the point would fit another line
    // than the user's data give
    for(std::string const line :
        {"1", "1 2,5", "1,5 2", "1 2 3", "1 2abc", "x y", "1 2 # a comment behind the point"}) {
        std::ofstream(file) << "0 2\n" << line << "\n3 4\n";
        CHECK_THROWS_WITH(
            GLineFitIndividual::applyConfig(ind, {.data_file = file}),
            ContainsSubstring("\"" + line + "\"") && ContainsSubstring(file.string())
        );
    }
}

TEST_CASE("The fitness of the line fit is the root of the summed squares", "[geneva][linefit]") {
    using Individuals::GLineFitIndividual;
    const auto fitness = [](double offset, double slope) {
        // Four points on y = 2 + 3x
        GLineFitIndividual ind(
            std::vector<std::tuple<double, double>>{{0., 2.}, {1., 5.}, {-1., -1.}, {4., 14.}}
        );
        ind.setParameterValues<double>(std::vector{offset, slope}, Gem::Geneva::ActivityMode::ALL);
        CHECK(ind.getLine() == std::tuple{offset, slope});
        ind.process();
        return ind.rawFitness(0);
    };
    CHECK(fitness(2., 3.) == 0.);
    CHECK(fitness(3., 3.) == Catch::Approx(2.));             // four deviations of 1
    CHECK(fitness(2., 4.) == Catch::Approx(std::sqrt(18.))); // deviations x: 0, 1, -1, 4
}

// The key a user writes reaches the member it names: of two members of one type exchanged between
// their keys the problem would take each value for the other, without a word.
TEST_CASE("Each key of the individuals' settings holds its member", "[geneva][settings]") {
    using Gem::Common::Testing::checkSettingKeys;
    {
        using S = Gem::Geneva::Genome::GGenomeSettings;
        checkSettingKeys<S>(
            std::pair("eval_policy", &S::eval_policy),
            std::pair("sigmoid_scale", &S::sigmoid_scale),
            std::pair("barrier", &S::barrier),
            std::pair("max_mode", &S::max_mode),
            std::pair("constraint_combiner_policy", &S::constraint_combiner_policy)
        );
    }
    {
        using S = Individuals::GDelayIndividual::Config;
        checkSettingKeys<S>(
            std::pair("n_variables", &S::n_variables),
            std::pair("delays", &S::delays),
            std::pair("sleep_randomly", &S::sleep_randomly),
            std::pair("lower_rand_sleep_boundary", &S::lower_rand_sleep_boundary),
            std::pair("upper_rand_sleep_boundary", &S::upper_rand_sleep_boundary),
            std::pair("result_file", &S::result_file),
            std::pair("short_result_file", &S::short_result_file),
            std::pair("n_measurements", &S::n_measurements),
            std::pair("inter_measurement_delay", &S::inter_measurement_delay),
            std::pair("throw_behaviour/may_throw", &S::may_crash),
            std::pair("throw_behaviour/throw_probability", &S::throw_probability)
        );
    }
    {
        using S = Individuals::GExternalEvaluatorIndividual::Config;
        checkSettingKeys<S>(
            std::pair("program_name", &S::program_name),
            std::pair("custom_options", &S::custom_options),
            std::pair("parameter_file", &S::parameter_file_base_name),
            std::pair("init_values", &S::init_values),
            std::pair("remove_exec_temporaries", &S::remove_exec_temporaries),
            std::pair("evaluation_time_limit", &S::evaluation_time_limit),
            std::pair("output_silence_limit", &S::output_silence_limit),
            std::pair("end_on_stop_request", &S::end_on_stop_request)
        );
    }
    {
        using S = Individuals::GFunctionIndividual::Config;
        checkSettingKeys<S>(
            std::pair("par_dim", &S::par_dim),
            std::pair("min_var", &S::min_var),
            std::pair("max_var", &S::max_var),
            std::pair("parameter_type", &S::p_t),
            std::pair("demo_function", &S::demo_function)
        );
    }
    {
        using S = Individuals::GLineFitIndividual::Config;
        checkSettingKeys<S>(std::pair("data_file", &S::data_file));
    }
    {
        using S = Individuals::GMetaOptimizerSettings;
        checkSettingKeys<S>(
            std::pair("tuning_file", &S::tuning_file),
            std::pair("n_runs_per_candidate", &S::n_runs_per_candidate),
            std::pair("final_rating_factor", &S::final_rating_factor),
            std::pair("fitness_target", &S::fitness_target),
            std::pair("meta_optimization_target", &S::mo_target),
            std::pair("sub_ea_config", &S::sub_ea_config),
            std::pair("sub_adaption_config", &S::sub_adaption_config),
            std::pair("sub_individual_config", &S::sub_individual_config)
        );
    }
    {
        using S = Individuals::GMetaOptimizerProgramIndividual::Config;
        checkSettingKeys<S>(
            std::pair("tuning_file", &S::tuning_file),
            std::pair("n_runs_per_candidate", &S::n_runs_per_candidate),
            std::pair("final_rating_factor", &S::final_rating_factor),
            std::pair("max_concurrent_runs", &S::max_concurrent_runs),
            std::pair("sub_run_startup_allowance", &S::sub_run_startup_allowance),
            std::pair("sub_run_time_per_iteration", &S::sub_run_time_per_iteration),
            std::pair("run_directory", &S::run_directory)
        );
    }
    {
        using S = Individuals::GNeuralNetworkIndividual::Config;
        checkSettingKeys<S>(
            std::pair("min_var", &S::min_var),
            std::pair("max_var", &S::max_var),
            std::pair("transfer_function", &S::t_f)
        );
    }
}

/******************************************************************************/
// A factory travels in the archive of what holds it (a meta-optimizer's individual) and takes its
// file and its processors along; the products of the copy would otherwise lack them.
namespace {
/** Notes that it ran, with a number of its own */
class GNotingProcessor final
  : public Gem::Common::GSerializableFunctionObjectT<Gem::Geneva::Genome::GGenome> {
    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int) {
        using base_type = Gem::Common::GSerializableFunctionObjectT<Gem::Geneva::Genome::GGenome>;
        Gem::Common::archiveNamedBase<base_type>(ar, "GSerializableFunctionObjectT", *this);
        Gem::Common::archiveNamed(ar, "by_", by_);
    }

public:
    GNotingProcessor() = default;
    explicit GNotingProcessor(double by)
      : by_(by) {
    }
    [[nodiscard]] double by() const {
        return by_;
    }
    inline static std::vector<double> ran; ///< The numbers of those that ran, in their order

protected:
    bool process_(Gem::Geneva::Genome::GGenome &) override {
        ran.push_back(by_);
        return true;
    }

private:
    [[nodiscard]] GNotingProcessor *clone_() const override {
        return new GNotingProcessor(*this);
    }
    double by_ = 0.;
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GNotingProcessor) // NOLINT

TEST_CASE("A factory survives an archive with its file and its processors", "[geneva][settings]") {
    using factory_type = Individuals::GFunctionIndividualFactory;
    const auto file = scratchPath("archived-factory.json");
    std::ofstream(file) << R"({ "par_dim": { "value": 7 } })";
    factory_type original(file);
    original.registerPreProcessor(GNotingProcessor(1.5));
    original.registerPostProcessor(GNotingProcessor(2.5));

    const auto by = [](auto const *processor) {
        auto const *const noting = dynamic_cast<GNotingProcessor const *>(processor);
        return noting == nullptr ? 0. : noting->by();
    };
    for(const auto mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        CAPTURE(Gem::Common::enumName(mode));
        factory_type restored;
        Gem::Common::archiveFromString(
            "factory",
            restored,
            Gem::Common::archiveToString("factory", original, mode),
            mode
        );
        CHECK(restored.configFile() == file);
        CHECK(by(restored.preProcessor()) == 1.5);
        CHECK(by(restored.postProcessor()) == 2.5);
        const auto product = restored.get();
        CHECK(product->parameterValues<double>().size() == 7);
        GNotingProcessor::ran.clear();
        product->process();
        CHECK(
            GNotingProcessor::ran == std::vector<double>{1.5, 2.5}
        ); // before and after the evaluation
    }
}
