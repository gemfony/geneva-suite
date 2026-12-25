/**
 * @file GenevaStandardTests.cpp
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
 * @file
 * @brief Tests of GNeuralNetworkIndividual's output files: the C++ header of the trained network
 * (writeTrainedNetwork()) and the figure of the network's output (outputPlot()).
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "GNeuralNetworkTestData.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/testing/GStandardTests.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"

using Gem::Geneva::Individuals::GNeuralNetworkIndividual;
namespace Individuals = Gem::Geneva::Individuals;

namespace {

/** @brief A network individual over the test's training data, with the default settings. */
GNeuralNetworkIndividual makeIndividual() {
    Individuals::Testing::provideNeuralNetworkTrainingData();
    return {
        Individuals::GNeuralNetworkIndividual::Config{}.min_var,
        Individuals::GNeuralNetworkIndividual::Config{}.max_var
    };
}

} // namespace

/******************************************************************************/
// The genome of a network keeps its structure in the layout: one container per layer, "layer0" (the
// input layer) to the output layer, children of the root in the order of the layers, each holding
// the weights of its layer one after the other in the genome. The geometry is part of the layout's
// content id, so a client holding the layout of one network is sent the layout of another.
TEST_CASE(
    "The genome of a network holds one container per layer",
    "[individuals][nn][containers]"
) {
    namespace Genome = Gem::Geneva::Genome;
    const auto layout_id = [](const std::vector<std::size_t> &layer_sizes,
                              const std::vector<std::size_t> &weights) {
        const auto genome = Individuals::Detail::networkGenome(layer_sizes, -1., 1.);
        const Genome::GGenomeLayout &layout = *genome.layout();
        REQUIRE(layout.containers.size() == layer_sizes.size() + 1); // the root and the layers
        std::uint32_t start = 0;
        for(std::size_t layer = 0; layer < layer_sizes.size(); ++layer) {
            const std::string name = "layer" + std::to_string(layer);
            CHECK(layout.containers[layer + 1].name == name);
            CHECK(layout.containers[layer + 1].parent == 0);
            const auto groups = layout.groupsInContainer(name);
            REQUIRE(groups.size() == weights[layer]); // one group per weight
            for(const auto &group : groups) {
                REQUIRE(group.channel == Genome::ChannelTag::DOUBLE);
                CHECK(layout.d.groups[group.index].start == start++);
            }
        }
        CHECK(genome.doubles().size() == start);
        return layout.layoutId();
    };

    // Input layer: two weights per node; every further layer: per node, one weight per node of
    // the previous layer and a bias
    const auto small = layout_id({2, 4, 1}, {4, 12, 5});
    const auto large = layout_id({3, 5, 5, 2}, {6, 20, 30, 12});
    CHECK(small != large);
    CHECK(layout_id({2, 4, 1}, {4, 12, 5}) == small);
    CHECK(layout_id({2, 5, 1}, {4, 15, 6}) != small);

    CHECK_THROWS_AS(
        Individuals::Detail::networkGenome(std::vector<std::size_t>{2}, -1., 1.),
        Gem::Common::GException
    );
    CHECK_THROWS_AS(
        Individuals::Detail::networkGenome(std::vector<std::size_t>{2, 0, 1}, -1., 1.),
        Gem::Common::GException
    );
}

/******************************************************************************/
// An individual over the store's network (2-3-1) builds its genome by the geometry of the store,
// one container per layer with the weights of that layer.
TEST_CASE(
    "The genome of the network individual has the layers of its network",
    "[individuals][nn][containers]"
) {
    GNeuralNetworkIndividual ind = makeIndividual();
    CHECK(ind.parameterValues<double>(Gem::Geneva::Genome::ContainerPath{"layer0"}).size() == 4);
    CHECK(ind.parameterValues<double>(Gem::Geneva::Genome::ContainerPath{"layer1"}).size() == 9);
    CHECK(ind.parameterValues<double>(Gem::Geneva::Genome::ContainerPath{"layer2"}).size() == 4);
    CHECK(ind.countParameters<double>() == 17);
}

