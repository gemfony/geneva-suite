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

// A library-private header: the rule by which a descent that respects bounds holds a parameter at one.
// Only the sources of the library include this header; it is not installed.

#include "geneva/genome/GGenomeBuilder.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief Whether a move of a parameter would lead out of its limits at once
 * @param x The value of the parameter @param limits Its limits @param move The move, of any size
 * @return Whether the parameter is at the limit the move leads to
 */
[[nodiscard]] inline bool leadsOut(double x, Genome::Bounds<double> const &limits, double move) {
    return (move < 0. and x <= limits.lower) or (move > 0. and x >= limits.upper);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
