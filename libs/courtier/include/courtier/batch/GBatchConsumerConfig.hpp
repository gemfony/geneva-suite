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

// Standard headers
#include <string>
#include <tuple>

// Geneva headers
#include "common/GSettings.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * The batch consumer's configuration (BATCH_CONSUMER_CONFIG_FILE): which evaluation backend
 * evaluates the batches. Each backend reads its own settings from a file of its own.
 */
struct GBatchConsumerConfig {
    std::string backend = "cuda"; ///< The name of the evaluation backend in the backend registry

    /**
     * @brief The keys of the configuration file, read with Gem::Common::readSettings() (which
     * writes the file with the current values as its defaults if it is absent)
     * @return The description (common/GSettings.hpp)
     */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(setting(
            "backend",
            &GBatchConsumerConfig::backend,
            "The evaluation backend of each batch, by its registered name: cuda (in a build with "
            "CUDA), program (an external program evaluates the batch), or a backend the program "
            "registers"
        ));
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
