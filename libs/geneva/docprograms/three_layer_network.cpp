/**
 * @file three_layer_network.cpp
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
 * A documentation program for the manual's section on containers: a feed-forward network with an input
 * layer of two nodes, a hidden layer of four and an output layer of one, trained on the four points of
 * XOR by a short evolutionary algorithm. The genome puts each layer's weights and biases into a container
 * of its own, and evaluate() reads each layer by its container's path -- no offsets into a flat list.
 * Its test checks that the run completes with a finite fitness, not that it converges.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

using namespace Gem::Geneva;

namespace {

constexpr std::size_t N_IN = 2;     ///< the nodes of the input layer
constexpr std::size_t N_HIDDEN = 4; ///< the nodes of the hidden layer

/** The four points of XOR: two inputs and the output wanted */
constexpr std::array<std::array<double, 3>, 4> XOR{
    {{0., 0., 0.}, {0., 1., 1.}, {1., 0., 1.}, {1., 1., 0.}}
};

/******************************************************************************/
/**
 * The network as an optimization problem: its weights and biases are the parameters, the mean squared
 * error over the four points of XOR is the fitness.
 */
class GThreeLayerNetwork : public Genome::GGenomeT<GThreeLayerNetwork> {
public:
    using genome_only = void; // the genome is all the state there is
    static constexpr std::string_view class_name = "GThreeLayerNetwork";

    //! [layout-containers-build]
    GThreeLayerNetwork() {
        Genome::GGenomeBuilder b;
        const Genome::Bounds<double> range{.lower = -3., .upper = 3.};

        auto hidden = b.addContainer("hidden"); // input -> hidden
        hidden.add<double>(N_HIDDEN * N_IN, range).label("weights");
        hidden.add<double>(N_HIDDEN, range).label("biases");

        auto output = b.addContainer("output"); // hidden -> output
        output.add<double>(N_HIDDEN, range).label("weights");
        output.add<double>(range).label("biases");

        this->setGenome(b.build());
    }
    //! [layout-containers-build]

protected:
    //! [layout-containers-evaluate]
    [[nodiscard]] std::vector<double> evaluate() const override {
        // Each layer's parameters in the order they were added: the weights, then the biases
        auto const hidden = this->parameterValues<double>(Genome::ContainerPath{"hidden"});
        auto const output = this->parameterValues<double>(Genome::ContainerPath{"output"});

        double error = 0.;
        for(auto const &[x0, x1, wanted] : XOR) {
            double out = output[N_HIDDEN]; // the bias of the output node
            for(std::size_t h = 0; h < N_HIDDEN; ++h) {
                const double sum =
                    hidden[h * N_IN] * x0 + hidden[h * N_IN + 1] * x1 + hidden[N_HIDDEN * N_IN + h];
                out += output[h] * std::tanh(sum);
            }
            error += (out - wanted) * (out - wanted);
        }
        return {error / static_cast<double>(XOR.size())};
    }
    //! [layout-containers-evaluate]
};

} // anonymous namespace

/******************************************************************************/
int main() {
    GGenevaInitializer const gi;

    // The containers hold what the builder put into them: weights and biases of each layer
    GThreeLayerNetwork const probe;
    if(probe.parameterValues<double>(Genome::ContainerPath{"hidden"}).size() !=
           N_HIDDEN * (N_IN + 1) or
       probe.parameterValues<double>(Genome::ContainerPath{"output"}).size() != N_HIDDEN + 1) {
        std::cout << "three_layer_network: a layer does not hold the parameters it was given\n";
        return 1;
    }

    constexpr std::size_t N_PARENTS = 2;
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 12;
    ea->settings().n_parents = N_PARENTS;
    ea->settings().max_iterations = 20;
    for(std::size_t p = 0; p < N_PARENTS; ++p) {
        auto network = std::make_unique<GThreeLayerNetwork>();
        network->randomInit(ActivityMode::ALL);
        ea->push_back(std::move(network));
    }
    ea->setAdaptionRules(
        std::make_shared<const OA::GAdaptionRules>("three_layer_network_adaption.json")
    );

    // One consumer per process (Invariant 5); one thread is plenty for a few hundred evaluations
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1},
        consumerModules()
    );
    ea->optimize();

    const double best = ea->bestGlobalFitness().raw;
    std::cout << "three_layer_network: mean squared error of the best network " << best << '\n';
    return std::isfinite(best) and best >= 0. ? 0 : 1;
}
