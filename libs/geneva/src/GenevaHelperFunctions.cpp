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
#include <cstddef>
#include <limits>
#include <memory>
#include <tuple>
#include <vector>

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief Returns a fitness value transformed so the optimizer always "sees" a minimization problem.
 *
 * Optimization algorithms should only use this function to retrieve the fitness of individuals.
 * For minimization the raw transformed fitness is returned unchanged; for maximization it is negated
 * (with the numeric extremes swapped so the largest/smallest representable doubles remain finite).
 *
 * @param item The work item whose fitness should be retrieved
 * @param id The id of the fitness criterion (individuals may have more than one)
 * @return The fitness expressed as a quantity to be minimized
 */
double minOnly_transformed_fitness(
    const Genome::GGenome &item,
    const std::size_t id // NOLINT(misc-unused-parameters)
) {
    const double f = item.transformed_fitness(id); // NOLINT(cppcoreguidelines-init-variables)
    const maxMode m = item.settings().max_mode;    // NOLINT(cppcoreguidelines-init-variables)

    if(maxMode::MINIMIZE == m) {
        return f;
    }
    // MAXIMIZE
    // Negation will transform maximization problems into minimization problems
    if(std::numeric_limits<double>::max() == f) {
        return std::numeric_limits<double>::lowest();
    }
    if(std::numeric_limits<double>::lowest() == f) {
        return std::numeric_limits<double>::max();
    }
    return -f;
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
bool isStrictlyBetter(const double x, const double y, const maxMode m) {
    return Gem::Common::isStrictlyBetter(
        x,
        y,
        maxMode::MAXIMIZE == m ? Gem::Common::sortOrder::HIGHERISBETTER
                               : Gem::Common::sortOrder::LOWERISBETTER
    );
}

/**
 * @brief Checks whether the first value is strictly worse than the second for an optimization direction.
 * @param x The value tested for being the worse one
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return isStrictlyBetter(y, x, m)
 */
bool isStrictlyWorse(const double x, const double y, const maxMode m) {
    return isStrictlyBetter(y, x, m);
}

/**
 * @brief Checks whether the first value is better than or equal to the second for a direction.
 * @param x The value tested for being at least as good
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return not isStrictlyBetter(y, x, m)
 */
bool isBetterOrEqual(const double x, const double y, const maxMode m) {
    return not isStrictlyBetter(y, x, m);
}

/**
 * @brief Checks whether the first value is worse than or equal to the second for a direction.
 * @param x The value tested for being at most as good
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return not isStrictlyBetter(x, y, m)
 */
bool isWorseOrEqual(const double x, const double y, const maxMode m) {
    return not isStrictlyBetter(x, y, m);
}

/******************************************************************************/
/**
 * @brief Checks whether the first individual is strictly better than the second.
 *
 * The comparison uses the first (main) fitness criterion via minOnly_transformed_fitness(), so a
 * larger fitness is better under MAXIMIZE. Both items are checked to share the same maxMode.
 *
 * @param x The individual tested for being the better one
 * @param y The individual it is compared against
 * @return true if x is strictly better than y (NaN is worse than every number and equal to NaN)
 */
bool isStrictlyBetter(const Genome::GGenome &x, const Genome::GGenome &y) {
    Gem::Common::checkThat(
        x.settings().max_mode == y.settings().max_mode,
        "Got different maxMode-settings: ",
        x.settings().max_mode,
        " / ",
        y.settings().max_mode
    );
    return Gem::Common::isStrictlyBetter(
        minOnly_transformed_fitness(x),
        minOnly_transformed_fitness(y),
        Gem::Common::sortOrder::LOWERISBETTER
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
/**
 * @brief Checks whether the first individual is strictly better than the second (main fitness).
 *
 * @param x_ptr The work item tested for being the better one
 * @param y_ptr The work item it is compared against
 * @return isStrictlyBetter(*x_ptr, *y_ptr)
 */
bool isBetter(
    const std::shared_ptr<Genome::GGenome> &x_ptr,
    const std::shared_ptr<Genome::GGenome> &y_ptr
) {
    return isStrictlyBetter(*x_ptr, *y_ptr);
}

/******************************************************************************/
/**
 * @brief Checks whether the first individual is strictly worse than the second (main fitness).
 *
 * @param x_ptr The work item tested for being the worse one
 * @param y_ptr The work item it is compared against
 * @return isStrictlyWorse(*x_ptr, *y_ptr)
 */
bool isWorse(
    const std::shared_ptr<Genome::GGenome> &x_ptr,
    const std::shared_ptr<Genome::GGenome> &y_ptr
) {
    return isStrictlyWorse(*x_ptr, *y_ptr);
}

/******************************************************************************/
/**
 * @brief Checks whether the first value is strictly better than the second for a direction.
 *
 * @param x The value tested for being the better one
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return isStrictlyBetter(x, y, m)
 */
bool isBetter(const double x, const double y, const maxMode m) {
    return isStrictlyBetter(x, y, m);
}

/******************************************************************************/
/**
 * @brief Checks whether the first value is strictly worse than the second for a direction.
 *
 * @param x The value tested for being the worse one
 * @param y The value it is compared against
 * @param m The optimization direction
 * @return isStrictlyWorse(x, y, m)
 */
bool isWorse(const double x, const double y, const maxMode m) {
    return isStrictlyWorse(x, y, m);
}

/******************************************************************************/

} /* namespace Gem::Geneva */
