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

#include "geneva/GenevaHelperFunctions.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include <cmath>
#include <cstddef>
#include <limits>
#include <tuple>
#include <vector>

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief Returns a fitness value transformed so the optimizer always "sees" a minimization problem.
 *
 * Optimization algorithms should only use this function to retrieve the fitness of individuals.
 * For minimization the raw transformed fitness is returned unchanged; for maximization it is negated
 * (negation maps the largest and the smallest finite double onto each other).
 *
 * @param item The work item whose fitness should be retrieved
 * @param id The id of the fitness criterion (individuals may have more than one)
 * @return The fitness expressed as a quantity to be minimized
 */
double minOnlyTransformedFitness(const Genome::GGenome &item, const std::size_t id) {
    const double f = item.transformedFitness(id);
    return MaxMode::MINIMIZE == item.settings().max_mode ? f : -f;
}

/******************************************************************************/
/**
 * @brief The limits of the floating-point parameters in the normalized internal coordinate. A bounded
 * parameter lies in [-0.5, 0.5), so its largest value is the one below 0.5 in the type of the
 * parameter: the double below 0.5 would be rounded to 0.5 in a float parameter and folded back.
 *
 * @param individual The individual whose parameters are meant
 * @param am The activity mode that selects the parameters
 * @return One entry per parameter, the double-typed ones first
 */
std::vector<Genome::Bounds<double>>
internalFpLimits(const Genome::GGenome &individual, const ActivityMode am) {
    constexpr double INF = std::numeric_limits<double>::infinity();
    const std::size_t n_double = individual.countParameters<double>(am);
    std::vector<Genome::Bounds<double>> limits;
    for(const auto &bounds : individual.fpBounds(am)) {
        const double below_half = limits.size() < n_double
                                    ? std::nextafter(0.5, 0.)
                                    : static_cast<double>(std::nextafter(0.5F, 0.F));
        limits.push_back(
            bounds ? Genome::Bounds<double>{.lower = -0.5, .upper = below_half}
                   : Genome::Bounds<double>{.lower = -INF, .upper = INF}
        );
    }
    return limits;
}

/******************************************************************************/
/**
 * @brief Checks whether the first value is strictly better than the second for an optimization direction.
 *
 * @param x The value tested for being the better one
 * @param y The value it is compared against
 * @param m The optimization direction (MAXIMIZE: larger is better; MINIMIZE: smaller is better)
 * @return true if x is strictly better than y under m (NaN is worse than every number and equal to
 *         another NaN; see Gem::Common::isStrictlyBetter())
 */
bool isStrictlyBetter(const double x, const double y, const MaxMode m) {
    return Gem::Common::isStrictlyBetter(
        x,
        y,
        MaxMode::MAXIMIZE == m ? Gem::Common::SortOrder::HIGHER_IS_BETTER
                               : Gem::Common::SortOrder::LOWER_IS_BETTER
    );
}

/**
 * @brief Checks whether the first value is strictly worse than the second for an optimization direction.
 * @param x The value tested for being the worse one
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return isStrictlyBetter(y, x, m)
 */
bool isStrictlyWorse(const double x, const double y, const MaxMode m) {
    return isStrictlyBetter(y, x, m);
}

/**
 * @brief Checks whether the first value is better than or equal to the second for a direction.
 * @param x The value tested for being at least as good
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return not isStrictlyBetter(y, x, m)
 */
bool isBetterOrEqual(const double x, const double y, const MaxMode m) {
    return not isStrictlyBetter(y, x, m);
}

/**
 * @brief Checks whether the first value is worse than or equal to the second for a direction.
 * @param x The value tested for being at most as good
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return not isStrictlyBetter(x, y, m)
 */
bool isWorseOrEqual(const double x, const double y, const MaxMode m) {
    return not isStrictlyBetter(x, y, m);
}

/******************************************************************************/
/**
 * @brief Checks whether the first individual is strictly better than the second.
 *
 * The comparison uses the first (main) fitness criterion via minOnlyTransformedFitness(), so a
 * larger fitness is better under MAXIMIZE. Both items are checked to share the same MaxMode.
 *
 * @param x The individual tested for being the better one
 * @param y The individual it is compared against
 * @return true if x is strictly better than y (NaN is worse than every number and equal to NaN)
 */
bool isStrictlyBetter(const Genome::GGenome &x, const Genome::GGenome &y) {
    Gem::Common::checkThat(
        x.settings().max_mode == y.settings().max_mode,
        "Got different MaxMode-settings: ",
        x.settings().max_mode,
        " / ",
        y.settings().max_mode
    );
    return Gem::Common::isStrictlyBetter(
        minOnlyTransformedFitness(x),
        minOnlyTransformedFitness(y),
        Gem::Common::SortOrder::LOWER_IS_BETTER
    );
}

/**
 * @brief Checks whether the first individual is strictly worse than the second.
 * @param x The individual tested for being the worse one
 * @param y The individual it is compared against
 * @return isStrictlyBetter(y, x)
 */
bool isStrictlyWorse(const Genome::GGenome &x, const Genome::GGenome &y) {
    return isStrictlyBetter(y, x);
}

/**
 * @brief Checks whether the first individual is better than or equal to the second.
 * @param x The individual tested for being at least as good
 * @param y The individual it is compared against
 * @return not isStrictlyBetter(y, x)
 */
bool isBetterOrEqual(const Genome::GGenome &x, const Genome::GGenome &y) {
    return not isStrictlyBetter(y, x);
}

/**
 * @brief Checks whether the first individual is worse than or equal to the second.
 * @param x The individual tested for being at most as good
 * @param y The individual it is compared against
 * @return not isStrictlyBetter(x, y)
 */
bool isWorseOrEqual(const Genome::GGenome &x, const Genome::GGenome &y) {
    return not isStrictlyBetter(x, y);
}

/******************************************************************************/

} /* namespace Gem::Geneva */
