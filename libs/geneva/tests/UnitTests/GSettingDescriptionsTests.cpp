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
 * Tests of the descriptions of the library's settings as a configuration file shows them: a ';' is
 * punctuation and a newline breaks a line, so no comment line ends in a ';'.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include <boost/json.hpp>

#include "common/GFactoryT.hpp"
#include "common/GJsonIO.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/batch/GBatchConsumerConfig.hpp"
#include "courtier/batch/GCUDABackendConfig.hpp"
#include "courtier/batch/GProgramBackendT.hpp"
#include "courtier/consumers/GMPIConsumerConfig.hpp"
#include "courtier/consumers/GMqttConsumerConfig.hpp"
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "courtier/mpi/GMPICascadeConfig.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"
#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

namespace Individuals = Gem::Geneva::Individuals;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

using Gem::Common::Testing::scratchPath;

/** Adds every comment line below @p node that ends in a ';' to @p found, as "file: key: line" */
void collectLines(
    const boost::json::value &node,
    const std::string &where,
    std::vector<std::string> &found
) {
    if(not node.is_object()) {
        return;
    }
    for(const auto &[key, value] : node.as_object()) {
        if(key == "comment" and value.is_array()) {
            for(const auto &line : value.as_array()) {
                const std::string text(line.as_string());
                if(not text.empty() and text.back() == ';') {
                    found.push_back(std::format("{}: {}", where, text));
                }
            }
        }
        else {
            collectLines(value, where + ": " + std::string(key), found);
        }
    }
}

/** Writes the options registered on @p gpb to a file and checks its comment lines */
void checkWritten(
    const Gem::Common::GParserBuilder &gpb,
    const std::string &tag,
    std::vector<std::string> &found
) {
    const auto path = scratchPath(tag + ".json");
    gpb.writeConfigFile(path, "", true);
    collectLines(Gem::Common::parseJsonFile(path), tag, found);
}

/** The options a settings struct registers */
template <typename settings_type>
void checkSettings(const std::string &tag, std::vector<std::string> &found) {
    Gem::Common::GParserBuilder gpb;
    settings_type settings;
    Gem::Common::registerFileSettings(gpb, settings);
    checkWritten(gpb, tag, found);
}

/**
 * The options of an individual's file, as its factory registers them: the individual's own and
 * those of its Config. The factory is not asked to write the file itself, since that builds the
 * genome, which for some individuals reads data or starts a program.
 */
template <typename individual_type>
void checkIndividual(const std::string &tag, std::vector<std::string> &found) {
    Gem::Common::GParserBuilder gpb;
    individual_type individual;
    individual.addConfigurationOptions(gpb);
    if constexpr(requires { typename individual_type::Config; }) {
        typename individual_type::Config config;
        Gem::Common::registerFileSettings(gpb, config);
        checkWritten(gpb, tag, found);
    }
    else {
        checkWritten(gpb, tag, found);
    }
}

} // namespace

TEST_CASE("A new file of an algorithm says which stall limit suits it", "[geneva][settings]") {
    // Guards against advice that stands in the documentation only, or that is the same for all
    const auto advice =
        []<typename factory_type>(std::type_identity<factory_type>, std::string const &tag) {
            const auto path = scratchPath("stall-" + tag + ".json");
            std::filesystem::remove(path);
            factory_type(path).writeConfigFile("");
            const auto file = Gem::Common::parseJsonFile(path);
            std::string text;
            for(const auto &line : file.at("max_stall_iterations").at("comment").as_array()) {
                text += std::string(line.as_string()) + " ";
            }
            return text;
        };
    using Catch::Matchers::ContainsSubstring;
    const std::string ea = advice(
        std::type_identity<OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>>{},
        "ea"
    );
    const std::string nm =
        advice(std::type_identity<OA::GOptimizationAlgorithmFactoryT<OA::GNelderMead>>{}, "nm");
    for(const auto &text : {ea, nm}) {
        CHECK_THAT(text, ContainsSubstring("a small limit saves computing time"));
    }
    CHECK_THAT(ea, ContainsSubstring("From a random start 50 is enough"));
    CHECK_THAT(nm, ContainsSubstring("n+1 vertices"));
    CHECK_THAT(nm, not ContainsSubstring("random start"));
}

