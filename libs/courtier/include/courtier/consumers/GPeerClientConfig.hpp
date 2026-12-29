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
#include <cstddef>
#include <tuple>

// Geneva headers
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"
#include "courtier/GCourtierEnums.hpp" // CLIENT_FIRST_CONTACT_LIMIT, CLIENT_END_GRACE
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The settings of a client that every networked consumer family has (websocket, MQTT,
 * MPI), stated and described once: the base of each family's configuration struct, whose
 * description joins these keys (keys()), after those of the family and before those of every
 * networked consumer (GNetworkedConsumerConfig). The server does not read them.
 * @tparam PREFETCH_DEPTH The default of client_prefetch_depth (the MPI client fetches one item
 *         ahead by default)
 */
template <std::size_t PREFETCH_DEPTH>
struct PeerClientConfig : GNetworkedConsumerConfig {
    /**
     * Client: n, how many work items it holds at once -- the one(s) being evaluated and those
     * fetched ahead, so that the transfer of the next item overlaps the evaluation of the
     * current one (1: it asks for the next item when it returns the current one). How many it
     * evaluates at the same time is client_parallel_evaluations.
     */
    std::size_t client_prefetch_depth = PREFETCH_DEPTH;
    /**
     * Client: m, how many of the items it holds (client_prefetch_depth) it evaluates at the same
     * time; from 1 to client_prefetch_depth
     */
    std::size_t client_parallel_evaluations = 1;
    /**
     * Client: how long it tries to reach its server -- until the server's greeting -- before it
     * gives up (0: for as long as it runs)
     */
    Gem::Common::GHmsDuration client_first_contact_limit{CLIENT_FIRST_CONTACT_LIMIT};
    /**
     * Client: how long it waits for its running evaluations once it knows that the run is over;
     * then it asks its external programs to stop and ends its process if an evaluation still runs
     * (0: it waits without end)
     */
    Gem::Common::GHmsDuration client_end_grace{CLIENT_END_GRACE};

    /**
     * @brief The keys of the client's settings, then those of every networked consumer
     * (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = PeerClientConfig;
        return std::tuple_cat(
            std::make_tuple(
                setting(
                    "prefetch_depth",
                    &config_type::client_prefetch_depth,
                    "n: how many work items a client holds at once -- the one(s) being evaluated "
                    "and those fetched ahead, so that the transfer of the next item overlaps the "
                    "evaluation of the current one; 1 fetches nothing ahead (how many it evaluates "
                    "at once: "
                    "--parallel_evaluations)"
                )
                    .formerly("clientPrefetchDepth"),
                setting(
                    "parallel_evaluations",
                    &config_type::client_parallel_evaluations,
                    "m: how many of the items a client holds (--prefetch_depth) it evaluates at "
                    "the same time; from 1 to the prefetch depth"
                ),
                setting(
                    "first_contact_limit",
                    &config_type::client_first_contact_limit,
                    "0: for as long as it runs. How long a client tries to reach its server -- "
                    "until the server's greeting -- before it gives up"
                ),
                setting(
                    "client_end_grace",
                    &config_type::client_end_grace,
                    "0: without end. How long a client waits for its running evaluations once the "
                    "run is over; then it asks its external programs to stop and ends if an "
                    "evaluation still runs"
                )
            ),
            GNetworkedConsumerConfig::keys()
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
