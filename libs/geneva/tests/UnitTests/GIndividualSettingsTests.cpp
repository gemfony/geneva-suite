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
#include <string>

#include "common/GJsonIO.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GStandardTests.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"

namespace Individuals = Gem::Geneva::Individuals;
using Catch::Matchers::ContainsSubstring;

namespace {

/** A fresh path below the temporary directory */
std::filesystem::path scratch(const std::string &tag) {
    auto base = Gem::Common::Testing::processScratchPath("gem_individual_settings_tests");
    std::filesystem::create_directories(base);
    auto path = base / (tag + ".json");
    std::filesystem::remove(path);
    return path;
}

/** Writes @p config to a file and reads it back into a default-constructed Config */
template <typename config_type>
config_type roundTrip(const std::string &tag, const config_type &config) {
    const auto path = scratch(tag);
    Gem::Common::writeSettings(path, config);
    return Gem::Common::readSettings<config_type>(path);
}

} // namespace

TEST_CASE("The library individuals' Configs round-trip through their files", "[geneva][settings]") {
    {
        Individuals::GFunctionIndividual::Config c;
        c.par_dim = 7;
        c.sigma1 = 0.125;
        CHECK(roundTrip("function", c).par_dim == 7);
        CHECK(roundTrip("function", c).sigma1 == 0.125);
    }
    {
        Individuals::GDelayIndividual::Config c;
        c.may_crash = true;
        c.throw_likelihood = 0.5;
        c.delays = "(0,1)";
        const auto r = roundTrip("delay", c);
        CHECK(r.may_crash);
        CHECK(r.throw_likelihood == 0.5);
        CHECK(r.delays == "(0,1)");
    }
    {
        Individuals::GExternalEvaluatorIndividual::Config c;
        c.evaluation_time_limit = std::chrono::seconds(90);
        c.program_name = "./other.py";
        const auto r = roundTrip("external", c);
        CHECK(r.evaluation_time_limit == std::chrono::seconds(90));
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
        c.sigma = 0.25;
        CHECK(roundTrip("network", c).sigma == 0.25);
    }
}

TEST_CASE(
    "GDelayIndividual refuses a throw likelihood below zero or above one",
    "[geneva][settings]"
) {
    const auto path = scratch("delay-likelihood");
    std::ofstream(path) << R"({ "throw_behaviour": { "may_throw": { "value": true },
                                "throw_likelihood": { "value": 1.5 } } })";
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<Individuals::GDelayIndividual::Config>(path),
        ContainsSubstring("throw_likelihood") && ContainsSubstring("1.5")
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
    const auto first = scratch("rekey-first");
    const auto second = scratch("rekey-second");
    const auto third = scratch("rekey-third");
    std::ofstream(first) << R"({ "par_dim": { "value": 7 } })";
    std::ofstream(second) << R"({ "min_var": { "value": -5.0 } })";
    const std::size_t def_dim = Individuals::GFunctionIndividual::Config{}.par_dim;
    REQUIRE(def_dim != 7);

    Individuals::GFunctionIndividualFactory factory(first);
    CHECK(
        factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>().size() == 7
    );

    factory.setConfigFile(second.string());
    CHECK(
        factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>().size() ==
        def_dim
    );

    factory.setConfigFile(third.string());
    CHECK(
        factory.get_as<Individuals::GFunctionIndividual>()->parameterValues<double>().size() ==
        def_dim
    );
    const auto doc = Gem::Common::parseJsonFile(third);
    CHECK(doc.at("par_dim").at("default").to_number<std::size_t>() == def_dim);
}
