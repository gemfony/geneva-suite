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
#include "geneva/GOptimizer.hpp"

// The individual that should be optimized
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Courtier;
using namespace Gem::Common;
using namespace Gem::Hap;
//! [goptimizer-user-options#1]
using Gem::Common::GParserBuilder; // the program's options join the launcher's parser
//! [goptimizer-user-options#1]

/******************************************************************************/
/**
 * The main function.
 */
// NOLINTNEXTLINE(readability-function-size) -- single example main: the program's options, the data sets of every process and the optimization belong to one driver
int main(int argc, char **argv) {
    //---------------------------------------------------------------------------
    // The program's own options, in the launcher's command line and help text
    // clang-format off
    //! [goptimizer-user-options#2]
    Individuals::trainingDataType tdt = Individuals::trainingDataType::TDTNONE;
    std::string training_data_file = "./DataSets/hyper_sphere.dat";
    // two input nodes, one output node, two hidden layers with 4 nodes each
    std::string architecture = "2-4-4-1";
    std::size_t n_data_sets = 2000;
    std::string result_program = "trainedNetwork.hpp";
    std::string visualization_file = "visualization.C";

    auto const user_options = [&](GParserBuilder &gpb) {
        gpb.registerCLParameter<Individuals::trainingDataType>(
            "training_data_type", tdt, Individuals::trainingDataType::TDTNONE,
            "Specify training data to be produced"
        );
        gpb.registerCLParameter<std::string>(
            "training_data_file", training_data_file, training_data_file,
            "The name of the file to which training data should be written"
        );
        gpb.registerCLParameter<std::string>(
            "architecture", architecture, architecture,
            "The architecture of the network"
        );
        gpb.registerCLParameter<std::size_t>(
            "n_data_sets", n_data_sets, n_data_sets, "The number of data sets to be produced"
        );
        gpb.registerCLParameter<std::string>(
            "result_program", result_program, result_program,
            "The name of the result program"
        );
        gpb.registerCLParameter<std::string>(
            "visualization_file", visualization_file, visualization_file,
            "The name of the visualization file"
        );
    };
    //! [goptimizer-user-options#2]
    // clang-format on

    //---------------------------------------------------------------------------
    // Every process, once the command line is read: the data sets, if we have been asked to
    // produce them (then the program ends), and the global options the individuals read --
    // a client evaluates individuals too
    auto const prepare = [&](Gem::Courtier::processRole) -> std::optional<int> {
        if(tdt != Individuals::trainingDataType::TDTNONE) {
            Individuals::GNeuralNetworkIndividual::createNetworkData(
                tdt,
                training_data_file,
                architecture,
                n_data_sets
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
                Individuals::trainingDataType::HYPERSPHERE,
                tmp_data.string(),
                architecture,
                20
            );
            training_data_file = tmp_data.string();
        }

        // Store the training_data_file in the global options, so the individuals can access it
        neuralNetworkOptions()->set("training_data_file", training_data_file);
        return std::nullopt;
    };

    //---------------------------------------------------------------------------
    // The submitter only: the optimization
    auto const produce = [&](GOptimizer &go, const GOptimizationDescription &) -> int {
        // Create a factory for GNeuralNetworkIndividual objects and perform
        // any necessary initial work.
        auto const gnn_ptr = std::make_shared<Individuals::GNeuralNetworkIndividualFactory>(
            Individuals::GNEURALNETWORKINDIVIDUALCONFIGFILE
        );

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
        // input space as a ROOT macro (for a network with two input nodes)
        p->writeTrainedNetwork(result_program);
        p->writeVisualizationFile(visualization_file);
        return 0;
    };

    //---------------------------------------------------------------------------
    // Geneva's description on courtier's launcher, with the program's options and functions
    //! [goptimizer-user-options#3]
    return runOptimization(
        argc,
        argv,
        {.userOptions = user_options, .prepare = prepare, .produce = produce}
    );
    //! [goptimizer-user-options#3]
}

/******************************************************************************/
