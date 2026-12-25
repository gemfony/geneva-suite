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
#include <cmath>
#include <compare>
#include <cstddef>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <ranges>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp" // ASCENDING_NAN_LAST
#include "common/GEnumerate.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp" // isStrictlyBetter(double, double, MaxMode)
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief Shared multi-objective (Pareto) ranking utilities, for every optimization algorithm that offers a
 * Pareto / multi-objective selection mode (the evolutionary algorithm). Factored here so the dominance
 * test and the NSGA-II ranking exist exactly once.
 */

namespace Detail {

/**
 * @brief The dominance test of paretoDominates() on values read by two callables, so that it is the
 * same whether the values come from the individuals or from a table read from them before.
 *
 * @param n_crit The number of criteria
 * @param m The direction of the candidate dominator
 * @param a The fitness of the candidate dominator for a criterion
 * @param b The fitness of the candidate dominated individual for a criterion
 * @return true iff a strictly Pareto-dominates b
 */
template <typename a_type, typename b_type>
bool dominatesBy(std::size_t n_crit, MaxMode m, a_type const &a, b_type const &b) {
    bool strictly_better_somewhere = false;
    for(std::size_t c = 0; c < n_crit; ++c) {
        const double va = a(c);
        const double vb = b(c);
        // A tie leaves a criterion neutral: neither strictly worse nor strictly better
        if(isStrictlyWorse(va, vb, m)) {
            return false; // a is worse on some criterion -> cannot dominate
        }
        if(isStrictlyBetter(va, vb, m)) {
            strictly_better_somewhere = true; // a is strictly better here
        }
    }
    return strictly_better_somewhere;
}

/**
 * @brief The transformed fitness values of a set of individuals, read once: the values of pop[i] are
 * the n_crit entries from i * n_crit on, so that the dominance tests between all pairs of the set
 * read no individual again.
 *
 * @param pop The individuals (all with the same number of results)
 * @param n_crit The number of criteria of each
 * @return The values, row by row
 */
inline std::vector<double>
fitnessTable(const std::vector<const Gem::Geneva::Genome::GGenome *> &pop, std::size_t n_crit) {
    std::vector<double> table;
    table.reserve(pop.size() * n_crit);
    for(const auto *const ind : pop) {
        const std::vector<double> values = ind->transformedFitnesses();
        Gem::Common::checkThat(
            values.size() == n_crit,
            "An individual of a Pareto ranking has ",
            values.size(),
            " evaluation criteria, the first has ",
            n_crit
        );
        table.insert(table.end(), values.begin(), values.end());
    }
    return table;
}

/**
 * @brief Whether pop[p] dominates pop[q], from a table of fitnessTable()
 *
 * @param table The table @param n_crit The number of criteria @param modes The direction of each
 * individual @param p The candidate dominator @param q The candidate dominated individual
 * @return true iff pop[p] strictly Pareto-dominates pop[q]
 */
inline bool dominatesInTable(
    const std::vector<double> &table,
    std::size_t n_crit,
    const std::vector<MaxMode> &modes,
    std::size_t p,
    std::size_t q
) {
    return dominatesBy(
        n_crit,
        modes[p],
        [&](std::size_t c) { return table[(p * n_crit) + c]; },
        [&](std::size_t c) { return table[(q * n_crit) + c]; }
    );
}

/**
 * @brief The direction (MaxMode) of each individual of a set
 * @param pop The individuals @return Their directions, in the order of @p pop
 */
inline std::vector<MaxMode> maxModes(const std::vector<const Gem::Geneva::Genome::GGenome *> &pop) {
    std::vector<MaxMode> modes;
    modes.reserve(pop.size());
    for(const auto *const ind : pop) {
        modes.push_back(ind->settings().max_mode);
    }
    return modes;
}

} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Strict Pareto dominance: `a` dominates `b` iff `a` is no worse than `b` on @e every fitness
 * criterion and strictly better on @e at least one. Uses each criterion's transformed fitness and the
 * individual's MaxMode (so it is correct for both minimisation and maximisation). Equal values on a
 * criterion count as neither worse nor better, so equal fitness vectors dominate neither way. A NaN
 * criterion is worse than every number and equal to another NaN (isStrictlyBetter()): an individual with a
 * NaN where the other has a number cannot dominate it.
 *
 * @param a The candidate dominator
 * @param b The candidate dominated individual
 * @return true iff `a` strictly Pareto-dominates `b`
 */
