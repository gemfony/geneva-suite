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
#include "common/GCommonEnums.hpp" // serializationMode
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"        // setting()
#include "courtier/GCourtierEnums.hpp" // GCLIENTFIRSTCONTACTLIMIT, GMPICONSUMERSESSIONTHREADS

// No MPI header: a program can fill the configuration of the MPI consumer without seeing MPI (the
// consumer itself is in courtier/consumers/GMPIConsumerT.hpp).

namespace Gem::Courtier::Consumers {

/******************************************************************************/
/**
 * The configuration of the MPI consumer GMPIConsumerT and of its client GMPIConsumerWorkerNodeT
 * (mnemonic "mpi"). Server and client are built from the same struct; each member says which side
 * reads it. A plain aggregate, to be copied freely; it can be written with designated
 * initializers.
 */
struct MPIConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "mpi";

    // NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
    /// Both: the serialization of the messages between the submitter and its clients
    Gem::Common::serializationMode serializationMode{Gem::Common::serializationMode::GEM_BINARY};
    /**
     * Server: the number of threads the sessions run on (they encode and decode the messages);
     * 0: as many as the hardware threads assigned to the process. The poll that receives for every
     * session runs on a thread of its own besides them.
     */
    std::uint32_t nHandlerThreads{GMPICONSUMERSESSIONTHREADS};
    /**
     * Server: the keep-alive interval in seconds (0: off). Every rank is sent a sign of life that
     * often; a rank not heard from for more than twice that long is lost, and the job is ended
     * where MPI would be finalized. The clients take it from the HELLO.
     */
    Gem::Common::GHmsDuration pingInterval{GBEASTCONSUMERPINGINTERVAL};
    /**
     * Client: n, how many work items it holds at once -- the one(s) being evaluated and those
     * fetched ahead, so that the transfer of the next item overlaps the evaluation of the
     * current one (1: it asks for the next item when it returns the current one). How many items
     * it evaluates at the same time is clientParallelEvaluations.
     */
    std::size_t clientPrefetchDepth = 2;
    /**
     * Client: m, how many of the items it holds (clientPrefetchDepth) it evaluates at the same
     * time; 1 by default; from 1 to clientPrefetchDepth
     */
    std::size_t clientParallelEvaluations = 1;
    /**
     * Client: seconds it waits for the submitter's greeting before it gives up (0: for as long
     * as it runs)
     */
    Gem::Common::GHmsDuration clientFirstContactLimit{GCLIENTFIRSTCONTACTLIMIT};
    // NOLINTEND(readability-identifier-naming)

    /**
     * @brief The command-line options, in the order of the help text; their defaults are the
     * members' unless an entry names its own (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = MPIConsumerConfig;
        return std::make_tuple(
            setting(
                "mpi_n_handler_threads",
                &config_type::nHandlerThreads,
                "[mpi] The number of threads the submitter's sessions run on (0 == as many as the "
                "hardware threads assigned to the process); one more thread polls for every client"
            ),
            setting(
                "mpi_prefetch_depth",
                &config_type::clientPrefetchDepth,
                "[mpi] n: how many work items a client holds at once -- the one(s) being "
                "evaluated and the next one, fetched while the current one is evaluated (1: "
                "none is fetched ahead; how many it evaluates at once: "
                "--mpi_parallel_evaluations). 2 by default, unlike --beast_prefetch_depth. "
                "Waiting requests are served oldest first, whether their client evaluates or "
                "not: when fewer items become available than requests wait (between "
                "iterations, say), one sent while evaluating may get an item before a newer "
                "one of an idle client"
            ),
            setting(
                "mpi_serialization_mode",
                &config_type::serializationMode,
                "[mpi] The serialization of the items"
            )
                .hidden(),
            setting(
                "mpi_parallel_evaluations",
                &config_type::clientParallelEvaluations,
                "[mpi] m: how many of the items a client holds (--mpi_prefetch_depth) it "
                "evaluates at the same time; from 1 to the prefetch depth"
            )
                .hidden(),
            setting(
                "mpi_ping_interval",
                &config_type::pingInterval,
                "[mpi] Keep-alive of the submitter: every rank is sent a sign of life this "
                "often (hh:mm:ss, mm:ss or seconds); a rank not heard from for more than twice "
                "that time is "
                "lost, and the job is ended when the run is over (0 == off). The clients take "
                "it from the submitter"
            )
                .hidden(),
            setting(
                "mpi_first_contact_limit",
                &config_type::clientFirstContactLimit,
                "[mpi] How long a client waits for the submitter's greeting before it gives up "
                "(0 == for as long as it runs)"
            )
                .hidden()
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::Consumers */
