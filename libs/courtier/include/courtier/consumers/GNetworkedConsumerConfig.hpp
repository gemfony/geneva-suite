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

// Standard headers
#include <cstdint>
#include <tuple>

// Geneva headers
#include "common/GChecks.hpp"
#include "common/GSettings.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The settings every networked consumer has besides those of its transport: how many late
 * returns it keeps for a submitter whose policy keeps them (GSubmissionPolicy::keep_late_returns),
 * and for how long. It is the base of the configuration struct of each networked consumer
 * family (websocket, MQTT, MPI), whose description joins these keys, so they stand in that family's
 * configuration file and are options of its command line. Each consumer applies them when it is
 * built (GNetworkedConsumerT::applyNetworkedConfig()).
 *
 * A networked consumer sets no time limit of its own: when an item is overdue, how many copies of it
 * go out and when a batch may close is the submitter's policy (GSubmissionPolicy), measured against
 * the return times the consumer sees (see GNetworkedConsumerT).
 */
struct GNetworkedConsumerConfig {
    /// The number of its own batches a late return is kept for its submitter before it is dropped
    std::uint64_t late_return_max_age = 2;
    /**
     * The capacity of a submitter's store of late returns, as a multiple of its largest batch (0:
     * no late return is kept)
     */
    double late_return_capacity_factor = 2.0;

    /** @brief Refuses a negative capacity factor */
    void check() const {
        Gem::Common::checkThat(
            late_return_capacity_factor >= 0.,
            "The late-return capacity factor ",
            late_return_capacity_factor,
            " is negative (late_return_capacity_factor)"
        );
    }

    /** @brief The keys of the file (Gem::Common::GSettings.hpp) @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GNetworkedConsumerConfig;
        return std::make_tuple(
            setting(
                "late_return_max_age",
                &config_type::late_return_max_age,
                "In batches of its submitter: how long a result that came back after its batch "
                "had closed is kept for the algorithm before it is dropped"
            )
                .hidden(),
            setting(
                "late_return_capacity_factor",
                &config_type::late_return_capacity_factor,
                "0: no late return is kept. How many late returns are kept at most for an "
                "algorithm, as a multiple of its largest batch"
            )
                .hidden()
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