inline bool
paretoDominates(const Gem::Geneva::Genome::GGenome &a, const Gem::Geneva::Genome::GGenome &b) {
    return Detail::dominatesBy(
        a.numberOfResults(),
        a.settings().max_mode,
        [&](std::size_t c) { return a.transformedFitness(c); },
        [&](std::size_t c) { return b.transformedFitness(c); }
    );
}

/******************************************************************************/
/**
 * @brief The NSGA-II crowding distance of each member of a set of individuals: per criterion, the
 * distance between the member's two neighbours in that criterion, divided by the set's span in it,
 * summed over the criteria. The members at either end of a criterion get an infinite distance. A small
 * distance marks a member whose neighbours lie close, so that it adds little to the spread of the set.
 * (Deb, Pratap, Agarwal, Meyarivan, "NSGA-II", IEEE Trans. Evol. Comput. 6(2), 2002.)
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @return The distance of each member, in the order of @p members
 */
inline std::vector<double>
crowdingDistances(const std::vector<const Gem::Geneva::Genome::GGenome *> &members) {
    const std::size_t n = members.size();
    std::vector<double> crowd(n, 0.);
    if(n == 0) {
        return crowd;
    }
    const std::size_t n_crit = members.front()->numberOfResults();
    for(std::size_t c = 0; c < n_crit; ++c) {
        // The members sorted by criterion c; equal values keep their order
        std::vector<std::size_t> by_c(n);
        std::ranges::iota(by_c, 0);
        const auto val = [&](std::size_t i) { return members[i]->transformedFitness(c); };
        std::ranges::stable_sort(by_c, Gem::Common::ASCENDING_NAN_LAST, val);
        crowd[by_c.front()] = std::numeric_limits<double>::infinity();
        crowd[by_c.back()] = std::numeric_limits<double>::infinity();
        // An infinite (or NaN) value leaves no finite span: its criterion adds nothing in between
        const double span = val(by_c.back()) - val(by_c.front());
        if(not std::isfinite(span) || span <= 0.) {
            continue;
        }
        for(std::size_t j = 1; j + 1 < n; ++j) {
            crowd[by_c[j]] += (val(by_c[j + 1]) - val(by_c[j - 1])) / span;
        }
    }
    return crowd;
}

/******************************************************************************/
/**
 * @brief NSGA-II ranking (best-first): a fast non-dominated sort partitions the population into
 * non-domination fronts, and within each front the individuals are ordered by @e decreasing crowding
 * distance (boundary points get infinite crowding so they are always retained). Concatenating the fronts
 * yields a best-first order suitable as a selection / recombination key. (Deb, Pratap, Agarwal,
 * Meyarivan, "NSGA-II", IEEE Trans. Evol. Comput. 6(2), 2002.)
 *
 * @param pop The individuals to rank (non-owning pointers; must all have the same number of results)
 * @return Indices into @p pop, ordered best-first
 */
