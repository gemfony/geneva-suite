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
#include "common/GCommonMathHelperFunctionsT.hpp" // ascendingNaNLast
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp" // isBetter(double, double, maxMode)
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief Shared multi-objective (Pareto) ranking utilities, used by every optimization algorithm that
 * offers a Pareto / multi-objective selection mode (the evolutionary algorithm and the sep-CMA evolution
 * strategy today, and any future NSGA-II-style algorithm). Factored here so the dominance test and the
 * NSGA-II ranking exist exactly once.
 */

/******************************************************************************/
/**
 * @brief Strict Pareto dominance: `a` dominates `b` iff `a` is no worse than `b` on @e every fitness
 * criterion and strictly better on @e at least one. Uses each criterion's transformed fitness and the
 * individual's maxMode (so it is correct for both minimisation and maximisation). Equal values on a
 * criterion count as neither worse nor better, so equal fitness vectors dominate neither way. A NaN
 * criterion is worse than every number and equal to another NaN (isBetter()): an individual with a
 * NaN where the other has a number cannot dominate it.
 *
 * @param a The candidate dominator
 * @param b The candidate dominated individual
 * @return true iff `a` strictly Pareto-dominates `b`
 */
inline bool
paretoDominates(const Gem::Geneva::Genome::GGenome &a, const Gem::Geneva::Genome::GGenome &b) {
    const std::size_t n_crit = a.numberOfResults();
    const maxMode m = a.settings().max_mode;

    bool strictly_better_somewhere = false;
    for(std::size_t c = 0; c < n_crit; ++c) {
        const double va = a.transformed_fitness(c);
        const double vb = b.transformed_fitness(c);
        // isBetter() is strict, so a tie leaves a criterion neutral: neither worse nor better
        if(isBetter(vb, va, m)) {
            return false; // a is worse on some criterion -> cannot dominate
        }
        if(isBetter(va, vb, m)) {
            strictly_better_somewhere = true; // a is strictly better here
        }
    }
    return strictly_better_somewhere;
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
        // The members sorted by criterion c
        std::vector<std::size_t> by_c(n);
        std::ranges::iota(by_c, 0);
        const auto val = [&](std::size_t i) { return members[i]->transformed_fitness(c); };
        std::ranges::sort(by_c, Gem::Common::ascendingNaNLast, val);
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
 * @brief Reduces a set of mutually non-dominated individuals to at most @p n_keep members by removing
 * the most crowded member (smallest crowdingDistances()), one at a time, and computing the distances
 * anew after each removal. The members at the ends of each criterion stay as long as @p n_keep leaves
 * room for them, and the others spread along the front. Of equally crowded members the first goes.
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @param n_keep The number of members that stay
 * @return The members that stay, in their order in @p members
 */
inline std::vector<const Gem::Geneva::Genome::GGenome *>
trimByCrowding(std::vector<const Gem::Geneva::Genome::GGenome *> members, std::size_t n_keep) {
    while(members.size() > n_keep) {
        const std::vector<double> crowd = crowdingDistances(members);
        members.erase(members.begin() + (std::ranges::min_element(crowd) - crowd.begin()));
    }
    return members;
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

/** @brief nonDominatedRank() step 1: fast non-dominated sort into best-first non-domination fronts. */
inline std::vector<std::vector<std::size_t>>
paretoFronts(const std::vector<const Gem::Geneva::Genome::GGenome *> &pop) {
    const std::size_t sz = pop.size();
    std::vector<std::vector<std::size_t>> dominated(sz); // who each individual dominates
    std::vector<std::size_t> dom_count(sz, 0);           // how many dominate each individual
    std::vector<std::vector<std::size_t>> fronts(1);

    for(std::size_t p = 0; p < sz; ++p) {
        for(std::size_t q = 0; q < sz; ++q) {
            if(p == q) {
                continue;
            }
            if(paretoDominates(*pop[p], *pop[q])) {
                dominated[p].push_back(q);
            }
            else if(paretoDominates(*pop[q], *pop[p])) {
                ++dom_count[p];
            }
        }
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

/** @brief nonDominatedRank() step 2: append one front's indices to @p order, by decreasing crowding
 *  distance (crowdingDistances(); its boundary points come first). */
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
    std::ranges::sort(local_order, std::ranges::greater{}, [&](std::size_t i) { return crowd[i]; });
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
 * maximized criterion through minOnly_transformed_fitness(), which turns it into a minimized one).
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
 * @brief The criteria of each member, all minimized (minOnly_transformed_fitness()).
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
            p[c] = minOnly_transformed_fitness(*member, c);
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
 * one of extent 1.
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
    while(lattice(h + 1) <= static_cast<double>(n_keep)) {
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
 * @brief The hypervolume that @p points[i] alone dominates, and the points whose own share may change
 * when it goes. The share is the volume of the box between the point and the reference minus the
 * hypervolume of the other points moved into that box (each criterion raised to at least the
 * point's). A moved point that another moved point weakly dominates adds nothing to that hypervolume
 * and is left out; the region its original shares with @p points[i] alone is empty then, so its own
 * share does not change when @p points[i] goes. The points left in are therefore the only ones whose
 * share can change.
 *
 * @param points The points, all minimized and below the reference
 * @param i The point whose share is computed
 * @param reference The reference point
 * @return The share of @p points[i] and the indices of the points whose share can change without it
 */
inline std::pair<double, std::vector<std::size_t>> exclusiveHypervolume(
    std::vector<std::vector<double>> const &points,
    std::size_t i,
    std::vector<double> const &reference
) {
    auto const &p = points[i];
    std::vector<std::vector<double>> moved;
    std::vector<std::size_t> others;
    for(std::size_t j = 0; j < points.size(); ++j) {
        if(j != i) {
            std::vector<double> q(p.size());
            for(std::size_t c = 0; c < p.size(); ++c) {
                q[c] = std::max(points[j][c], p[c]);
            }
            moved.push_back(std::move(q));
            others.push_back(j);
        }
    }
    std::vector<std::vector<double>> kept;
    std::vector<std::size_t> neighbours;
    for(std::size_t const k : weaklyNonDominated(moved)) {
        kept.push_back(std::move(moved[k]));
        neighbours.push_back(others[k]);
    }
    double box = 1.;
    for(std::size_t c = 0; c < p.size(); ++c) {
        box *= reference[c] - p[c];
    }
    return {box - hypervolume(std::move(kept), reference), std::move(neighbours)};
}
} /* namespace Detail */

namespace Detail {
/**
 * @brief trimByHypervolume() of members whose criteria are all finite numbers.
 *
 * @param members The members
 * @param points Their minimized criteria (minimizedCriteria())
 * @param n_keep The number of members that stay
 * @return The members that stay, in their order in @p members
 */
inline std::vector<const Gem::Geneva::Genome::GGenome *> trimFiniteByHypervolume(
    std::vector<const Gem::Geneva::Genome::GGenome *> members,
    std::vector<std::vector<double>> points,
    std::size_t n_keep
) {
    if(members.size() <= n_keep) {
        return members;
    }
    std::vector<double> const reference = trimReference(points, n_keep);
    std::vector<double> share(points.size());
    for(std::size_t i = 0; i < points.size(); ++i) {
        share[i] = exclusiveHypervolume(points, i, reference).first;
    }
    while(members.size() > n_keep) {
        auto const gone = static_cast<std::size_t>(std::ranges::min_element(share) - share.begin());
        std::vector<std::size_t> const neighbours =
            exclusiveHypervolume(points, gone, reference).second;
        auto const at = static_cast<std::ptrdiff_t>(gone);
        members.erase(members.begin() + at);
        points.erase(points.begin() + at);
        share.erase(share.begin() + at);
        for(std::size_t const j : neighbours) {
            std::size_t const now = j > gone ? j - 1 : j;
            share[now] = exclusiveHypervolume(points, now, reference).first;
        }
    }
    return members;
}

/**
 * @brief Trims a set whose criteria may not all be finite numbers: the members with a criterion of
 * +infinity (or NaN) go before every finite member, the members with -infinity (and neither of those)
 * stay before every finite member, and within each of these two groups the first goes first. The
 * finite members are trimmed by @p trim_finite, which sees only them, to the room the others leave.
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @param n_keep The number of members that stay at most
 * @param trim_finite Trims finite members: (members, their minimizedCriteria(), number kept) -> kept
 * @return The members that stay, in their order in @p members
 */
template <typename trim_type>
std::vector<const Gem::Geneva::Genome::GGenome *> trimNonFiniteApart(
    std::vector<const Gem::Geneva::Genome::GGenome *> members,
    std::size_t n_keep,
    trim_type const &trim_finite
) {
    using member_list = std::vector<const Gem::Geneva::Genome::GGenome *>;
    // Sorted into the members that go first, the finite ones, and those that stay first
    member_list worst;
    member_list finite;
    member_list best;
    std::vector<std::vector<double>> finite_points;
    for(auto const &[member, p] : std::views::zip(members, minimizedCriteria(members))) {
        if(std::ranges::any_of(p, [](double f) {
               return not(f <= std::numeric_limits<double>::max());
           })) {
            worst.push_back(member);
        }
        else if(std::ranges::contains(p, -std::numeric_limits<double>::infinity())) {
            best.push_back(member);
        }
        else {
            finite.push_back(member);
            finite_points.push_back(p);
        }
    }
    // The last ones of a group that does not fit entirely stay
    auto const last = [](member_list const &group, std::size_t n) {
        return member_list(
            group.end() - static_cast<std::ptrdiff_t>(std::min(n, group.size())),
            group.end()
        );
    };
    member_list kept = last(best, n_keep);
    std::size_t room = n_keep - kept.size();
    std::ranges::copy(
        trim_finite(std::move(finite), std::move(finite_points), room),
        std::back_inserter(kept)
    );
    room = n_keep - kept.size();
    std::ranges::copy(last(worst, room), std::back_inserter(kept));
    std::erase_if(members, [&kept](auto const *m) { return not std::ranges::contains(kept, m); });
    return members;
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Reduces a set of mutually non-dominated individuals to at most @p n_keep members by removing
 * the member whose exclusive share of the hypervolume is smallest, one at a time, and computing the
 * shares anew after each removal, as the selection of SMS-EMOA does (Beume, Naujoks, Emmerich,
 * "SMS-EMOA: Multiobjective selection based on dominated hypervolume", European Journal of Operational
 * Research 181(3), 2007). The reference point is fixed before the first removal (Detail::trimReference():
 * the worst value per criterion plus a margin that lets the ends of the front stay). Of members with
 * equal shares the first goes. Exact for every number of criteria (hypervolume()).
 *
 * A criterion that is not a finite number gives no defined share; the shares and the reference point
 * are computed from the finite members only, and the others are placed as Detail::trimNonFiniteApart()
 * says.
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
    return Detail::trimNonFiniteApart(std::move(members), n_keep, Detail::trimFiniteByHypervolume);
}

/******************************************************************************/
namespace Detail {
/**
 * @brief Pareto dominance of two vectors, all values minimized: @p a is nowhere larger than @p b and
 * somewhere smaller.
 *
 * @param a The candidate dominator
 * @param b The candidate dominated vector
 * @return true iff @p a dominates @p b
 */
template <typename T>
bool dominatesMinimized(std::vector<T> const &a, std::vector<T> const &b) {
    return std::ranges::equal(a, b, std::ranges::less_equal{}) && a != b;
}

/**
 * @brief The additive epsilon-dominance archive of Laumanns, Thiele, Deb and Zitzler ("Combining
 * convergence and diversity in evolutionary multiobjective optimization", Evolutionary Computation
 * 10(3), 2002) of the points, offered in their order. Each criterion is divided into @p n_boxes boxes
 * of width epsilon = extent / @p n_boxes between the points' lowest and highest value (the highest
 * value lies in the last box). A point enters if its box dominates the box of members, which go; or
 * if it dominates the member of its own box, which goes; or if no member's box is its own or
 * dominates its own. Each box thus holds at most one member, and no member's box dominates
 * another's.
 *
 * @param points The points, all minimized and finite
 * @param n_boxes The number of boxes per criterion (at least 1)
 * @return The indices of the members, ascending
 */
inline std::vector<std::size_t>
epsilonBoxArchive(std::vector<std::vector<double>> const &points, std::size_t n_boxes) {
    std::size_t const m = points.front().size();
    std::vector<double> lo(m);
    std::vector<double> hi(m);
    for(std::size_t c = 0; c < m; ++c) {
        auto const [l, h] = std::ranges::minmax(points | std::views::transform([c](auto const &p) {
                                                    return p[c];
                                                }));
        lo[c] = l;
        hi[c] = h;
    }
    auto const box = [&](std::vector<double> const &p) {
        std::vector<std::size_t> b(m, 0);
        for(std::size_t c = 0; c < m; ++c) {
            if(hi[c] > lo[c]) {
                auto const k = static_cast<double>(n_boxes);
                b[c] = std::min(
                    n_boxes - 1,
                    static_cast<std::size_t>((p[c] - lo[c]) / (hi[c] - lo[c]) * k)
                );
            }
        }
        return b;
    };

    std::vector<std::size_t> archive;
    std::vector<std::vector<std::size_t>> boxes;
    for(std::size_t i = 0; i < points.size(); ++i) {
        auto const b = box(points[i]);
        auto const same = std::ranges::find(boxes, b);
        if(std::ranges::any_of(boxes, [&b](auto const &held) {
               return dominatesMinimized(b, held);
           })) {
            for(std::size_t a = boxes.size(); a-- > 0;) {
                if(dominatesMinimized(b, boxes[a])) {
                    archive.erase(archive.begin() + static_cast<std::ptrdiff_t>(a));
                    boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(a));
                }
            }
        }
        else if(same != boxes.end()) {
            auto const a = static_cast<std::size_t>(same - boxes.begin());
            if(dominatesMinimized(points[i], points[archive[a]])) {
                archive[a] = i;
            }
            continue;
        }
        else if(std::ranges::any_of(boxes, [&b](auto const &held) {
                    return dominatesMinimized(held, b);
                })) {
            continue;
        }
        archive.push_back(i);
        boxes.push_back(b);
    }
    std::ranges::sort(archive);
    return archive;
}

/**
 * @brief trimByEpsilonBoxes() of members whose criteria are all finite numbers.
 *
 * @param members The members
 * @param points Their minimized criteria (minimizedCriteria())
 * @param n_keep The number of members that stay at most
 * @return The members that stay, in their order in @p members
 */
inline std::vector<const Gem::Geneva::Genome::GGenome *> trimFiniteByEpsilonBoxes(
    std::vector<const Gem::Geneva::Genome::GGenome *> members,
    std::vector<std::vector<double>> const &points,
    std::size_t n_keep
) {
    if(members.size() <= n_keep) {
        return members;
    }
    for(std::size_t n_boxes = n_keep; n_boxes > 0; --n_boxes) {
        std::vector<std::size_t> const archive = epsilonBoxArchive(points, n_boxes);
        if(archive.size() <= n_keep) {
            std::vector<const Gem::Geneva::Genome::GGenome *> kept;
            for(std::size_t const i : archive) {
                kept.push_back(members[i]);
            }
            return kept;
        }
    }
    return {};
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Reduces a set of mutually non-dominated individuals to at most @p n_keep members by the
 * additive epsilon-dominance archive (Detail::epsilonBoxArchive()), with the finest boxes at which it
 * fits: the number of boxes per criterion is the largest number up to @p n_keep at which the archive
 * holds at most @p n_keep members, and epsilon is the set's extent per criterion divided by it. So
 * epsilon follows the set and @p n_keep and is not a setting of its own; with one box per criterion
 * the archive holds one member, so a fitting number always exists. The members are offered in their
 * order, so a member keeps its box against a later one that does not dominate it. The ends of the
 * front are not kept as such: a member whose box another member's box dominates goes.
 *
 * A criterion that is not a finite number has no box; the boxes are computed from the finite members
 * only, and the others are placed as Detail::trimNonFiniteApart() says.
 *
 * @param members The set (non-owning pointers; all with the same number of results)
 * @param n_keep The number of members that stay at most
 * @return The members that stay, in their order in @p members
 */
inline std::vector<const Gem::Geneva::Genome::GGenome *>
trimByEpsilonBoxes(std::vector<const Gem::Geneva::Genome::GGenome *> members, std::size_t n_keep) {
    if(members.size() <= n_keep) {
        return members;
    }
    return Detail::trimNonFiniteApart(std::move(members), n_keep, Detail::trimFiniteByEpsilonBoxes);
}

/******************************************************************************/

} // namespace Gem::Geneva::OptimizationAlgorithms
