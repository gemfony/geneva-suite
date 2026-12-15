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

#pragma once

/**
 * @file
 * Geneva's short namespace names: the alias `Gem::Geneva::OA` for the optimization algorithms, and
 * the namespaces `Gem::Geneva::Genome`, `Gem::Geneva::Individuals` and `Gem::Geneva::Benchmarks`.
 * Code inside `Gem::Geneva` reaches all four unqualified; a program writes
 * `using namespace Gem::Geneva;` (or an alias of its own) and then names `OA::`, `Genome::`,
 * `Individuals::` and `Benchmarks::` the same way. Nothing is declared in the global namespace, so
 * a program is free to have a `Genome` or `Benchmarks` of its own there.
 *
 * Every Geneva header that uses the alias includes this file, and so does the root of the genome
 * classes (genome/GGenome.hpp). The target namespaces are only declared here, which adds no
 * dependency. (The namespace Gem::Geneva::Interface has no alias; it is named in full.)
 */

namespace Gem::Geneva::OptimizationAlgorithms {}
namespace Gem::Geneva::Genome {}
namespace Gem::Geneva::Individuals {}
namespace Gem::Geneva::Benchmarks {}

namespace Gem::Geneva {
namespace OA = OptimizationAlgorithms;
} /* namespace Gem::Geneva */