namespace Detail {

/**
 * @brief Who dominates whom in a set: every unordered pair is tested once, on the values read once
 * from the individuals (fitnessTable()). The lists of dominated individuals come out in ascending
 * order, as from a test of every ordered pair.
 *
 * @param pop The individuals (all with the same number of results)
 * @param dominated Receives, per individual, the ones it dominates
 * @param dom_count Receives, per individual, how many dominate it
 */
inline void dominationOf(
    const std::vector<const Gem::Geneva::Genome::GGenome *> &pop,
    std::vector<std::vector<std::size_t>> &dominated,
    std::vector<std::size_t> &dom_count
) {
    const std::size_t sz = pop.size();
    dominated.assign(sz, {});
    dom_count.assign(sz, 0);
    if(sz == 0) {
        return;
    }
    const std::size_t n_crit = pop.front()->numberOfResults();
    const std::vector<double> table = fitnessTable(pop, n_crit);
    const std::vector<MaxMode> modes = maxModes(pop);
    for(std::size_t p = 0; p < sz; ++p) {
        for(std::size_t q = p + 1; q < sz; ++q) {
            if(dominatesInTable(table, n_crit, modes, p, q)) {
                dominated[p].push_back(q);
                ++dom_count[q];
            }
            else if(dominatesInTable(table, n_crit, modes, q, p)) {
                dominated[q].push_back(p);
                ++dom_count[p];
            }
        }
    }
}

/** @brief nonDominatedRank() step 1: fast non-dominated sort into best-first non-domination fronts. */
inline std::vector<std::vector<std::size_t>>
paretoFronts(const std::vector<const Gem::Geneva::Genome::GGenome *> &pop) {
    std::vector<std::vector<std::size_t>> dominated; // who each individual dominates
    std::vector<std::size_t> dom_count;              // how many dominate each individual
    dominationOf(pop, dominated, dom_count);

    std::vector<std::vector<std::size_t>> fronts(1);
    for(std::size_t p = 0; p < pop.size(); ++p) {
        if(dom_count[p] == 0) {
            fronts[0].push_back(p);
        }
    }

    std::size_t fi = 0;
    while(fi < fronts.size() && not fronts[fi].empty()) {
        std::vector<std::size_t> next_front;
        for(std::size_t const p : fronts[fi]) {
            for(std::size_t const q : dominated[p]) {
                if(--dom_count[q] == 0) {
                    next_front.push_back(q);
                }
            }
        }
        if(next_front.empty()) {
            break;
        }
        fronts.push_back(std::move(next_front));
        ++fi;
    }

    return fronts;
}

/**
 * @brief The first non-domination front of a set: the individuals no other one dominates, in the
 * order of the set
 * @param pop The individuals (all with the same number of results) @return Their indices
 */
inline std::vector<std::size_t>
firstParetoFront(const std::vector<const Gem::Geneva::Genome::GGenome *> &pop) {
    std::vector<std::size_t> front;
    if(pop.empty()) {
        return front;
    }
    const std::size_t n_crit = pop.front()->numberOfResults();
    const std::vector<double> table = fitnessTable(pop, n_crit);
    const std::vector<MaxMode> modes = maxModes(pop);
    for(std::size_t i = 0; i < pop.size(); ++i) {
        bool dominated = false;
        for(std::size_t j = 0; j < pop.size() && not dominated; ++j) {
            dominated = (i != j) && dominatesInTable(table, n_crit, modes, j, i);
        }
        if(not dominated) {
            front.push_back(i);
        }
    }
    return front;
}

/**
 * @brief nonDominatedRank() step 2: append one front's indices to @p order, by decreasing crowding
 * distance (crowdingDistances(); its boundary points come first); members of equal distance keep
 * their order in the front.
 */
inline void appendFrontByCrowding(
    const std::vector<const Gem::Geneva::Genome::GGenome *> &pop,
    const std::vector<std::size_t> &front,
    std::vector<std::size_t> &order
) {
    std::vector<const Gem::Geneva::Genome::GGenome *> members;
    members.reserve(front.size());
    for(std::size_t const i : front) {
        members.push_back(pop[i]);
    }
    const std::vector<double> crowd = crowdingDistances(members);
    std::vector<std::size_t> local_order(front.size());
    std::ranges::iota(local_order, 0);
    std::ranges::stable_sort(local_order, std::ranges::greater{}, [&](std::size_t i) {
        return crowd[i];
    });
    for(std::size_t const local : local_order) {
        order.push_back(front[local]);
    }
}

} /* namespace Detail */

inline std::vector<std::size_t>
nonDominatedRank(const std::vector<const Gem::Geneva::Genome::GGenome *> &pop) {
    const std::size_t sz = pop.size();
    const std::vector<std::vector<std::size_t>> fronts = Detail::paretoFronts(pop);

    std::vector<std::size_t> order;
    order.reserve(sz);
    for(const auto &front : fronts) {
        Detail::appendFrontByCrowding(pop, front, order);
    }
    return order;
}

/******************************************************************************/
namespace Detail {
/**
 * @brief The area that a set of points dominates in the plane of the first two criteria, bounded by the
 * reference values, both criteria minimized. Every point must lie below both reference values.
 *
 * @param points The points; only their first two values are read
 * @param ref_0 The reference value of the first criterion
 * @param ref_1 The reference value of the second criterion
 * @return The dominated area
 */
inline double dominatedArea(std::vector<std::vector<double>> points, double ref_0, double ref_1) {
    // Swept by ascending first criterion: a point lower in the second criterion than every point before
    // it adds the rectangle between it, the reference and the lowest second criterion so far
    std::ranges::sort(points, [](auto const &a, auto const &b) {
        return a[0] < b[0] || (a[0] == b[0] && a[1] < b[1]);
    });
    double area = 0.;
    double lowest_1 = ref_1;
    for(auto const &p : points) {
        if(p[1] < lowest_1) {
            area += (ref_0 - p[0]) * (lowest_1 - p[1]);
            lowest_1 = p[1];
        }
    }
    return area;
}
} /* namespace Detail */

