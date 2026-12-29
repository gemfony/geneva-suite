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
 * The options --start_individual and --best_individual of a Geneva program, one scenario per run,
 * chosen by the first argument; each ctest entry checks the exit status and the output (see the
 * CMakeLists). Usage:
 *
 *   GStartIndividualExerciser <scenario>
 *
 * Scenarios, each a run of one iteration on a sphere of three doubles, of an evolutionary algorithm
 * unless another is named:
 *   stored-fitness -- the start individual carries a fitness that is not its own (0): the run
 *                     evaluates it anew, so the best it writes has the fitness of its parameters.
 *   stale-best     -- a file of the name of --best_individual exists, and the run ends at a stop
 *                     request before it has a result: the file is gone afterwards.
 *   foreign-start  -- the start individual is of another class than the individuals of the
 *                     program: the run is refused, naming both classes.
 *   same-file      -- both options name one file, spelled in two ways: the run starts from it and
 *                     replaces it with its best.
 *   same-file-stop -- as same-file, but the run ends at a stop request before it has a result: the
 *                     start individual is still there.
 *   all-fail       -- every evaluation fails: optimize() returns, earlyEnds() says why, and there is
 *                     no best file.
 *   unwritable     -- the best file lies in a directory that takes no file: refused before the first
 *                     evaluation.
 *   unused-seed    -- conjugate gradient descent, which searches from one point, gets the start individual
 *                     beside a seed of the program: a warning says that one of them is not used.
 */

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GStopRequest.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFile.hpp"

#include "GSphereTestIndividual.hpp"

namespace Geneva = Gem::Geneva;
namespace Genome = Gem::Geneva::Genome;
using GSphere3 = Gem::Geneva::Tests::GFlatSphereT<3>;

namespace {

/** @brief The file the run starts from */
constexpr char START_FILE[] = "start.json";
/** @brief The file the run writes its best to */
constexpr char BEST_FILE[] = "best.json";

/** @brief Whether both options name one file */
bool sameFile(const std::string &scenario) {
    return scenario.starts_with("same-file");
}

/** The sphere of the runs, whose evaluation fails when it is told to; counts its evaluations */
class GSphereThatMayFail : public Genome::GGenomeT<GSphereThatMayFail> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "StartIndividualSphereThatMayFail";
    inline static std::atomic<int> evaluations{0}; ///< The evaluations so far
    inline static std::atomic<bool> fails{false};  ///< Whether an evaluation fails

    GSphereThatMayFail() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        ++evaluations;
        if(fails) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "no value for this point" << '\n'
            );
        }
        return {Gem::Geneva::Tests::squareSum(this->parameterValues<double>())};
    }
};

/**
 * @brief The run of a scenario in which every evaluation may fail
 * @param go The GOptimizer
 * @param scenario The scenario: all-fail or unwritable
 * @return The exit code
 */
int optimizeMayFail(Geneva::GOptimizer &go, const std::string &scenario) {
    go.push_back(std::make_unique<GSphereThatMayFail>());
    if(scenario == "all-fail") {
        GSphereThatMayFail::fails = true;
        go.optimize();
        const bool left = std::filesystem::exists(BEST_FILE);
        if(left or go.earlyEnds().size() != 1) {
            std::cout << "FAIL: " << go.earlyEnds().size() << " early end(s), best file: " << left
                      << '\n';
            return EXIT_FAILURE;
        }
        std::cout << "the run without a result returned and says why\n";
        return EXIT_SUCCESS;
    }
    try {
        go.optimize();
    }
    catch(const Gem::Common::GException &e) {
        std::cout << e.what() << '\n'
                  << "refused after " << GSphereThatMayFail::evaluations << " evaluations\n";
        return EXIT_SUCCESS;
    }
    std::cout << "FAIL: the run was not refused\n";
    return EXIT_FAILURE;
}

/**
 * @brief Writes the start individual of the scenario
 * @param scenario The scenario
 */
