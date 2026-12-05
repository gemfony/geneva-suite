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
#include "common/GCommonEnums.hpp" // serializationMode
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"        // setting()
#include "courtier/GCourtierEnums.hpp" // GBEASTCONSUMERPINGINTERVAL, GCONSUMERDEFAULTPORT

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The configuration of the websocket consumer GWebsocketConsumerT and of its client
 * GWebsocketClientT (mnemonic "beast").
 *
 * Server and client are built from the same struct; each member says which side reads it. A
 * plain aggregate, to be copied freely. It includes no network library, so a program can name the
 * consumer by its configuration without seeing the consumer's header. Its command-line options
 * (--beast_*) are its description, keys() (common/GSettings.hpp). The settings of an encrypted
 * connection (TLS) would join here and reach the transport through GWebsocketPeer::GOptions; there
 * are none yet.
 */
struct GWebsocketConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "beast";

    /// Client: the name or address of the server
    std::string ip = GCONSUMERDEFAULTSERVER;
    /**
     * Server: the port to listen on (0: a free port, see getPort()). Client: the server's port.
     * The command line's default is GCONSUMERDEFAULTPORT instead: there server and client are
     * two processes and have to agree on a port without being told
     */
    unsigned short port = 0;
    // NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
    /**
     * Server: the IP address it listens on, IPv4 or IPv6, not a host name: "0.0.0.0" (the
     * default) every IPv4 interface, "::" every IPv6 interface (on Linux usually IPv4 as well),
     * "127.0.0.1" this host only (clients that come through an ssh tunnel), or the address of one
     * interface (a cluster's internal network)
     */
    std::string listenAddress = GCONSUMERDEFAULTLISTENADDRESS;
    /// Both: the serialization of work items on the wire
    Gem::Common::serializationMode serializationMode = GCONSUMERSERIALIZATIONMODE;
    /**
     * Server: the number of io threads, and of the threads the sessions run on (they encode and
     * decode the messages); 0: as many as the hardware threads assigned to the process
     */
    std::size_t nThreads = GCONSUMERLISTENERTHREADS;
    /**
     * Both: the silence after which a ping is sent; the connection is closed after twice that
     * time without inbound data (0: off). The server names its value to its clients; on a client
     * the value holds until its server has named its own in the HELLO.
     */
    Gem::Common::GHmsDuration pingInterval{GBEASTCONSUMERPINGINTERVAL};
    /// Both: whether ping, pong and close frames are announced in the log
    bool verboseControlFrames = false;
    /**
     * Client: n, how many work items it holds at once -- the one(s) being evaluated and those
     * fetched ahead, so that the transfer of the next item overlaps the evaluation of the
     * current one (1: it asks for the next item when it returns the current one). How many it
     * evaluates at the same time is clientParallelEvaluations.
     */
    std::size_t clientPrefetchDepth = 1;
    /**
     * Client: m, how many of the items it holds (clientPrefetchDepth) it evaluates at the same
     * time; 1 by default, whatever the depth; from 1 to clientPrefetchDepth
     */
    std::size_t clientParallelEvaluations = 1;
    /**
     * Client: how long it tries to reach the server before its first contact with it (0: for as
     * long as it runs)
     */
    Gem::Common::GHmsDuration clientFirstContactLimit{GCLIENTFIRSTCONTACTLIMIT};
    /**
     * Client: how long it tries to reach the server again after it has lost its connection (0:
     * for as long as it runs)
     */
    Gem::Common::GHmsDuration clientReconnectLimit{GCLIENTRECONNECTLIMIT};
    // NOLINTEND(readability-identifier-naming)

    /**
     * @brief The command-line options, in the order of the help text. Their defaults are the
     * members', the port excepted: on the command line server and client are two processes, which
     * meet on GCONSUMERDEFAULTPORT.
     * @return The description (common/GSettings.hpp)
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GWebsocketConsumerConfig;
        return std::make_tuple(
            setting("beast_ip", &config_type::ip, "[beast] The name or ip of the server"),
            setting("beast_port", &config_type::port, "[beast] The port of the server")
                .commandLineDefault(GCONSUMERDEFAULTPORT),
            setting(
                "beast_listen_address",
                &config_type::listenAddress,
                "[beast] The IP address the server listens on, IPv4 or IPv6, not a host name "
                "(0.0.0.0: every IPv4 interface; \"::\": every IPv6 interface; 127.0.0.1: this "
                "host only, for clients that come through an ssh tunnel)"
            ),
            setting(
                "beast_serialization_mode",
                &config_type::serializationMode,
                "[beast] The serialization of the items"
            )
                .hidden(),
            setting(
                "beast_n_listener_threads",
                &config_type::nThreads,
                "[beast] The number of io threads of the server, and of the threads its "
                "sessions run on (0 == as many as the hardware threads assigned to the process)"
            )
                .hidden(),
            setting(
                "beast_ping_interval",
                &config_type::pingInterval,
                "[beast] Keep-alive, for server and client: the silence after which "
                "a ping is sent; the connection is closed after twice that time without any "
                "inbound data (0 == off). The server names its value to its clients; on a "
                "client the value holds until its server has named its own in the HELLO"
            )
                .hidden(),
            setting(
                "beast_verbose_control_frames",
                &config_type::verboseControlFrames,
                "[beast] Announce ping/pong/close frames"
            )
                .hidden(),
            setting(
                "beast_prefetch_depth",
                &config_type::clientPrefetchDepth,
                "[beast] n: how many work items a client holds at once -- the one(s) being "
                "evaluated and those fetched ahead, so that the transfer of the next item "
                "overlaps the evaluation of the current one (how many it evaluates at once: "
                "--beast_parallel_evaluations)"
            )
                .hidden(),
            setting(
                "beast_parallel_evaluations",
                &config_type::clientParallelEvaluations,
                "[beast] m: how many of the items a client holds (--beast_prefetch_depth) it "
                "evaluates at the same time; from 1 to the prefetch depth"
            )
                .hidden(),
            setting(
                "beast_first_contact_limit",
                &config_type::clientFirstContactLimit,
                "[beast] How long a client tries to reach its server before it gives up "
                "(0 == for as long as it runs)"
            )
                .hidden(),
            setting(
                "beast_reconnect_limit",
                &config_type::clientReconnectLimit,
                "[beast] How long a client that has lost its connection tries to reach its "
                "server again (0 == for as long as it runs)"
            )
                .hidden()
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
