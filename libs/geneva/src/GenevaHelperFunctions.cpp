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
 * @brief Checks whether the first individual is better than the second.
 *
 * The comparison is done with the first (main) fitness criterion via minOnly_transformed_fitness().
 * Both items are checked to share the same maxMode.
 *
 * @param x_ptr The work item tested for being the better one
 * @param y_ptr The work item it is compared against
 * @return true if x_ptr is better than y_ptr, false otherwise
 */
bool isBetter(
    const std::shared_ptr<Genome::GGenome> &x_ptr,
    const std::shared_ptr<Genome::GGenome> &y_ptr
) {
    Gem::Common::checkThat(
        x_ptr->settings().max_mode == y_ptr->settings().max_mode,
        "Got different maxMode-settings: ",
        x_ptr->settings().max_mode,
        " / ",
        y_ptr->settings().max_mode
    );

    // We assume that both items have the same maxMode and simply compare the "minOnly-Fitness"
    return Gem::Common::isBetter(
        minOnly_transformed_fitness(*x_ptr),
        minOnly_transformed_fitness(*y_ptr),
        Gem::Common::sortOrder::LOWERISBETTER
    );
}

/******************************************************************************/
/**
 * @brief Checks whether the first individual is worse than the second.
 *
 * Strictly worse, i.e. isBetter() with the arguments swapped; the comparison uses the first (main)
 * fitness criterion, and both items are checked to share the same maxMode.
 *
 * @param x_ptr The work item tested for being the worse one
 * @param y_ptr The work item it is compared against
 * @return true if x_ptr is strictly worse than y_ptr, false otherwise (also for equal fitness)
 */
bool isWorse(
    const std::shared_ptr<Genome::GGenome> &x_ptr,
    const std::shared_ptr<Genome::GGenome> &y_ptr
) {
    return isBetter(y_ptr, x_ptr);
}

/******************************************************************************/
/**
 * @brief Checks whether the first value is better than the second for a given optimization direction.
 *
 * @param x The value tested for being the better one
 * @param y The value it is compared against
 * @param m The optimization direction (MAXIMIZE: larger is better; MINIMIZE: smaller is better)
 * @return true if x is better than y under the given maxMode, false otherwise (NaN is worse than
 *         every number; see Gem::Common::isBetter())
 */
bool isBetter(const double x, const double y, const maxMode m) {
    return Gem::Common::isBetter(
        x,
        y,
        maxMode::MAXIMIZE == m ? Gem::Common::sortOrder::HIGHERISBETTER
                               : Gem::Common::sortOrder::LOWERISBETTER
    );
}

/******************************************************************************/
/**
 * @brief Checks whether the first value is worse than the second for a given optimization direction.
 *
 * Strictly worse, i.e. isBetter() with the arguments swapped.
 *
 * @param x The value tested for being the worse one
 * @param y The value it is compared against
 * @param m The optimization direction (MAXIMIZE: larger is better; MINIMIZE: smaller is better)
 * @return true if x is strictly worse than y under the given maxMode, false otherwise (also for equal
 *         values; NaN is worse than every number and equal to another NaN)
 */
bool isWorse(const double x, const double y, const maxMode m) {
    return isBetter(y, x, m);
}

/******************************************************************************/

} /* namespace Gem::Geneva */