void writeStart(const std::string &scenario) {
    if(scenario == "foreign-start") {
        Gem::Geneva::Tests::GFlatSphereT<2> two;
        two.process();
        Genome::writeIndividualFile(START_FILE, two);
        return;
    }
    // At (1, 1, 1), whose sphere value is 3, with a fitness of 0 that is not its own: no
    // individual of the run beats it, so it would be the best if its fitness were taken
    GSphere3 start;
    start.setParameterValues<double>(std::vector<double>{1., 1., 1.});
    start.process([](const Genome::GGenome &) { return std::vector<double>{0.}; });
    Genome::writeIndividualFile(START_FILE, start);
}

/**
 * @brief The run of the scenario, on the process that submits the work
 * @param go The GOptimizer
 * @param scenario The scenario
 * @return The exit code
 */
int optimize(Geneva::GOptimizer &go, const std::string &scenario) {
    if(scenario == "all-fail" or scenario == "unwritable") {
        return optimizeMayFail(go, scenario);
    }
    // A seed of the program's class: the start individual must be of its class and layout
    go.push_back(std::make_unique<GSphere3>());
    if(scenario == "stale-best" or scenario == "same-file-stop") {
        Gem::Common::requestStop(); // the run ends before it has a result
    }
    go.optimize();

    if(scenario == "same-file-stop") {
        const auto start = Genome::readIndividualFile(START_FILE);
        const bool kept = start->parameterValues<double>() == std::vector<double>{1., 1., 1.};
        std::cout
            << (kept ? "the start individual is still there\n"
                     : "FAIL: the file holds another individual\n");
        return kept ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if(scenario == "stale-best") {
        const bool left = std::filesystem::exists(BEST_FILE);
        std::cout
            << (left ? "FAIL: the run without a result left a best individual\n"
                     : "the run without a result left no best individual\n");
        return left ? EXIT_FAILURE : EXIT_SUCCESS;
    }
    const auto best = Genome::readIndividualFile(sameFile(scenario) ? START_FILE : BEST_FILE);
    const double sphere = Gem::Geneva::Tests::squareSum(best->parameterValues<double>());
    if(best->rawFitness(0) != sphere) {
        std::cout << "FAIL: the best individual has the fitness " << best->rawFitness(0)
                  << ", its parameters have " << sphere << '\n';
        return EXIT_FAILURE;
    }
    std::cout << "the best individual has the fitness of its parameters, " << sphere << '\n';
    return EXIT_SUCCESS;
}

} // namespace

// NOLINTNEXTLINE(misc-const-correctness): the signature of main() is the language's
int main(int argc, char **argv) {
    if(argc != 2) {
        std::cerr << "Usage: GStartIndividualExerciser <scenario>\n";
        return 2;
    }
    const std::string scenario = argv[1];
    writeStart(scenario);
    if(scenario == "stale-best") {
        std::ofstream(BEST_FILE) << "an earlier run's file\n";
    }
    std::ofstream("ea-one-iteration.json")
        << R"({ "max_iterations": { "value": 1 }, "population": { "size": { "value": 4 } } })"
        << '\n';
    std::ofstream("cgd-one-iteration.json") << R"({ "max_iterations": { "value": 1 } })" << '\n';

    // The program's options: the run of one iteration from the start individual
    std::string best_file = BEST_FILE;
    if(sameFile(scenario)) {
        best_file = (std::filesystem::current_path() / START_FILE).string();
    }
    if(scenario == "unwritable") {
        best_file = "/proc/geneva-best.json"; // nobody can create a file there, not even root
    }
    std::vector<std::string> options{
        argv[0],
        "-a",
        scenario == "unused-seed" ? "cgd(settings=cgd-one-iteration.json)"
                                  : "ea(settings=ea-one-iteration.json)",
        "--best_individual",
        best_file
    };
    if(scenario != "all-fail" and scenario != "unwritable") {
        options.insert(options.end(), {"--start_individual", START_FILE});
    }
    std::vector<char *> args;
    args.reserve(options.size());
    for(auto &option : options) {
        args.push_back(option.data());
    }
    return Geneva::runOptimization(
        static_cast<int>(args.size()),
        args.data(),
        {.optimize = [&scenario](Geneva::GOptimizer &go) { return optimize(go, scenario); }}
    );
}
