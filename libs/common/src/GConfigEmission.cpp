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

#include "common/GConfigEmission.hpp"

// Standard library headers used directly in this translation unit
#include <cstdlib>
#include <string_view>

// Other Geneva headers whose symbols are used directly
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief Reports whether a switch appears in the command line, as a whole argument.
 *
 * @param argc The argument count as passed to main()
 * @param argv The argument vector as passed to main()
 * @param flag The switch, with its leading dashes (e.g. CONFIG_EMISSION_FLAG)
 * @return true if one of the arguments after the program name is @p flag, false otherwise
 */
bool commandLineHasFlag(int argc, char *const *argv, std::string_view flag) {
    for(int i = 1; i < argc; ++i) {
        if(std::string_view(argv[i]) == flag) {
            return true;
        }
    }
    return false;
}

/******************************************************************************/
/**
 * @brief Reports whether the configuration-emission switch appears in the command line.
 *
 * @param argc The argument count as passed to main()
 * @param argv The argument vector as passed to main()
 * @return true if the configuration-emission switch is present, false otherwise
 */
bool configEmissionRequested(int argc, char *const *argv) {
    return commandLineHasFlag(argc, argv, CONFIG_EMISSION_FLAG);
}

/******************************************************************************/
/**
 * @brief Enters configuration-emission mode by enabling GParserBuilder update-in-place globally.
 *
 * When the environment variable named by CONFIG_REFERENCE_ENV is set, the emitted configs are additionally
 * made byte-stable (the header's creation timestamp is suppressed). This is how the config-reference build
 * target generates the single, version-controlled reference tree without a churning timestamp; ordinary
 * --update_configs runs (which materialize into the build/install tree, not source) keep the timestamp.
 */
void beginConfigEmission() {
    GParserBuilder::setUpdateInPlace(true);
    // getenv during single-threaded startup; CONFIG_REFERENCE_ENV views a string literal, so data()
    // is NUL-terminated.
    // NOLINTNEXTLINE(concurrency-mt-unsafe,bugprone-suspicious-stringview-data-usage)
    if(std::getenv(CONFIG_REFERENCE_ENV.data()) != nullptr) {
        GParserBuilder::setEmitTimestamp(false);
    }
}

/******************************************************************************/
/**
 * @brief Concludes a configuration-emission run: logs completion. The caller ends the run.
 */
void finishConfigEmission() {
    GEM_LOGGER << "Configuration emission complete; configuration files were refreshed in place."
               << '\n'
               << GEM_LOGGING;
}

/******************************************************************************/

} /* namespace Gem::Common */
