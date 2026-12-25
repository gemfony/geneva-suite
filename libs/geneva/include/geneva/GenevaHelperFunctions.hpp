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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"
#include "geneva/GNamespaceAliases.hpp"

// Standard headers go here
#include <concepts>
#include <sstream>
#include <tuple>
#include <type_traits>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "courtier/GCourtierEnums.hpp"
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief Transforms the individual fitness so that the optimization algorithm always "sees" a
 * minimization problem.
 *
 * For minimization individuals the transformed fitness is returned unchanged; for maximization
 * individuals it is negated (with the numeric extremes max/lowest swapped) so that a smaller
 * returned value is always "better". Optimization algorithms should retrieve fitness only through
 * this function.
 */
double minOnlyTransformedFitness(const Genome::GGenome &item, std::size_t id = 0);

/******************************************************************************/
/**
 * @brief The limits of the floating-point parameters in the normalized internal coordinate, ordered as
 * GGenome::internalFpValues() returns the values: the smallest and the largest value a bounded
 * parameter can hold, both included; -infinity and infinity for a parameter without bounds.
 */
[[nodiscard]] std::vector<Genome::Bounds<double>>
internalFpLimits(const Genome::GGenome &individual, ActivityMode am = ActivityMode::ALL);

/******************************************************************************/
/**
 * @brief The order of two fitness values under an optimization direction (MAXIMIZE: larger is better).
 *
 * Gem::Common::isStrictlyBetter() and its three companions with the direction as a SortOrder: strict
 * means a tie is neither better nor worse; NaN is worse than every number and equal to another NaN;
 * isBetterOrEqual(x, y, m) is exactly not isStrictlyBetter(y, x, m).
 */
[[nodiscard]] bool isStrictlyBetter(double x, double y, MaxMode m);
/** @brief Strictly worse: isStrictlyBetter(y, x, m) */
[[nodiscard]] bool isStrictlyWorse(double x, double y, MaxMode m);
/** @brief Better or equal: not isStrictlyBetter(y, x, m) */
[[nodiscard]] bool isBetterOrEqual(double x, double y, MaxMode m);
/** @brief Worse or equal: not isStrictlyBetter(x, y, m) */
[[nodiscard]] bool isWorseOrEqual(double x, double y, MaxMode m);

/******************************************************************************/
/**
 * @brief The order of two evaluated individuals by their main fitness criterion.
 *
 * Compares minOnlyTransformedFitness() of criterion 0 with the order of the values above, so a tie is
 * neither better nor worse and NaN is worse than every number. Both individuals must be evaluated and
 * share the same MaxMode (checked).
 */
[[nodiscard]] bool isStrictlyBetter(const Genome::GGenome &x, const Genome::GGenome &y);
/** @brief Strictly worse: isStrictlyBetter(y, x) */
[[nodiscard]] bool isStrictlyWorse(const Genome::GGenome &x, const Genome::GGenome &y);
/** @brief Better or equal: not isStrictlyBetter(y, x) */
[[nodiscard]] bool isBetterOrEqual(const Genome::GGenome &x, const Genome::GGenome &y);
/** @brief Worse or equal: not isStrictlyBetter(x, y) */
[[nodiscard]] bool isWorseOrEqual(const Genome::GGenome &x, const Genome::GGenome &y);

/******************************************************************************/
namespace Detail {
/** @brief The individual an argument is or points to @param item It, or a handle to it @return It */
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
 * @brief The comparator of a sort of individuals best first: isStrictlyBetter() on two individuals.
 *
 * A strict weak order (ties are equivalent, NaN fitness last), so std::ranges::sort, stable_sort,
 * partial_sort and min_element accept it; a stable sort keeps tied individuals in their order. It takes
 * the individuals themselves or any handle to one (std::unique_ptr, std::shared_ptr, a raw pointer).
 */
struct GBestFirst {
    /** @brief true if x (an individual or a handle to one) is strictly better than y */
    template <typename lhs_type, typename rhs_type>
    [[nodiscard]] static bool operator()(const lhs_type &x, const rhs_type &y) {
        return isStrictlyBetter(Detail::genomeOf(x), Detail::genomeOf(y));
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva */
