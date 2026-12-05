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

/**
 * @file GAdaptionFiles.hpp
 *
 * @brief The adaption configurations the tests take from the adaption files Geneva ships for its
 * individuals, so that the tests run with the shipped numbers.
 */

#pragma once

#include <memory>

#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"

namespace Gem::Tests {

/**
 * @brief The adaption configuration of a GLineFitIndividual genome, from its shipped adaption file
 * @param genome The genome
 * @return The configuration
 */
inline std::shared_ptr<Gem::Geneva::OptimizationAlgorithms::GAdaptionConfig>
lineFitAdaption(const Gem::Geneva::Genome::GGenome &genome) {
    return Gem::Geneva::OptimizationAlgorithms::GAdaptionRules(
               GENEVA_ADAPTION_DIR "/GLineFitIndividual.json"
    )
        .resolve(genome);
}

} // namespace Gem::Tests