/******************************************************************************/
namespace Detail {
/**
 * @brief The points that no other point weakly dominates, all criteria minimized: of repeated points
 * the first stays.
 *
 * @param points The points
 * @return The indices of the points that stay, in the order of ascending sums of their criteria
 */
inline std::vector<std::size_t> weaklyNonDominated(std::vector<std::vector<double>> const &points) {
    // A point is weakly dominated only by points whose criteria add up to no more than its own
    std::vector<std::size_t> by_sum(points.size());
    std::ranges::iota(by_sum, 0);
    std::ranges::stable_sort(by_sum, std::ranges::less{}, [&points](std::size_t i) {
        return std::ranges::fold_left(points[i], 0., std::plus{});
    });
    std::vector<std::size_t> kept;
    for(std::size_t const i : by_sum) {
        if(std::ranges::none_of(kept, [&](std::size_t k) {
               return std::ranges::equal(points[k], points[i], std::ranges::less_equal{});
           })) {
            kept.push_back(i);
        }
    }
    return kept;
}

/**
 * @brief The hypervolume of points by the WFG algorithm of While, Bradstreet and Barone ("A fast way of
 * calculating exact hypervolumes", IEEE Transactions on Evolutionary Computation 16(1), 2012), for any
 * number m >= 2 of criteria. The points are sorted by descending last criterion; the hypervolume is the
 * sum of each point's share over the points after it, which is its box minus the hypervolume of its
 * limit set (the points after it, each criterion raised to at least the point's). In the limit set the
 * last criterion is the point's own, so that hypervolume is a slab whose base, the hypervolume of the
 * limit set's non-dominated points in the first m - 1 criteria, @p lower computes.
 *
 * @param points The points, all minimized and below the reference on every criterion
 * @param reference The reference point
 * @param lower Computes the hypervolume of points below a reference in m - 1 criteria
 * @return The hypervolume
 */
template <typename lower_type>
double wfgHypervolume(
    std::vector<std::vector<double>> points,
    std::vector<double> const &reference,
    lower_type const &lower
) {
    std::size_t const last = reference.size() - 1;
    std::ranges::sort(points, std::ranges::greater{}, [last](auto const &p) { return p[last]; });
    std::vector<double> const lower_reference(reference.begin(), reference.end() - 1);
    double volume = 0.;
    for(std::size_t k = 0; k < points.size(); ++k) {
        auto const &p = points[k];
        std::vector<std::vector<double>> limit;
        for(std::size_t i = k + 1; i < points.size(); ++i) {
            std::vector<double> q(last);
            for(std::size_t c = 0; c < last; ++c) {
                q[c] = std::max(points[i][c], p[c]);
            }
            limit.push_back(std::move(q));
        }
        std::vector<std::vector<double>> base;
        for(std::size_t const i : weaklyNonDominated(limit)) {
            base.push_back(std::move(limit[i]));
        }
        double box = 1.;
        for(std::size_t c = 0; c < last; ++c) {
            box *= reference[c] - p[c];
        }
        volume += (reference[last] - p[last]) * (box - lower(std::move(base), lower_reference));
    }
    return volume;
}

/**
 * @brief hypervolume() of points that all lie below the reference: one criterion is the distance of the
 * lowest point to the reference, two the area of the dominated staircase, three the sum of the slabs
 * between successive values of the third criterion (each the area the points below it dominate in the
 * first two), and more criteria wfgHypervolume() down to three.
 *
 * @param points The points, all minimized and below the reference on every criterion
 * @param reference The reference point
 * @return The hypervolume
 */
inline double
hypervolumeBelow(std::vector<std::vector<double>> points, std::vector<double> const &reference) {
    if(points.empty()) {
        return 0.;
    }
    switch(reference.size()) {
    case 1:
        return reference[0] -
               std::ranges::min(points | std::views::transform([](auto const &p) { return p[0]; }));
    case 2:
        return dominatedArea(std::move(points), reference[0], reference[1]);
    case 3: {
        std::ranges::sort(points, std::ranges::less{}, [](auto const &p) { return p[2]; });
        double volume = 0.;
        std::vector<std::vector<double>> below;
        for(std::size_t i = 0; i < points.size(); ++i) {
            below.push_back(points[i]);
            double const next_2 = i + 1 < points.size() ? points[i + 1][2] : reference[2];
            if(next_2 > points[i][2]) {
                volume +=
                    dominatedArea(below, reference[0], reference[1]) * (next_2 - points[i][2]);
            }
        }
        return volume;
    }
    default:
        return wfgHypervolume(std::move(points), reference, hypervolumeBelow);
    }
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief The hypervolume of a set of points in criterion space: the volume of the region that at least
 * one point dominates and that the reference point bounds, all criteria minimized (an algorithm reads a
 * maximized criterion through minOnlyTransformedFitness(), which turns it into a minimized one).
 * Exact for every number of criteria: one, two and three by sweeps, more by the WFG algorithm
 * (Detail::hypervolumeBelow()). A point that does not lie below the reference on every criterion adds
 * nothing, and neither does a dominated or a repeated point.
 *
 * @param points The points, each with as many values as the reference point
 * @param reference The reference point (at least one criterion)
 * @return The hypervolume
 */
inline double
hypervolume(std::vector<std::vector<double>> points, std::vector<double> const &reference) {
    std::size_t const n_crit = reference.size();
    Gem::Common::checkThat(n_crit > 0, "the hypervolume needs a reference point with criteria");
    for(auto const &p : points) {
        Gem::Common::checkThat(
            p.size() == n_crit,
            "a point has ",
            p.size(),
            " values, the reference point ",
            n_crit
        );
    }
    std::erase_if(points, [&reference](auto const &p) {
        for(std::size_t c = 0; c < p.size(); ++c) {
            if(not(p[c] < reference[c])) {
                return true;
            }
        }
        return false;
    });
    return Detail::hypervolumeBelow(std::move(points), reference);
}

/******************************************************************************/
namespace Detail {
/**
 * @brief The criteria of each member, all minimized (minOnlyTransformedFitness()).
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @return One vector of criteria per member, in the order of @p members
 */
inline std::vector<std::vector<double>>
minimizedCriteria(std::vector<const Gem::Geneva::Genome::GGenome *> const &members) {
    std::vector<std::vector<double>> points;
    points.reserve(members.size());
    for(auto const *member : members) {
        std::vector<double> p(member->numberOfResults());
        for(std::size_t c = 0; c < p.size(); ++c) {
            p[c] = minOnlyTransformedFitness(*member, c);
        }
        points.push_back(std::move(p));
    }
    return points;
}

/**
 * @brief The reference point of a trim by hypervolume contribution: per criterion the worst value of
 * the points plus their extent divided by H, where H is the largest number of divisions whose simplex
 * lattice, C(H + m - 1, m - 1) points in m criteria, does not exceed the number of points kept. A
 * uniform set of that many points then keeps its ends, as the reference point of Ishibuchi, Imada,
 * Setoguchi and Nojima intends ("How to specify a reference point in hypervolume calculation for fair
 * performance comparison", Evolutionary Computation 26(3), 2018). A criterion without extent counts as
 * one of extent 1. With one criterion the lattice has one point whatever H is, so that no H is the largest;
 * every margin serves there, and H is 1.
 *
 * @param points The points, all minimized and with the same number of criteria (at least one point)
 * @param n_keep The number of points that are to stay
 * @return The reference point
 */
inline std::vector<double>
trimReference(std::vector<std::vector<double>> const &points, std::size_t n_keep) {
    std::size_t const m = points.front().size();
    auto const lattice = [m](std::size_t h) {
        double n = 1.;
        for(std::size_t k = 1; k < m; ++k) {
            n = n * static_cast<double>(h + k) / static_cast<double>(k);
        }
        return n;
    };
    std::size_t h = 1;
    while(m > 1 and lattice(h + 1) <= static_cast<double>(n_keep)) {
        ++h;
    }
    std::vector<double> reference(m);
    for(std::size_t c = 0; c < m; ++c) {
        auto const [lo, hi] = std::ranges::minmax(
            points | std::views::transform([c](auto const &p) { return p[c]; })
        );
        reference[c] = hi + (hi > lo ? hi - lo : 1.) / static_cast<double>(h);
    }
    return reference;
}

/**
 * @brief The area that @p points[i] alone dominates among points of two criteria: along the first
 * criterion, the widths times the heights of the strips of the point's box that no other point
 * dominates. No area is subtracted from another, so that a small share beside a point far away keeps
 * its digits. In a non-dominated set there is one strip, the distance to the next point in each criterion.
 *
 * @param points The points, all minimized and below the reference
 * @param i The point whose share is computed
 * @param reference The reference point
 * @return The share of @p points[i]
 */
inline double exclusiveArea(
    std::vector<std::vector<double>> const &points,
    std::size_t i,
    std::vector<double> const &reference
) {
    auto const &p = points[i];
    double area = 0.;
    double from = p[0];
    while(from < reference[0]) {
        // How far up the second criterion is free at `from`, and where a lower point ends the strip
        double top = reference[1];
        for(std::size_t j = 0; j < points.size(); ++j) {
            if(j != i && points[j][0] <= from) {
                top = std::min(top, points[j][1]);
            }
        }
        if(top <= p[1]) {
            break;
        }
        double to = reference[0];
        for(auto const &q : points) {
            if(q[0] > from && q[1] < top) {
                to = std::min(to, q[0]);
            }
        }
        area += (to - from) * (top - p[1]);
        from = to;
    }
    return area;
}

/**
 * @brief The hypervolume that @p points[i] alone dominates (its exclusive hypervolume, as in the WFG
 * algorithm): the volume of the box between the point and the reference minus the hypervolume of the
 * other points moved into that box (each criterion raised to at least the point's). A moved point that
 * another moved point weakly dominates adds nothing to that hypervolume and is left out. Removing
 * another point never makes the share smaller, and neither does a reference point that moves outward.
 * Two criteria need no difference of volumes (exclusiveArea()); with more, the share of a point is lost
 * in rounding where another point makes the box more than about 1e16 times as large as the share.
 *
 * @param points The points, all minimized and below the reference
 * @param i The point whose share is computed
 * @param reference The reference point
 * @return The share of @p points[i]
 */
inline double exclusiveHypervolume(
    std::vector<std::vector<double>> const &points,
    std::size_t i,
    std::vector<double> const &reference
) {
    if(reference.size() == 2) {
        return exclusiveArea(points, i, reference);
    }
    auto const &p = points[i];
    std::vector<std::vector<double>> moved;
    for(std::size_t j = 0; j < points.size(); ++j) {
        if(j != i) {
            std::vector<double> q(p.size());
            for(std::size_t c = 0; c < p.size(); ++c) {
                q[c] = std::max(points[j][c], p[c]);
            }
            moved.push_back(std::move(q));
        }
    }
    std::vector<std::vector<double>> kept;
    for(std::size_t const k : weaklyNonDominated(moved)) {
        kept.push_back(std::move(moved[k]));
    }
    double box = 1.;
    for(std::size_t c = 0; c < p.size(); ++c) {
        box *= reference[c] - p[c];
    }
    return box - hypervolume(std::move(kept), reference);
}

/**
 * @brief Scales each criterion of a set of points by a power of two, so that its largest magnitude lies
 * in [1, 2). A share is a product over the criteria, which overflows or vanishes where their units are
 * very large or small. A power of two changes no digit, so the shares keep their order, ties included.
 *
 * @param points The points, with finite criteria; scaled in place
 */
inline void scaleCriteria(std::vector<std::vector<double>> &points) {
    std::size_t const n_crit = points.empty() ? 0 : points.front().size();
    for(std::size_t c = 0; c < n_crit; ++c) {
        double largest = 0.;
        for(auto const &p : points) {
            largest = std::max(largest, std::abs(p[c]));
        }
        if(largest > 0.) {
            int const exponent = std::ilogb(largest);
            for(auto &p : points) {
                p[c] = std::scalbn(p[c], -exponent);
            }
        }
    }
}

/**
 * @brief The order in which points are removed one at a time until @p n_keep stay, each time the one
 * with the smallest exclusiveHypervolume() among those left, of equal ones the first. A protected point is
 * never removed (its share counts as infinite); the removals end when only such points are left. Before each
 * removal @p reference_of gives the reference point for the points left.
 *
 * Only shares that can decide a removal are computed anew. A share computed earlier is a lower bound of
 * the share now, as long as the reference point has moved outward or not at all (a reference that
 * moves inward on a criterion voids all bounds). Before each removal the smallest bound is computed
 * anew, together with every bound within a rounding tolerance of it, until the smallest bound is a
 * share computed against the points left: then no other share can be smaller or equal and come before
 * it, and the removal is the one that computing every share anew would make.
 *
 * @param points The points, all minimized and with finite criteria
 * @param is_protected Whether a point is never removed, one value per point
 * @param n_keep The number of points that stay, unless more are protected
 * @param reference_of Gives the reference point for the points left (all below it)
 * @return Positions in @p points, in the order of their removal
 */
template <typename reference_of_type>
std::vector<std::size_t> hypervolumeRemovalOrder(
    std::vector<std::vector<double>> points,
    std::vector<bool> is_protected,
    std::size_t n_keep,
    reference_of_type const &reference_of
) {
    std::vector<std::size_t> left(points.size());
    std::ranges::iota(left, 0);
    std::vector<double> bound(points.size());
    auto const reset_bounds = [&bound, &is_protected] {
        std::ranges::transform(is_protected, bound.begin(), [](bool stays) {
            return stays ? std::numeric_limits<double>::infinity()
                         : -std::numeric_limits<double>::infinity();
        });
    };
    reset_bounds();
    std::vector<double> reference;
    std::vector<std::size_t> order;
    n_keep = std::max(n_keep, static_cast<std::size_t>(std::ranges::count(is_protected, true)));
    while(points.size() > n_keep) {
        std::vector<double> now = reference_of(points);
        if(not std::ranges::equal(now, reference, std::ranges::greater_equal{})) {
            reset_bounds();
        }
        reference = std::move(now);
        // Far above the rounding of a share: a millionth of a millionth of the box all shares lie in
        double tolerance = 1e-12;
        for(std::size_t c = 0; c < reference.size(); ++c) {
            tolerance *=
                reference[c] - std::ranges::min(points | std::views::transform([c](auto const &p) {
                                                    return p[c];
                                                }));
        }
        std::vector<bool> fresh(points.size(), false);
        std::size_t gone = 0;
        for(bool computed = true; computed;) {
            gone = static_cast<std::size_t>(std::ranges::min_element(bound) - bound.begin());
            computed = false;
            for(std::size_t j = 0; j < points.size(); ++j) {
                if(not fresh[j] && not is_protected[j] && bound[j] <= bound[gone] + tolerance) {
                    bound[j] = exclusiveHypervolume(points, j, reference);
                    fresh[j] = computed = true;
                }
            }
        }
        order.push_back(left[gone]);
        auto const at = static_cast<std::ptrdiff_t>(gone);
        left.erase(left.begin() + at);
        points.erase(points.begin() + at);
        bound.erase(bound.begin() + at);
        is_protected.erase(is_protected.begin() + at);
    }
    return order;
}

/**
 * @brief The best member of each criterion, in the order of the criteria: the member with the smallest value
 * of it; of several the one that is best in the other criteria, compared one after the other, and of equal
 * ones the last. A member that is the best of several criteria is named once. NaN counts as +infinity.
 *
 * @param points The criteria of the members, all minimized
 * @return Their positions, at most one per criterion
 */
inline std::vector<std::size_t>
bestOfEachCriterion(std::vector<std::vector<double>> const &points) {
    std::vector<std::size_t> bests;
    std::size_t const n_crit = points.empty() ? 0 : points.front().size();
    for(std::size_t c = 0; c < n_crit; ++c) {
        auto const at_least_as_good = [&points, c](std::size_t i, std::size_t j) {
            auto const &a = points[i];
            auto const &b = points[j];
            if(auto const order = std::weak_order(
                   std::isnan(a[c]) ? std::numeric_limits<double>::infinity() : a[c],
                   std::isnan(b[c]) ? std::numeric_limits<double>::infinity() : b[c]
               );
               order != 0) {
                return order < 0;
            }
            return not std::ranges::lexicographical_compare(b, a, Gem::Common::ASCENDING_NAN_LAST);
        };
        std::size_t best = 0;
        for(std::size_t i = 1; i < points.size(); ++i) {
            if(at_least_as_good(i, best)) {
                best = i;
            }
        }
        if(not std::ranges::contains(bests, best)) {
            bests.push_back(best);
        }
    }
    return bests;
}

/**
 * @brief The order in which a trim by hypervolume contribution removes the members of a set; the last
 * @p n_keep members of it are those that stay. The best member of each criterion (bestOfEachCriterion())
 * goes after all others, that of the first criterion last, so that a trim keeps them; one to fewer
 * members than criteria keeps those of the first criteria. A criterion that is not a finite number gives no
 * defined share: of the other members those with a criterion of +infinity (or NaN) go first, then the finite
 * ones in hypervolumeRemovalOrder(), which sees only the finite members (scaled, scaleCriteria()), then
 * those with -infinity (and neither of those); within each of the two non-finite groups the first goes
 * first.
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @param n_keep The number of members that are to stay
 * @param reference_per_removal false: the reference point is trimReference() of the finite members for
 *   the room the others that stay leave them, fixed before the first removal (a trim to
 *   @p n_keep); true: before each removal, trimReference() of the finite members left for one fewer,
 *   as a trim by one member would choose it (the order of a whole set, @p n_keep is not read)
 * @return Positions in @p members, every one of them
 */
inline std::vector<std::size_t> hypervolumeRemovalOrder(
    std::vector<const Gem::Geneva::Genome::GGenome *> const &members,
    std::size_t n_keep,
    bool reference_per_removal
) {
    auto const points = minimizedCriteria(members);
    std::vector<std::size_t> const protected_ones = bestOfEachCriterion(points);
    std::vector<std::size_t> order; // begins with the worst
    std::vector<std::size_t> finite;
    std::vector<std::size_t> best;
    std::vector<std::vector<double>> finite_points;
    std::vector<bool> finite_protected;
    std::size_t n_others = 0; // the protected ones and the best that are not finite
    for(std::size_t pos = 0; pos < points.size(); ++pos) {
        auto const &p = points[pos];
        bool const stays = std::ranges::contains(protected_ones, pos);
        bool const is_worst = std::ranges::any_of(p, [](double f) {
            return not(f <= std::numeric_limits<double>::max());
        });
        bool const is_best = std::ranges::contains(p, -std::numeric_limits<double>::infinity());
        if(not is_worst and not is_best) {
            finite.push_back(pos);
            finite_points.push_back(p);
            finite_protected.push_back(stays);
            continue;
        }
        n_others += stays or not is_worst ? 1 : 0;
        if(not stays) {
            (is_worst ? order : best).push_back(pos);
        }
    }
    scaleCriteria(finite_points);
    std::vector<std::size_t> finite_order;
    if(reference_per_removal) {
        finite_order =
            hypervolumeRemovalOrder(finite_points, finite_protected, 0, [](auto const &left) {
                return trimReference(left, left.size() - 1);
            });
    }
    else if(std::size_t const room = n_keep - std::min(n_keep, n_others); room < finite.size()) {
        finite_order = hypervolumeRemovalOrder(
            finite_points,
            finite_protected,
            room,
            [reference = trimReference(finite_points, room)](auto const &) { return reference; }
        );
    }
    // The other finite members that stay follow in their order
    for(std::size_t i = 0; i < finite.size(); ++i) {
        if(not finite_protected[i] and not std::ranges::contains(finite_order, i)) {
            finite_order.push_back(i);
        }
    }
    std::ranges::transform(finite_order, std::back_inserter(order), [&finite](std::size_t i) {
        return finite[i];
    });
    std::ranges::copy(best, std::back_inserter(order));
    std::ranges::copy(protected_ones | std::views::reverse, std::back_inserter(order));
    return order;
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Reduces a set of mutually non-dominated individuals to at most @p n_keep members by removing
 * the member whose exclusive share of the hypervolume is smallest, one at a time, and computing the
 * shares anew after each removal, as the selection of SMS-EMOA does (Beume, Naujoks, Emmerich,
 * "SMS-EMOA: Multiobjective selection based on dominated hypervolume", European Journal of Operational
 * Research 181(3), 2007). The best member of each criterion always stays (Detail::bestOfEachCriterion());
 * with @p n_keep below their number those of the first criteria do. The reference point is fixed before
 * the first removal (Detail::trimReference()). Of members with equal shares the first goes. Exact
 * for every number of criteria (hypervolume()); only the shares that can decide a removal are
 * computed anew (Detail::hypervolumeRemovalOrder()).
 *
 * A criterion that is not a finite number gives no defined share; the shares and the reference point
 * are computed from the finite members only, and the others are placed as
 * Detail::hypervolumeRemovalOrder() says.
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @param n_keep The number of members that stay
 * @return The members that stay, in their order in @p members
 */
inline std::vector<const Gem::Geneva::Genome::GGenome *>
trimByHypervolume(std::vector<const Gem::Geneva::Genome::GGenome *> members, std::size_t n_keep) {
    if(members.size() <= n_keep) {
        return members;
    }
    std::vector<bool> stays(members.size(), false);
    for(std::size_t const i : Detail::hypervolumeRemovalOrder(members, n_keep, false) |
                                  std::views::drop(members.size() - n_keep)) {
        stays[i] = true;
    }
    std::vector<const Gem::Geneva::Genome::GGenome *> kept;
    for(std::size_t i = 0; i < members.size(); ++i) {
        if(stays[i]) {
            kept.push_back(members[i]);
        }
    }
    return kept;
}

/******************************************************************************/

} // namespace Gem::Geneva::OptimizationAlgorithms
