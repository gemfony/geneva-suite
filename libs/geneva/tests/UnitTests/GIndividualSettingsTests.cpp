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
 * file, and a value that does not fit is refused (check()), never corrected.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "common/GJsonIO.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"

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
        c.n_runs_per_optimization = 3;
        CHECK(roundTrip("program", c).n_runs_per_optimization == 3);
    }
    {
        Individuals::GNeuralNetworkIndividual::Config c;
        c.min_var = -0.25;
        CHECK(roundTrip("network", c).min_var == -0.25);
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
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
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
