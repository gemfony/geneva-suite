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
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>

// Geneva header files go here
#include "common/GCommonEnums.hpp"     // SerializationMode
#include "common/GSettings.hpp"        // setting()
#include "courtier/GCourtierEnums.hpp" // the consumer defaults

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The configuration of the thread-pool consumer GStdThreadConsumerT (mnemonic "threads").
 *
 * A plain aggregate, to be copied freely. It includes no network library, so a program can name the
 * consumer by its configuration without seeing the consumer's header.
 */
struct GStdThreadConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "threads";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GStdThreadConsumer.json";

    /// The number of worker threads; 0: as many as the hardware threads assigned to the process
    unsigned int n_threads = 0;

    /**
     * @brief The keys of the file and the command-line options, in the order of the help text;
     * their defaults are the members' (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GStdThreadConsumerConfig;
        return std::make_tuple(
            setting(
                "n_threads",
                &config_type::n_threads,
                "The number of worker threads (0: the hardware threads of the process)"
            )
                .formerly("nThreads")
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
