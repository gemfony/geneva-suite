/**
 * @file MyOptimizer.cpp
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
 * The program of section 4 of docs/writing-optimization-problems.md: the marked region is the guide's
 * code block (the test ApiSurfaceUnchanged compares them). Its problem is the one of section 6
 * (MyProblem.hpp), compiled in.
 */

#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"

#include "MyProblem.hpp"

using namespace Gem::Geneva;

// clang-format off
//! [guide-main]
int main(int argc, char **argv) {
    return Gem::Geneva::runOptimization(argc, argv, {.produce = [](GOptimizer &go, const auto &) {
        auto const factory =                                       // the problem of section 6
            std::make_shared<Genome::GIndividualFactoryT<MyProblem>>("./config/MyProblem.json");
        go.registerContentCreator(factory);
        auto const best = go.optimize().getBestGlobalIndividual<MyProblem>();
        return 0;
    }});
}
//! [guide-main]
// clang-format on