/******************************************************************************/
// The writer refuses an empty file name and accepts one that can be written: no file name, no file.
TEST_CASE(
    "The writer of GNeuralNetworkIndividual refuses an empty file name",
    "[individuals][nn]"
) {
    GNeuralNetworkIndividual ind = makeIndividual();
    CHECK_THROWS_AS(ind.writeTrainedNetwork(""), Gem::Common::GException);

    // A file name that can be written is accepted.
    const std::filesystem::path dir = Gem::Common::Testing::processScratchPath("geneva-nn-writers");
    std::filesystem::create_directories(dir);
    ind.writeTrainedNetwork((dir / "trainedNetwork.hpp").string());
    CHECK(std::filesystem::exists(dir / "trainedNetwork.hpp"));
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// The figure of the network's output is drawn through dietrich: its data description -- the one
// every backend draws from -- holds one colour-mapped surface on a regular grid over the whole
// range of the training data.
TEST_CASE(
    "The figure of the network's output covers the range of its training data",
    "[individuals][nn]"
) {
    const GNeuralNetworkIndividual ind = makeIndividual();
    const auto series = Individuals::Testing::seriesOf(ind.outputPlot());

    REQUIRE(series.size() == 1);
    CHECK(series[0].kind == "GRAPH_3D");
    CHECK(series[0].draw_style.contains("colour_map"));

    constexpr std::size_t N = GNeuralNetworkIndividual::OUTPUT_PLOT_POINTS_PER_AXIS;
    const auto &rows = series[0].rows;
    REQUIRE(rows.size() == N * N);

    // A grid over the range the training data report (+-0.5 in both inputs for the test's
    // hyper-cube), x and y each on their own range
    std::set<double> xs;
    std::set<double> ys;
    std::set<std::array<double, 2>> points;
    for(const auto &row : rows) {
        REQUIRE(row.size() == 3); // x, y and the output
        xs.insert(row[0]);
        ys.insert(row[1]);
        points.insert({row[0], row[1]});
        CHECK(row[2] >= 0.); // a sigmoid network's output
        CHECK(row[2] <= 1.);
    }
    const auto range = Individuals::nnTrainingDataStore()->getInitRange();
    REQUIRE(range.size() == 2);
    CHECK(xs.size() == N);
    CHECK(ys.size() == N);
    CHECK(points.size() == N * N);
    CHECK(*xs.begin() == Catch::Approx(std::get<0>(range[0])));
    CHECK(*xs.rbegin() == Catch::Approx(std::get<1>(range[0])));
    CHECK(*ys.begin() == Catch::Approx(std::get<0>(range[1])));
    CHECK(*ys.rbegin() == Catch::Approx(std::get<1>(range[1])));
}

/******************************************************************************/
// The figure is written through the backend the caller chooses, ROOT by default.
TEST_CASE(
    "The figure of the network's output is written through any backend",
    "[individuals][nn]"
) {
    const GNeuralNetworkIndividual ind = makeIndividual();
    const std::filesystem::path dir = Gem::Common::Testing::processScratchPath("geneva-nn-figure");
    std::filesystem::create_directories(dir);

    ind.outputPlot().writeToFile(dir / "visualization.C");
    CHECK(Gem::Common::loadTextDataFromFile(dir / "visualization.C").contains("TGraph2D"));

    ind.outputPlot().writeToFile(dir / "visualization.py", Gem::Dietrich::PlotBackend::MATPLOTLIB);
    CHECK(Gem::Common::loadTextDataFromFile(dir / "visualization.py").contains("matplotlib"));

    // A missing directory is created; a file that cannot be written (a file where its directory
    // would be) is refused, not left unwritten in silence
    ind.outputPlot().writeToFile(dir / "no-such-directory" / "visualization.C");
    CHECK(
        Gem::Common::loadTextDataFromFile(dir / "no-such-directory" / "visualization.C")
            .contains("TGraph2D")
    );
    CHECK_THROWS_AS(
        ind.outputPlot().writeToFile(dir / "visualization.C" / "visualization.C"),
        Gem::Common::GException
    );
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// The C++ header writeTrainedNetwork() writes compiles as a user's program would compile it, with
// the compiler of this build, as C++17 and with warnings as errors (no `register`, a storage class
// removed in C++17).
TEST_CASE("The header of the trained network compiles as C++17", "[individuals][nn]") {
    GNeuralNetworkIndividual ind = makeIndividual();
    const std::filesystem::path dir = Gem::Common::Testing::processScratchPath("geneva-nn-header");
    std::filesystem::create_directories(dir);
    const std::filesystem::path header = dir / "trainedNetwork.hpp";
    const std::filesystem::path log = dir / "compile.log";
    ind.writeTrainedNetwork(header.string());

    const std::string command = std::string("\"") + GENEVA_TEST_CXX_COMPILER +
                                "\" -std=c++17 -fsyntax-only -Werror -x c++ \"" + header.string() +
                                "\" > \"" + log.string() + "\" 2>&1";
    // NOLINTNEXTLINE(bugprone-command-processor,concurrency-mt-unsafe): the build's own compiler, called while no other thread of the test runs
    const int status = std::system(command.c_str());
    INFO(Gem::Common::loadTextDataFromFile(log));
    CHECK(status == 0);
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// A program may include the header in more than one of its source files. Guards against functions
// that each of them defines, which the linker refuses.
TEST_CASE("Two source files may include the header of the trained network", "[individuals][nn]") {
    GNeuralNetworkIndividual ind = makeIndividual();
    const std::filesystem::path dir =
        Gem::Common::Testing::scratchDirectory("geneva-nn-header-twice");
    const std::filesystem::path log = dir / "link.log";
    ind.writeTrainedNetwork((dir / "trainedNetwork.hpp").string());
    std::ofstream(dir / "one.cpp") << "#include \"trainedNetwork.hpp\"\n"
                                   << "bool one(std::vector<double> const &in) {\n"
                                   << "    std::vector<double> out;\n"
                                   << "    return Gem::NeuralNetwork::network(in, out);\n"
                                   << "}\n";
    std::ofstream(dir / "main.cpp")
        << "#include \"trainedNetwork.hpp\"\n"
        << "bool one(std::vector<double> const &in);\n"
        << "int main() {\n"
        << "    std::vector<double> out;\n"
        << "    return one({}) || Gem::NeuralNetwork::network({}, out);\n"
        << "}\n";

    const std::string command = std::string("\"") + GENEVA_TEST_CXX_COMPILER + "\" -std=c++17 \"" +
                                (dir / "one.cpp").string() + "\" \"" + (dir / "main.cpp").string() +
                                "\" -o \"" + (dir / "program").string() + "\" > \"" + log.string() +
                                "\" 2>&1";
    // NOLINTNEXTLINE(bugprone-command-processor,concurrency-mt-unsafe): the build's own compiler, called while no other thread of the test runs
    const int status = std::system(command.c_str());
    INFO(Gem::Common::loadTextDataFromFile(log));
    CHECK(status == 0);
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// The header holds the weights of the network, not rounded ones, so that it computes the outputs the
// fitness was found with.
TEST_CASE("The header of the trained network holds its weights exactly", "[individuals][nn]") {
    GNeuralNetworkIndividual ind = makeIndividual();
    ind.randomInit();
    const std::filesystem::path dir =
        Gem::Common::Testing::scratchDirectory("geneva-nn-header-weights");
    const std::filesystem::path header = dir / "trainedNetwork.hpp";
    ind.writeTrainedNetwork(header.string());

    const std::string text = Gem::Common::loadTextDataFromFile(header);
    const std::string start = "const double weights[n_weights] = {";
    const auto from = text.find(start);
    REQUIRE(from != std::string::npos);
    const auto list = std::string_view(text).substr(from + start.size());
    std::vector<double> weights;
    for(const auto entry : std::views::split(list.substr(0, list.find('}')), ',')) {
        weights.push_back(std::stod(std::string(entry.begin(), entry.end())));
    }
    CHECK(weights == ind.parameterValues<double>());
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// What a user gets for a network that cannot be built or trained: the message names what is wrong
// with the architecture, the training data or the transfer function.
TEST_CASE(
    "A network architecture that does not fit is refused with its reason",
    "[individuals][nn]"
) {
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createHyperCubeNetworkData({3}, 10, 1.),
        ContainsSubstring("createHyperCubeNetworkData(): Error!") &&
            ContainsSubstring("Got invalid number of layers: 1")
    );
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createHyperCubeNetworkData({2, 3, 2}, 10, 1.),
        ContainsSubstring("The output layer must have exactly one node for this training data.") &&
            ContainsSubstring("Got 2 instead.")
    );
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createSinNetworkData({3, 3, 1}, 10),
        ContainsSubstring("The input layer must have exactly 2 node(s) for this example.") &&
            ContainsSubstring("Got 3 instead.")
    );
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createHyperCubeNetworkData({2, 0, 1}, 10, 1.),
        ContainsSubstring("Layer 1 has invalid size 0")
    );
}

TEST_CASE(
    "Training data that cannot be read are refused with the way to regenerate them",
    "[individuals][nn]"
) {
    using Catch::Matchers::ContainsSubstring;
    const auto file =
        Gem::Common::Testing::processScratchPath("geneva-nn-no-such-training-data.dat");
    std::filesystem::remove(file);
    Individuals::GNetworkData data(0);
    CHECK_THROWS_WITH(
        data.loadFromDisk(file.string()),
        ContainsSubstring("Failed to read the training-data file") &&
            ContainsSubstring(file.string()) &&
            ContainsSubstring(
                "The file is missing, stale or was written by an incompatible version."
            ) &&
            ContainsSubstring("GNeuralNetwork --training_data_file")
    );
}

TEST_CASE("A transfer function that is none of the functions is refused", "[individuals][nn]") {
    GNeuralNetworkIndividual ind = makeIndividual();
    ind.setTransferFunction(static_cast<Individuals::TransferFunction>(99));
    CHECK_THROWS_WITH(
        ind.outputPlot(),
        Catch::Matchers::ContainsSubstring("Got invalid transfer function")
    );
}
