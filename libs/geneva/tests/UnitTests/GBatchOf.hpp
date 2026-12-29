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
 * @file GBatchOf.hpp
 *
 * @brief A function of one point as the evaluator of a list of points that the numerical tools of
 * the algorithms (GHesseError, GLineSearch) ask for.
 */

#pragma once

#include <ranges>
#include <vector>

namespace Gem::Tests {

/**
 * @brief An evaluator of a list of points over @p f
 * @param f The function, called with one point
 * @return A callable that returns the values of the points it is given, in their order
 */
template <typename F>
auto batchOf(const F &f) {
    return [f](std::vector<std::vector<double>> const &points) {
        return points | std::views::transform(f) | std::ranges::to<std::vector<double>>();
    };
}

} // namespace Gem::Tests
