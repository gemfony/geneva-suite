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
 * @brief geneva-optimize: Geneva's generic optimizer, installed into bin/.
 *
 * No optimization problem is compiled in. The problem comes from a module named with
 * @c --individual (or the @c individual_plugin_path key of ./config/GOptimizer.json): the path of a
 * user's module, or the plain name of one shipped with Geneva. The shipped
 * @c GExternalEvaluatorIndividual hands every evaluation to an external program named in
 * ./config/GExternalEvaluatorIndividual.json, so a problem can be optimized without a compiler.
 * Algorithms (@c -a), consumers (@c -c), further modules (@c --module) and every option of the
 * algorithms are those of any Geneva program (@c --help lists them). Server and client are the same
 * program started with different options; both load the same module.
 *
 * Run it, e.g.:
 * @code
 *   geneva-optimize --individual ./libMyProblem.so -a ea
 *   geneva-optimize --individual GExternalEvaluatorIndividual -a ea,nm
 * @endcode
 */

// Standard headers
#include <cstdint>
#include <iostream>
#include <ranges>
#include <string_view>

// Geneva headers
#include "common/GParserBuilder.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"

using namespace Gem::Geneva;

int main(int argc, char **argv) {
    // courtier's launcher parses the configuration file and the command line and loads the module
    // named by --individual in every process, before a population is built or, on a client, an
    // item is deserialized.
    return runOptimization(
        argc,
        argv,
        {.produce = [](GOptimizer &go, const GOptimizationDescription &) -> int {
            // Under --update-configs the program needs no problem: optimize() writes the files of
            // the program and ends it
            if(not go.getContentCreator() and not Gem::Common::GParserBuilder::updateInPlace()) {
                std::cerr << "No optimization problem is available. Name one with --individual "
                             "<path to a module>.so or --individual <name of a shipped module> (or "
                             "the individual_plugin_path key of ./config/GOptimizer.json)."
                          << '\n';
                return 1;
            }

            // The algorithm when -a names none
            go.registerDefaultAlgorithm("ea");

            // The best individual is read through the genome's base class, so the program does not
            // know the problem's type.
            auto best = go.optimize().getBestGlobalIndividual<Genome::GGenome>();
            const auto [raw, transformed] = best->getFitnessTuple();

            std::cout << "Best result found (raw fitness = " << raw << "):" << '\n';
            // A problem with several criteria stores one raw result per criterion; the raw fitness
            // above is the first. (For a Pareto-sorted run the individual is one member of the
            // non-dominated front.)
            if(const std::size_t n_criteria = best->getNStoredResults(); n_criteria > 1) {
                for(std::size_t c = 0; c < n_criteria; ++c) {
                    std::cout << "  raw fitness[" << c << "] = " << best->raw_fitness(c) << '\n';
                }
            }
            // Every channel the genome has parameters in: double ones as x[i], the others under the
            // name of their type
            const auto print = [&best]<typename T>(std::string_view name) {
                if(best->countParameters<T>() == 0) {
                    return;
                }
                for(auto const &[i, x] : std::views::enumerate(best->parameterValues<T>())) {
                    std::cout << "  " << name << "[" << i << "] = " << std::boolalpha << x << '\n';
                }
            };
            print.operator()<double>("x");
            print.operator()<float>("float");
            print.operator()<std::int32_t>("int32");
            print.operator()<bool>("bool");
            return 0;
        }}
    );
}
