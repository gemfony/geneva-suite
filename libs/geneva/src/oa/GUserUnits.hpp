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

// A library-private header: the map from the normalized internal coordinate of the floating-point
// parameters to the user's values, and how far a parameter without bounds can go on it. Only the
// sources of the library include this header; it is not installed.

// Standard headers go here
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

// Geneva headers go here
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The map from the normalized internal coordinate to the user's value, x = anchor + u * scale:
 * read off a copy of an individual at the internal points 0 and 1/4.
 *
 * @param individual The individual
 * @return The anchor and the scale of each active floating-point parameter
 */
[[nodiscard]] inline std::pair<std::vector<double>, std::vector<double>>
userUnits(const Genome::GGenome &individual) {
    constexpr double QUARTER = 0.25;
    const std::size_t n = individual.countFpParameters(ActivityMode::ADAPTED);
    const auto probe = individual.clone();
    probe->setInternalFpValues(std::vector<double>(n, 0.), ActivityMode::ADAPTED);
    std::vector<double> anchor = probe->fpParameterValues(ActivityMode::ADAPTED);
    probe->setInternalFpValues(std::vector<double>(n, QUARTER), ActivityMode::ADAPTED);
    std::vector<double> scale = probe->fpParameterValues(ActivityMode::ADAPTED);
    for(std::size_t j = 0; j < n; ++j) {
        scale[j] = (scale[j] - anchor[j]) / QUARTER;
    }
    return {std::move(anchor), std::move(scale)};
}

/******************************************************************************/
/**
 * @brief How far from 0 the internal coordinate of a parameter without bounds can go: shortly before the
 * coordinate or the user's value would leave the type of the parameter.
 *
 * @param individual The individual
 * @return The largest magnitude for each active floating-point parameter, infinity for a bounded one,
 * whose values are folded into its range
 */
[[nodiscard]] inline std::vector<double> farthestInternalValues(const Genome::GGenome &individual) {
    constexpr double MOST = 0.9;
    const auto [anchor, scale] = userUnits(individual);
    const std::size_t n_double = individual.countParameters<double>(ActivityMode::ADAPTED);
    std::vector<double> farthest;
    for(const auto &bounds : individual.fpBounds(ActivityMode::ADAPTED)) {
        const std::size_t j = farthest.size();
        const double largest = j < n_double
                                 ? std::numeric_limits<double>::max()
                                 : static_cast<double>(std::numeric_limits<float>::max());
        farthest.push_back(
            bounds ? std::numeric_limits<double>::infinity()
                   : ((MOST * largest) - std::abs(anchor[j])) / std::max(scale[j], 1.)
        );
    }
    return farthest;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
