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

// Standard header files go here
#include <filesystem>
#include <memory>
#include <string>

// Geneva header files go here
#include "geneva/genome/GGenome.hpp"

/******************************************************************************/
/**
 * @file
 * An individual as a text that another program reads: one Geneva program hands an individual to
 * another one, which starts its run from it and hands back its best (GOptimizer's options
 * --start_individual and --best_individual). The text is the individual's serialization in the JSON
 * codec of Weft, with its class, so the reading program needs that class registered (linked in or
 * loaded from a module).
 */

namespace Gem::Geneva::Genome {

/******************************************************************************/
/** @brief The text of an individual, with its class */
[[nodiscard]] std::string individualText(const GGenome &individual);

/** @brief Reads an individual from the text individualText() writes */
[[nodiscard]] std::shared_ptr<GGenome>
individualFromText(const std::string &text, const std::string &source);

/**
 * @brief Writes an individual to a file as individualText() writes it; an existing file is
 * replaced as a whole, so a reader sees the old file or the new one, never a part of the new one
 */
void writeIndividualFile(const std::filesystem::path &file, const GGenome &individual);

/** @brief Reads the individual of a file written by writeIndividualFile() */
[[nodiscard]] std::shared_ptr<GGenome> readIndividualFile(const std::filesystem::path &file);

/**
 * @brief Refuses an individual that another program handed over when it is not of the class and
 * the layout (the parameters, their types, groups and bounds) of the individuals it is to join
 */
void checkIndividualFits(
    const GGenome &individual,
    const GGenome &reference,
    const std::string &what
);

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
