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
 * The quick start with one typical mistake of a user, chosen by the first argument, for the tests of
 * the first error message the user sees: each ctest entry checks that the message names the cause
 * and the fix (see the CMakeLists). Usage:
 *
 *   GUserMistakeExerciser <mistake> [the options of a Geneva program...]
 *
 * The mistakes are those of a problem class and of main(); the mistakes of the command line and of
 * the configuration files are made with the options of the program, with the mistake "none".
 */

#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig
#include "geneva/oa/GAdaptionConfig.hpp"

namespace Geneva = Gem::Geneva;
namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Tests::UserMistakes {

/** The mistake of this run; set once in main(), before anything is built */
std::string g_mistake; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/******************************************************************************/
/** A bowl like the quick start's, f(x, y) = (x - 1)^2 + (y + 2)^2 in [-5, 5)^2, with the mistake */
class GMistakenProblem final : public Genome::GGenomeT<GMistakenProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GMistakenProblem";

    /** @brief Declares two doubles in [-5, 5), both starting at 4 -- or makes the mistake */
    GMistakenProblem() {
        Genome::GGenomeBuilder builder;
        if(g_mistake == "inverted_bounds") {
            builder.add<double>(2, Genome::Bounds{5., -5.});
        }
        else if(g_mistake == "wrong_parameter_count") {
            builder.add<double>(Genome::Bounds{-5., 5.})
                .init(2.); // meant: add<double>(2, ...); declares one
        }
        else if(g_mistake == "start_outside_bounds") {
            builder.add<double>(2, Genome::Bounds{-5., 5.}).init(40.);
        }
        else {
            builder.add<double>(2, Genome::Bounds{-5., 5.}).init(4.);
        }
        this->setGenome(builder.build());
    }

protected:
    /** @brief The bowl -- or the mistake @return One result */
    [[nodiscard]] std::vector<double> evaluate() const override {
        if(g_mistake == "wrong_parameter_type") {
            static_cast<void>(this->parameterValues<float>());
        }
        if(g_mistake == "evaluation_throws") {
            throw std::runtime_error("my simulation failed");
        }
        auto const [x, y] = this->parameterValues<double, 2>();
        if(g_mistake == "no_result") {
            return {};
        }
        if(g_mistake == "two_results") {
            return {x, y};
        }
        return {(x - 1.) * (x - 1.) + (y + 2.) * (y + 2.)};
    }
};

} // namespace Gem::Tests::UserMistakes

using Gem::Tests::UserMistakes::g_mistake;
using Gem::Tests::UserMistakes::GMistakenProblem;

/******************************************************************************/
/**
 * The search with the mistake of main()
 * @param go The optimizer
 * @return The exit code
 */
int solve(Geneva::GOptimizer &go) {
    auto problem = std::make_unique<GMistakenProblem>();
    if(g_mistake == "wrong_group") {
        auto config = OA::makeAdaptionConfig(*problem);
        config.groupDouble(1).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
    }
    if(g_mistake != "no_individual") {
        go.push_back(std::move(problem));
    }
    auto const best = go.optimize().getBestGlobalIndividual<GMistakenProblem>();
    std::cout << "best: f = " << best->rawFitness(0) << '\n';
    return 0;
}

int main(int argc, char **argv) {
    if(argc < 2) {
        std::cerr << "Usage: GUserMistakeExerciser <mistake> [options]\n";
        return 2;
    }
    g_mistake = argv[1];
    // The program sees its options without the mistake
    argv[1] = argv[0];
    return Geneva::runOptimization(argc - 1, argv + 1, {.optimize = [](Geneva::GOptimizer &go) {
                                       return solve(go);
                                   }});
}
