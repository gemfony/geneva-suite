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
#include <cstddef>
#include <iterator>
#include <memory>
#include <numeric>
#include <ranges>
#include <span>
#include <tuple>
#include <vector>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp" // ASCENDING_NAN_LAST
#include "geneva/GenevaHelperFunctions.hpp"       // GBestFirst, genomeOf()
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GParetoTools.hpp"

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
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): the range is only read, in place
[[nodiscard]] Fitness bestFitness(range_type &&individuals) {
    Gem::Common::checkThat(
        not std::ranges::empty(individuals),
        "bestFitness(): the range of individuals is empty"
    );
    Gem::Common::checkThat(
        std::ranges::all_of(
            individuals,
            [](const auto &item) { return Geneva::Detail::genomeOf(item).is_processed(); }
        ),
        "bestFitness(): an individual of the range is not evaluated"
    );
    return Geneva::Detail::genomeOf(*std::ranges::min_element(individuals, GBestFirst{})).fitness();
}

/******************************************************************************/
/**
 * @brief How many individuals of a range are due for evaluation: what a submission of the range evaluates
 * @param individuals The individuals, or handles to them
 * @return Their number
 */
template <std::ranges::input_range range_type>
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): the range is only read, in place
[[nodiscard]] std::uint64_t countDue(range_type &&individuals) {
    return static_cast<std::uint64_t>(std::ranges::count_if(individuals, [](const auto &item) {
        return Geneva::Detail::genomeOf(item).is_due_for_processing();
    }));
}

/******************************************************************************/
namespace Detail {
/**
 * @brief The positions of evaluated individuals in the order in which one optimization algorithm hands
 * them to the next (orderForHandOver()).
 *
 * @param members The individuals (all evaluated, with the same number of criteria)
 * @return Positions in @p members, in hand-over order
 */
inline std::vector<std::size_t> handOverRank(const std::vector<const Genome::GGenome *> &members) {
    std::size_t const n_criteria = members.front()->numberOfResults();
    Gem::Common::checkThat(
        std::ranges::all_of(
            members,
            [n_criteria](const auto *m) { return m->numberOfResults() == n_criteria; }
        ),
        "orderForHandOver(): the individuals have different numbers of criteria"
    );
    auto const member = [&members](std::size_t i) { return members[i]; };

    std::vector<std::size_t> order(members.size());
    std::ranges::iota(order, 0);
    if(n_criteria == 1) {
        std::ranges::stable_sort(order, GBestFirst{}, member);
        return order;
    }

    // The fronts best first. A front is trimmed by hypervolume contribution one member at a time,
    // each removal a trim by one member (hypervolumeRemovalOrder() with the reference point chosen
    // anew before each removal); the member that goes first stands last, so the first k of a front
    // are what such a trim leaves of it at k members. The trim sees the front in an order of its own
    // -- by criteria, members with equal criteria last to first -- so that the result depends on the
    // set alone (also in the rounding of the contributions), members with equal criteria keep their
    // order, and ordering an ordered population changes nothing.
    auto const by_criteria = [&members](std::size_t a, std::size_t b) {
        return std::ranges::lexicographical_compare(
            members[a]->transformedFitnesses(),
            members[b]->transformedFitnesses(),
            Gem::Common::ASCENDING_NAN_LAST
        );
    };
    order.clear();
    for(const auto &front : paretoFronts(members)) {
        std::vector<std::size_t> seen = front;
        std::ranges::stable_sort(seen, by_criteria);
        std::ranges::reverse(seen);
        std::vector<const Genome::GGenome *> front_members;
        std::ranges::transform(seen, std::back_inserter(front_members), member);
        for(std::size_t const i :
            hypervolumeRemovalOrder(front_members, 0, true) | std::views::reverse) {
            order.push_back(seen[i]);
        }
    }

    // The best in the main criterion first of all; each front ends its removals with the best of each
    // criterion, that of the first one last
    auto const best = std::ranges::min_element(order, GBestFirst{}, member);
    std::ranges::rotate(order.begin(), best, best + 1);
    return order;
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Brings a population into the order in which one optimization algorithm hands it to the next.
 *
 * The evaluated individuals come first, then those without a valid evaluation in their order. The
 * evaluated ones are ordered by their fitness: with one criterion best first, ties in their order;
 * with several the non-domination fronts in rank order, within a front by contribution to the
 * hypervolume, largest first, and the best individual in the main criterion first of all. "Largest
 * first" is the reverse of the order in which trimByHypervolume() removes the members of a front one
 * at a time, so the first k of a front are what such a trim leaves of it at k members. An algorithm that takes fewer individuals
 * than it is given takes the first ones, so it gets the best and, with several criteria, a spread
 * front. Ordering a population that is already in this order changes nothing.
 *
 * @param population The handles of the population
 */
inline void orderForHandOver(std::span<std::unique_ptr<Genome::GGenome>> population) {
    auto const evaluated_end = std::ranges::stable_partition(population, [](const auto &p) {
                                   return p->is_processed();
                               }).begin();
    std::span<std::unique_ptr<Genome::GGenome>> const evaluated(population.begin(), evaluated_end);
    if(evaluated.empty()) {
        return;
    }

    std::vector<const Genome::GGenome *> members;
    std::ranges::transform(evaluated, std::back_inserter(members), [](const auto &p) {
        return p.get();
    });
    std::vector<std::unique_ptr<Genome::GGenome>> ordered;
    ordered.reserve(evaluated.size());
    for(std::size_t const i : Detail::handOverRank(members)) {
        ordered.push_back(std::move(evaluated[i]));
    }
    std::ranges::move(ordered, evaluated.begin());
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
