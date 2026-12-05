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

#include "geneva/interface/GRateableI.hpp"
#include <cstddef>
#include <vector>

namespace Gem::Geneva::Interface {

/******************************************************************************/
/**
 * @brief The stored raw and transformed fitness of an evaluation criterion
 *
 * @param criterion The index of the criterion (0: the main criterion)
 * @return The fitness of the criterion
 */
Fitness GRateableI::fitness(std::size_t criterion) const {
    return {.raw = rawFitness_(criterion), .transformed = transformedFitness_(criterion)};
}

/******************************************************************************/
/**
 * @brief The stored raw fitness of an evaluation criterion
 *
 * @param criterion The index of the criterion (0: the main criterion)
 * @return The stored raw fitness of the criterion
 */
double GRateableI::rawFitness(std::size_t criterion) const {
    return rawFitness_(criterion);
}

/******************************************************************************/
/**
 * @brief The stored transformed fitness of an evaluation criterion
 *
 * @param criterion The index of the criterion (0: the main criterion)
 * @return The stored transformed fitness of the criterion
 */
double GRateableI::transformedFitness(std::size_t criterion) const {
    return transformedFitness_(criterion);
}

/******************************************************************************/
/**
 * @brief Returns all raw fitness results in a std::vector
 *
 * @return A std::vector holding all stored raw fitness results
 */
std::vector<double> GRateableI::rawFitnesses() const {
    return rawFitnesses_();
}

/******************************************************************************/
/**
 * @brief Returns all transformed fitness results in a std::vector
 *
 * @return A std::vector holding all stored transformed fitness results
 */
std::vector<double> GRateableI::transformedFitnesses() const {
    return transformedFitnesses_();
}

/******************************************************************************/

} /* namespace Gem::Geneva::Interface */
