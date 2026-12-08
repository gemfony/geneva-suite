/**
 * @file GNeuralNetwork.cpp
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

// Standard header files go here
#include <cmath>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GLogger.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizer.hpp"

// The individual that should be optimized
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Common;
using namespace Gem::Hap;
// clang-format off
//! [goptimizer-user-options#1]
using Gem::Common::GParserBuilder; // the program's options join the launcher's parser

/** The program's own options, in the launcher's command line and help text */
struct ProgramOptions {
    Individuals::TrainingDataType tdt = Individuals::TrainingDataType::NONE;
    std::string training_data_file = "./DataSets/hyper_sphere.dat";
    // two input nodes, one output node, two hidden layers with 4 nodes each
    std::string architecture = "2-4-4-1";
    std::size_t n_data_sets = 2000;
    std::string result_program = "trainedNetwork.hpp";
    std::string visualization_file = "visualization.C";

    /** @brief The options: key, member, help text @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using S = ProgramOptions;
        return std::make_tuple(
            setting("training_data_type", &S::tdt, "Specify training data to be produced"),
            setting("training_data_file", &S::training_data_file,
                    "The name of the file to which training data should be written"),
            setting("architecture", &S::architecture, "The architecture of the network"),
            setting("n_data_sets", &S::n_data_sets, "The number of data sets to be produced"),
            setting("result_program", &S::result_program, "The name of the result program"),
            setting("visualization_file", &S::visualization_file,
                    "The name of the visualization file")
        );
    }
};
//! [goptimizer-user-options#1]
// clang-format on

/******************************************************************************/
/**
 * The main function.
 */
// NOLINTNEXTLINE(readability-function-size) -- single example main: the program's options, the data sets of every process and the optimization belong to one driver
int main(int argc, char **argv) {
    //---------------------------------------------------------------------------
    // The program's own options, in the launcher's command line and help text
    //! [goptimizer-user-options#2]
    ProgramOptions options;
    auto const user_options = [&](GParserBuilder &gpb) {
        Gem::Common::registerCLSettings(gpb, options);
    };
    //! [goptimizer-user-options#2]

    //---------------------------------------------------------------------------
    // Every process, once the command line is read: the data sets, if we have been asked to
    // produce them (then the program ends), and the global options the individuals read --
    // a client evaluates individuals too
    auto const prepare = [&](Gem::Courtier::ProcessRole) -> std::optional<int> {
        if(options.tdt != Individuals::TrainingDataType::NONE) {
            Individuals::GNeuralNetworkIndividual::createNetworkData(
                options.tdt,
                options.training_data_file,
                options.architecture,
                options.n_data_sets
            );
            return 0;
        }

        // --update_configs: the network-individual configuration is data-independent (adaptor /
        // transfer settings), but the factory can only produce the individual -- and thus write
        // its config -- once a data set exists to size the network genome. Generate a tiny
        // throwaway data set in the working directory (outside the materialized/installed config
        // directory; at build time the example's own build directory, so that two builds at the
        // same time do not share it) so the config can be emitted.
        if(Gem::Common::GParserBuilder::updateInPlace()) {
            auto const tmp_data = std::filesystem::path("geneva_nn_config_data.dat");
            Individuals::GNeuralNetworkIndividual::createNetworkData(
                Individuals::TrainingDataType::HYPERSPHERE,
                tmp_data.string(),
                options.architecture,
                20
            );
            options.training_data_file = tmp_data.string();
        }

        // Store the training_data_file in the global options, so the individuals can access it
        neuralNetworkOptions()->set("training_data_file", options.training_data_file);
        return std::nullopt;
    };

    //---------------------------------------------------------------------------
    // The submitter only: the optimization
    auto const optimize = [&](GOptimizer &go) -> int {
        // Create a factory for GNeuralNetworkIndividual objects and perform
        // any necessary initial work.
        auto const gnn_ptr = std::make_shared<Individuals::GNeuralNetworkIndividualFactory>();

        // Add a content creator so GOptimizer can generate its own individuals, if necessary. How the
        // adapting algorithms (EA / SA) change the weights is given with the algorithm,
        // -a "ea(adaption=GNeuralNetworkIndividual.json)" (the file Geneva ships, placed beside the
        // program).
        go.registerContentCreator(gnn_ptr);

        // Perform the actual optimization and retrieve the best individual
        auto const p =
            go.optimize().getBestGlobalIndividual<Individuals::GNeuralNetworkIndividual>();

        //-----------------------------------------------------------------------
        // Write the trained network as a C++ header, and the figure of its output over the
        // input space as a ROOT macro (a network with two input nodes has one)
        p->writeTrainedNetwork(options.result_program);
        if(const std::size_t n_inputs = Individuals::nnTrainingDataStore()->nInputNodes();
           n_inputs == 2) {
            p->outputPlot().writeToFile(options.visualization_file);
        }
        else {
            GEM_LOGGER << "The figure of the network's output needs two input nodes; the network "
                       << "has " << n_inputs << ". No file was written." << '\n'
                       << GEM_WARNING;
        }
        return 0;
    };

    //---------------------------------------------------------------------------
    // Geneva's description on courtier's launcher, with the program's options and functions
    //! [goptimizer-user-options#3]
    return runOptimization(
        argc,
        argv,
        {.user_options = user_options, .prepare = prepare, .optimize = optimize}
    );
    //! [goptimizer-user-options#3]
}

/******************************************************************************/
