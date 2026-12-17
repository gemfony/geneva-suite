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

#include "geneva/genome/GIndividualFile.hpp"

// Standard header files go here
#include <exception>
#include <ostream>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * The text of an individual: its serialization in the JSON codec, with its class.
 *
 * @param individual The individual
 * @return The text
 */
std::string individualText(const GGenome &individual) {
    return individual.toString(Gem::Common::SerializationMode::JSON);
}

/******************************************************************************/
/**
 * Reads an individual from the text individualText() writes.
 *
 * @param text The text
 * @param source Where the text comes from, for the messages
 * @return The individual, of the class the text names
 * @throws GException if the text cannot be read (also a class this program does not know) or holds
 *         no individual
 */
std::shared_ptr<GGenome> individualFromText(const std::string &text, const std::string &source) {
    std::shared_ptr<GGenome> individual;
    try {
        individual =
            Gem::Common::sharedPtrFromString<GGenome>(text, Gem::Common::SerializationMode::JSON);
    }
    catch(...) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The individual of " << source << " cannot be read: "
            << Gem::Common::describeException(std::current_exception()) << '\n'
        );
    }
    Gem::Common::checkThat(individual != nullptr, source, " holds no individual");
    return individual;
}

/******************************************************************************/
/**
 * Writes an individual to a file; an existing file is replaced as a whole.
 *
 * @param file The file
 * @param individual The individual
 */
void writeIndividualFile(const std::filesystem::path &file, const GGenome &individual) {
    Gem::Common::replaceFileAtomically(
        file,
        [&individual](std::ostream &os) { os << individualText(individual); },
        "writeIndividualFile()"
    );
}

/******************************************************************************/
/**
 * Reads the individual of a file written by writeIndividualFile().
 *
 * @param file The file
 * @return The individual
 * @throws GException if the file cannot be read or holds no individual
 */
std::shared_ptr<GGenome> readIndividualFile(const std::filesystem::path &file) {
    return individualFromText(Gem::Common::loadTextDataFromFile(file), "the file " + file.string());
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
