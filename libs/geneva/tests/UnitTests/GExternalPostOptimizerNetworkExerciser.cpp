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
 * A networked run with GExternalPostOptimizer and a deterministic external program, for the test
 * that a client returns the individual the program changed and the server keeps it (see the
 * CMakeLists). Started by runServerAndClients.sh as a websocket server and its clients:
 *
 *   GExternalPostOptimizerNetworkExerciser [the options of a Geneva program...]
 *
 * The server optimizes three doubles without bounds, started in [-1, 1], with an evolutionary
 * algorithm of one iteration; every individual a client evaluates is post-processed by this program
 * itself as the external program:
 *
 *   GExternalPostOptimizerNetworkExerciser --shift --start_individual <file> --best_individual <file>
 *
 * which adds SHIFT to every parameter of the start individual, where the minimum of the function lies,
 * evaluates it and writes it as its best, which is better than any individual the server sends. At the
 * end the server checks that every best individual it holds carries the change -- every parameter at
 * least SHIFT - 100, which no individual it sent reaches -- and has the fitness of its parameters.
 */

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFile.hpp"
#include "geneva/oa/GExternalPostOptimizer.hpp"

namespace Geneva = Gem::Geneva;
namespace Genome = Gem::Geneva::Genome;

namespace {

/** @brief What the external program adds to every parameter */
constexpr double SHIFT = 1000.;

/** @brief The squared distance of an individual's parameters from SHIFT @param g It @return The value */
double sphereOf(const Genome::GGenome &g) {
    double sum = 0.;
    for(const double x : g.parameterValues<double>()) {
        sum += (x - SHIFT) * (x - SHIFT);
    }
    return sum;
}

/** @brief A sphere around (SHIFT, SHIFT, SHIFT) of three doubles without bounds, started in [-1, 1] */
class GShiftSphere final : public Genome::GGenomeT<GShiftSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "PostOptimizerNetworkSphere";

    /** @brief Declares the three doubles */
    GShiftSphere() {
        Genome::GGenomeBuilder builder;
        builder.add<double>(3, Genome::Unbounded<double>{.init_range = {-1., 1.}});
        this->setGenome(builder.build());
    }

protected:
    /** @brief The sphere value @return It */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {sphereOf(*this)};
    }
};

/**
 * @brief The external program: shifts the start individual and writes it as its best
 * @param start The file of --start_individual @param best The file of --best_individual
 * @return The exit code
 */
int shift(const std::filesystem::path &start, const std::filesystem::path &best) {
    auto const individual = Genome::readIndividualFile(start);
    auto values = individual->parameterValues<double>();
    for(double &x : values) {
        x += SHIFT;
    }
    individual->setParameterValues<double>(values);
    individual->mark_as_due_for_processing();
    individual->process();
    Genome::writeIndividualFile(best, *individual);
    return EXIT_SUCCESS;
}

/**
 * @brief The run, on the server
 * @param go The GOptimizer @param self This program
 * @return The exit code
 */
int optimize(Geneva::GOptimizer &go, const std::filesystem::path &self) {
    Geneva::GExternalPostOptimizerSettings settings;
    settings.program = self;
    settings.options = "--shift";
    settings.config_directory.clear(); // the program reads no configuration
    Geneva::GExternalPostOptimizer post_optimizer(settings);
    post_optimizer.allowPostProcessingFor("ea");
    for(int i = 0; i < 4; ++i) {
        auto seed = std::make_unique<GShiftSphere>();
        seed->randomInit(Geneva::ActivityMode::ALL);
        seed->registerPostProcessor(
            std::make_unique<Geneva::GExternalPostOptimizer>(post_optimizer)
        );
        go.push_back(std::move(seed));
    }
    go.optimize();

    const auto bests = go.getBestGlobalIndividuals<GShiftSphere>();
    bool changed = not bests.empty();
    for(const auto &best : bests) {
        for(const double x : best->parameterValues<double>()) {
            changed = changed and x >= SHIFT - 100.;
        }
        changed = changed and best->rawFitness(0) == sphereOf(*best);
    }
    std::cout
        << (changed ? "every best individual the server holds carries the change of the external "
                      "program\n"
                    : "FAIL: a best individual the server holds lacks the change of the external "
                      "program\n");
    return changed ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace

// NOLINTNEXTLINE(misc-const-correctness): the signature of main() is the language's
int main(int argc, char **argv) {
    const std::vector<std::string> args(argv, argv + argc);
    if(args.size() == 6 and args[1] == "--shift") {
        return shift(args[3], args[5]);
    }
    const std::filesystem::path self = std::filesystem::absolute(args[0]);
    return Geneva::runOptimization(argc, argv, {.optimize = [&self](Geneva::GOptimizer &go) {
                                       return optimize(go, self);
                                   }});
}
