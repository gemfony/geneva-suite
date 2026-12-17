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
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>

// Geneva header files go here
#include "common/GCommonEnums.hpp" // SerializationMode
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"        // setting()
#include "courtier/GCourtierEnums.hpp" // CLIENT_FIRST_CONTACT_LIMIT
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"

// No MPI header: a program can fill the configuration of the MPI consumer without seeing MPI (the
// consumer itself is in courtier/consumers/GMPIConsumerT.hpp).

namespace Gem::Courtier::Consumers {

/******************************************************************************/
/**
 * The configuration of the MPI consumer GMPIConsumerT and of its client GMPIConsumerWorkerNodeT
 * (mnemonic "mpi"). Server and client are built from the same struct; each member says which side
 * reads it. A plain aggregate, to be copied freely; it can be written with designated
 * initializers. Its keys and options are named as those of GWebsocketConsumerConfig.
 */
struct MPIConsumerConfig : GNetworkedConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "mpi";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GMPIConsumer.json";

    /// Both: the serialization of the messages between the submitter and its clients
    Gem::Common::SerializationMode serialization_mode{Gem::Common::SerializationMode::BINARY};
    /**
     * Server: the number of threads the sessions run on (they encode and decode the messages);
     * 0: as many as the hardware threads assigned to the process. The poll that receives for every
     * session runs on a thread of its own besides them.
     */
    std::uint32_t n_threads{2};
    /**
     * Server: the keep-alive interval in seconds (0: off). Every rank is sent a sign of life that
     * often; a rank not heard from for more than twice that long is lost, and the job is ended
     * where MPI would be finalized. The clients take it from the HELLO.
     */
    Gem::Common::GHmsDuration ping_interval{CONSUMER_PING_INTERVAL};
    /**
     * Client: n, how many work items it holds at once -- the one(s) being evaluated and those
     * fetched ahead, so that the transfer of the next item overlaps the evaluation of the
     * current one (1: it asks for the next item when it returns the current one). How many items
     * it evaluates at the same time is client_parallel_evaluations.
     */
    std::size_t client_prefetch_depth = 2;
    /**
     * Client: m, how many of the items it holds (client_prefetch_depth) it evaluates at the same
     * time; 1 by default; from 1 to client_prefetch_depth
     */
    std::size_t client_parallel_evaluations = 1;
    /**
     * Client: seconds it waits for the submitter's greeting before it gives up (0: for as long
     * as it runs)
     */
    Gem::Common::GHmsDuration client_first_contact_limit{CLIENT_FIRST_CONTACT_LIMIT};
    /**
     * Client: how long it waits for its running evaluations once the submitter has announced the
     * end of the run; then it asks its external programs to stop and ends its process if an
     * evaluation still runs (0: it waits without end)
     */
    Gem::Common::GHmsDuration client_end_grace{CLIENT_END_GRACE};

    /**
     * @brief The keys of the file and the command-line options, in the order of the help text;
     * their defaults are the members' (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = MPIConsumerConfig;
        return std::tuple_cat(
            std::make_tuple(
                setting(
                    "n_threads",
                    &config_type::n_threads,
                    "The number of threads the submitter's sessions run on (0: as many as the "
                    "hardware threads assigned to the process); one more thread polls for every "
                    "client"
                )
                    .formerly("nThreads"),
                setting(
                    "prefetch_depth",
                    &config_type::client_prefetch_depth,
                    "n: how many work items a client holds at once -- the one(s) being evaluated "
                    "and the next one, fetched while the current one is evaluated (1: none is "
                    "fetched ahead; how many it evaluates at once: --parallel_evaluations). 2 by "
                    "default for MPI. Waiting requests are served oldest first, whether their "
                    "client evaluates or not: when fewer items become available than requests "
                    "wait (between iterations, say), one sent while evaluating may get an item "
                    "before a newer one of an idle client"
                )
                    .formerly("clientPrefetchDepth"),
                setting(
                    "serialization_mode",
                    &config_type::serialization_mode,
                    "The serialization of the items"
                ),
                setting(
                    "parallel_evaluations",
                    &config_type::client_parallel_evaluations,
                    "m: how many of the items a client holds (--prefetch_depth) it evaluates at "
                    "the "
                    "same time; from 1 to the prefetch depth"
                ),
                setting(
                    "ping_interval",
                    &config_type::ping_interval,
                    "0: off. Keep-alive of the submitter: every rank is sent a sign of life this "
                    "often; a rank not heard from for more than twice that time is lost, and the "
                    "job is ended when the run is over. The clients take it from the submitter"
                ),
                setting(
                    "first_contact_limit",
                    &config_type::client_first_contact_limit,
                    "0: for as long as it runs. How long a client waits for the submitter's "
                    "greeting before it gives up"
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

} /* namespace Gem::Courtier::Consumers */
