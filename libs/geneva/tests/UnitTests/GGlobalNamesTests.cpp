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

#include <catch2/catch_test_macros.hpp>

#include "geneva/GNamespaceAliases.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"

// Geneva declares nothing in the global namespace: its short names OA, Genome, Individuals and
// Benchmarks live in Gem::Geneva, so a program that includes Geneva may use them for its own
// globals. A global variable and a global namespace alias of the same name cannot coexist, so this
// file does not compile while a Geneva header declares any of the four at global scope.
// These names are the point of the test, hence the suppressed naming check.
// NOLINTBEGIN(readability-identifier-naming)
[[maybe_unused]] static constexpr int OA = 1;
[[maybe_unused]] static constexpr int Genome = 2;
[[maybe_unused]] static constexpr int Individuals = 3;
[[maybe_unused]] static constexpr int Benchmarks = 4;
// NOLINTEND(readability-identifier-naming)

TEST_CASE(
    "Geneva leaves the global names OA Genome Individuals and Benchmarks to the user",
    "[geneva]"
) {
    CHECK(OA + Genome + Individuals + Benchmarks == 10);
    // The short names are reached through Gem::Geneva
    CHECK(not Gem::Geneva::OA::GOptimizationAlgorithmBase::class_name.empty());
}