// ---------------------------------------------------------------------------
// Every description the library registers -- the algorithms' (all of the registry), the
// optimizer's, the shipped individuals' and the consumers' -- reaches the configuration file
// without a comment line that ends in a ';': a line break is a newline, a ';' only punctuation.
// Guards against a ';' written as a line break, which leaves a dangling ';' at the end of a line.

TEST_CASE("No comment line of a library setting ends in a semicolon", "[geneva][settings]") {
    std::vector<std::string> found;

    // Every registered algorithm, through its own factory
    const auto providers = Gem::Geneva::oaFactoryStore()->values();
    REQUIRE(not providers.empty());
    for(const auto &provider : providers) {
        auto factory =
            std::dynamic_pointer_cast<Gem::Common::GFactoryT<OA::GOptimizationAlgorithmBase>>(
                provider
            );
        REQUIRE(factory != nullptr);
        auto const copy = factory->clone();
        const auto path = scratchPath(provider->mnemonic() + ".json");
        copy->setConfigFile(path);
        copy->writeConfigFile("");
        collectLines(Gem::Common::parseJsonFile(path), provider->mnemonic(), found);
    }

    // The optimizer's own file
    {
        Gem::Common::GParserBuilder gpb;
        Gem::Geneva::GOptimizationDescription description;
        description.addConfiguration(gpb);
        checkWritten(gpb, "GOptimizer", found);
    }

    // The shipped individuals
    checkIndividual<Individuals::GFunctionIndividual>("GFunctionIndividual", found);
    checkIndividual<Individuals::GLineFitIndividual>("GLineFitIndividual", found);
    // Its Config only: constructing the individual reads its training data, and the options it
    // registers itself are those of every genome, written above
    checkSettings<Individuals::GNeuralNetworkIndividual::Config>("GNeuralNetworkIndividual", found);
    checkIndividual<Individuals::GDelayIndividual>("GDelayIndividual", found);
    checkIndividual<Individuals::GExternalEvaluatorIndividual>(
        "GExternalEvaluatorIndividual",
        found
    );
    checkIndividual<Individuals::GMetaOptimizerProgramIndividual>(
        "GMetaOptimizerProgramIndividual",
        found
    );
    checkIndividual<Individuals::GParetoBenchmarkIndividual>("GParetoBenchmarkIndividual", found);
    checkIndividual<Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>>(
        "GMetaOptimizerIndividualT",
        found
    );

    // The consumers
    checkSettings<Gem::Courtier::GStdThreadConsumerConfig>("GStdThreadConsumerConfig", found);
    checkSettings<Gem::Courtier::Consumers::MPIConsumerConfig>("MPIConsumerConfig", found);
    checkSettings<Gem::Courtier::GWebsocketConsumerConfig>("GWebsocketConsumerConfig", found);
    checkSettings<Gem::Courtier::GMqttConsumerConfig>("GMqttConsumerConfig", found);
    checkSettings<Gem::Courtier::GNetworkedConsumerConfig>("GNetworkedConsumerConfig", found);
    checkSettings<Gem::Courtier::GMPICascadeConfig>("GMPICascadeConfig", found);
    checkSettings<Gem::Courtier::Batch::GBatchConsumerConfig>("GBatchConsumerConfig", found);
    checkSettings<Gem::Courtier::Batch::GCUDABackendConfig>("GCUDABackendConfig", found);
    checkSettings<Gem::Courtier::Batch::GProgramBackendConfig>("GProgramBackendConfig", found);

    for(const auto &line : found) {
        UNSCOPED_INFO(line);
    }
    CHECK(found.empty());

    std::filesystem::remove_all(
        Gem::Common::Testing::processScratchPath("gem_setting_descriptions_tests")
    );
}
