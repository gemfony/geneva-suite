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

#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <ranges>
#include <tuple>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "geneva/GenevaHelperFunctions.hpp" // GBestFirst
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief Operations on a range of individuals that several optimization algorithms share.
 *
 * They take a range of individuals or of handles to them (std::unique_ptr, std::shared_ptr, raw
 * pointers), so they serve the population as well as any part of it or a set the algorithm keeps
 * beside it. Where the standard library has the algorithm, the algorithms call it directly with the
 * order GBestFirst; what is here carries a rule the standard library cannot express.
 */

namespace Detail {
/** @brief The individual an element of a range is or points to */
template <typename item_type>
const Genome::GGenome &genomeOf(const item_type &item) {
    if constexpr(std::derived_from<item_type, Genome::GGenome>) {
        return item;
    }
    else {
        return *item;
    }
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief The fitness (raw, transformed) of the main criterion of the best individual of a range: the
 * first individual than which none is strictly better (GBestFirst).
 *
 * A tie goes to the first in the order of the range. A NaN fitness is worse than every number, so an
 * individual with one is returned only if all have one. The range is not changed.
 *
 * @param individuals The individuals, or handles to them; not empty, and every one evaluated (both are
 *   refused with an exception)
 * @return The raw and the transformed fitness of the best individual
 */
template <std::ranges::forward_range range_type>
[[nodiscard]] std::tuple<double, double> bestFitness(range_type &&individuals) {
    Gem::Common::checkThat(
        not std::ranges::empty(individuals),
        "bestFitness(): the range of individuals is empty"
    );
    Gem::Common::checkThat(
        std::ranges::all_of(
            individuals,
            [](const auto &item) { return Detail::genomeOf(item).is_processed(); }
        ),
        "bestFitness(): an individual of the range is not evaluated"
    );
    return Detail::genomeOf(*std::ranges::min_element(individuals, GBestFirst{})).getFitnessTuple();
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
