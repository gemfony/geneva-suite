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
 * @brief What GOptimizer refuses when a program hands it something it cannot use -- an empty
 * algorithm, monitor or content creator, a second optimization problem -- with a message that names
 * the mistake, at the call that makes it rather than somewhere in the run.
 */

#include <memory>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "geneva/GOptimizer.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

using Catch::Matchers::ContainsSubstring;
using Gem::Geneva::GOptimizer;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

/******************************************************************************/
TEST_CASE(
    "GOptimizer refuses an empty algorithm monitor or content creator",
    "[goptimizer][refusal]"
) {
    GOptimizer go;
    CHECK_THROWS_WITH(
        go.registerDefaultAlgorithm(std::shared_ptr<OA::GOptimizationAlgorithmBase>{}),
        ContainsSubstring("Got empty algorithm.")
    );
    CHECK_THROWS_WITH(
        go.addAlgorithm(std::shared_ptr<OA::GOptimizationAlgorithmBase>{}),
        ContainsSubstring("Tried to register an empty pointer")
    );
    CHECK(go.nAlgorithms() == 0);
    CHECK_THROWS_WITH(
        go.registerMonitor(std::shared_ptr<OA::GMonitorBase>{}),
        ContainsSubstring("Tried to register empty pluggable optimization monitor")
    );
    CHECK_FALSE(go.hasMonitors());
    CHECK_THROWS_WITH(
        go.registerContentCreator({}),
        ContainsSubstring("Tried to register an empty content creator (source: compiled in")
    );
}

/******************************************************************************/
// One process optimizes one problem: a second content creator is refused, naming the first one
TEST_CASE("GOptimizer refuses a second optimization problem", "[goptimizer][refusal]") {
    GOptimizer go;
    go.registerContentCreator(
        std::make_shared<Gem::Geneva::Individuals::GFunctionIndividualFactory>()
    );
    CHECK_THROWS_WITH(
        go.registerContentCreator(
            std::make_shared<Gem::Geneva::Individuals::GFunctionIndividualFactory>()
        ),
        ContainsSubstring("An optimization problem (individual) is already provided (compiled in")
    );
}
