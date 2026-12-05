/**
 * @file GenevaDelayProbe.cpp
 */

/**
 * An out-of-tree program against an installed Geneva (see CMakeLists.txt beside it): the overhead
 * measurement of a consumer with GDelayIndividual, which libgemfony-geneva carries. The individual
 * waits 10 ms per evaluation; the evolutionary algorithm is built in code, with a Gauss adaptor on
 * every group of double parameters, and runs for two iterations. The consumer is chosen on the
 * command line (-c).
 */

#include <chrono>
#include <iostream>
#include <memory>

#include "geneva/GOptimizer.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

using namespace Gem::Geneva;

int main(int argc, char **argv) {
    auto const optimize = [](GOptimizer &go) {
        Individuals::GDelayIndividual::Config cfg;
        cfg.n_variables = 10;
        auto const gdi =
            Individuals::GDelayIndividual::create(cfg, std::chrono::duration<double>(0.01));

        auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        auto adaption_config = OA::makeAdaptionConfig(*gdi);
        for(std::size_t g = 0; g < adaption_config.doubleGroups().size(); ++g) {
            adaption_config.groupDouble(g).gauss(
                {.sigma = 0.025, .sigma_sigma = 0.1, .min_sigma = 0.001, .max_sigma = 1.}
            );
        }
        ea->setAdaptionConfig(adaption_config);
        ea->settings().max_iterations = 2;
        ea->settings().population_size = 8;
        ea->settings().n_parents = 2;
        go.addAlgorithm(ea);

        go.push_back(gdi);
        go.optimize();
        std::cout << "GenevaDelayProbe: " << go.getIteration() << " iterations\n";
        return 0;
    };
    return runOptimization(argc, argv, {.optimize = optimize});
}
