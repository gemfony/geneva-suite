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
#include "common/GCommonEnums.hpp" // SerializationMode
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"        // setting()
#include "courtier/GCourtierEnums.hpp" // CONSUMER_PING_INTERVAL, CONSUMER_DEFAULT_PORT
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The configuration of the websocket consumer GWebsocketConsumerT and of its client
 * GWebsocketClientT (mnemonic "websocket").
 *
 * Server and client are built from the same struct; each member says which side reads it. A
 * plain aggregate, to be copied freely. It includes no network library, so a program can name the
 * consumer by its configuration without seeing the consumer's header. Its description, keys()
 * (common/GSettings.hpp), gives the keys of its configuration file (CONFIG_FILE) and its
 * command-line options, which have the same names: the settings of the transport alone carry the
 * prefix websocket_, those the consumers share (threads, keep-alive, a client's prefetch, ...)
 * and those of every networked consumer (GNetworkedConsumerConfig, the base) carry none. The
 * settings of an encrypted connection (TLS) would join here and reach the transport through
 * GWebsocketPeer::GOptions; there are none yet.
 */
struct GWebsocketConsumerConfig : GNetworkedConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "websocket";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GWebsocketConsumer.json";

    /// Client: the name or address of the server
    std::string ip = "localhost";
    /**
     * Server: the port to listen on (0: a free port, see port()). Client: the server's port.
     * The default of the file and of the command line is CONSUMER_DEFAULT_PORT instead: there
     * server and client are two processes and have to agree on a port without being told
     */
    unsigned short port = 0;
    /**
     * Server: the IP address it listens on, IPv4 or IPv6, not a host name: "0.0.0.0" (the
     * default) every IPv4 interface, "::" every IPv6 interface (on Linux usually IPv4 as well),
     * "127.0.0.1" this host only (clients that come through an ssh tunnel), or the address of one
     * interface (a cluster's internal network)
     */
    std::string listen_address = "0.0.0.0";
    /// Both: the serialization of work items on the wire
    Gem::Common::SerializationMode serialization_mode = CONSUMER_SERIALIZATION_MODE;
    /**
     * Server: the number of io threads, and of the threads the sessions run on (they encode and
     * decode the messages); 0: as many as the hardware threads assigned to the process
     */
    std::size_t n_threads = CONSUMER_LISTENER_THREADS;
    /**
     * Both: the silence after which a ping is sent; the connection is closed after twice that
     * time without inbound data (0: off). The server names its value to its clients; on a client
     * the value holds until its server has named its own in the HELLO.
     */
    Gem::Common::GHmsDuration ping_interval{CONSUMER_PING_INTERVAL};
    /// Both: whether ping, pong and close frames are announced in the log
    bool verbose_control_frames = false;
    /**
     * Client: n, how many work items it holds at once -- the one(s) being evaluated and those
     * fetched ahead, so that the transfer of the next item overlaps the evaluation of the
     * current one (1: it asks for the next item when it returns the current one). How many it
     * evaluates at the same time is client_parallel_evaluations.
     */
    std::size_t client_prefetch_depth = 1;
    /**
     * Client: m, how many of the items it holds (client_prefetch_depth) it evaluates at the same
     * time; 1 by default, whatever the depth; from 1 to client_prefetch_depth
     */
    std::size_t client_parallel_evaluations = 1;
    /**
     * Client: how long it tries to reach the server before its first contact with it (0: for as
     * long as it runs)
     */
    Gem::Common::GHmsDuration client_first_contact_limit{CLIENT_FIRST_CONTACT_LIMIT};
    /**
     * Client: how long it tries to reach the server again after it has lost its connection (0:
     * for as long as it runs)
     */
    Gem::Common::GHmsDuration client_reconnect_limit{CLIENT_RECONNECT_LIMIT};
    /**
     * Client: how long it waits for its running evaluations once it knows that the run is over;
     * then it asks its external programs to stop and ends its process if an evaluation still runs
     * (0: it waits without end)
     */
    Gem::Common::GHmsDuration client_end_grace{CLIENT_END_GRACE};

    /**
     * @brief The keys of the file and the command-line options, in the order of the help text.
     * Their defaults are the members', the port excepted: in a file and on the command line server
     * and client are two processes, which meet on CONSUMER_DEFAULT_PORT.
     * @return The description (common/GSettings.hpp)
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GWebsocketConsumerConfig;
        return std::tuple_cat(
            std::make_tuple(
                setting("websocket_ip", &config_type::ip, "The name or ip of the server"),
                setting("websocket_port", &config_type::port, "The port of the server")
                    .commandLineDefault(CONSUMER_DEFAULT_PORT),
                setting(
                    "websocket_listen_address",
                    &config_type::listen_address,
                    "The IP address the server listens on, IPv4 or IPv6, not a host name (0.0.0.0: "
                    "every IPv4 interface; \"::\": every IPv6 interface; 127.0.0.1: this host "
                    "only, "
                    "for clients that come through an ssh tunnel)"
                ),
                setting(
                    "serialization_mode",
                    &config_type::serialization_mode,
                    "The serialization of the items"
                ),
                setting(
                    "n_threads",
                    &config_type::n_threads,
                    "The number of io threads of the server, and of the threads its sessions run "
                    "on (0: as many as the hardware threads assigned to the process)"
                )
                    .formerly("nThreads"),
                setting(
                    "ping_interval",
                    &config_type::ping_interval,
                    "0: off. Keep-alive, for server and client: the silence after which a ping is "
                    "sent; the connection is closed after twice that time without any inbound "
                    "data. "
                    "The server names its value to its clients; on a client the value holds until "
                    "its server has named its own in the HELLO"
                ),
                setting(
                    "websocket_verbose_control_frames",
                    &config_type::verbose_control_frames,
                    "Announce ping/pong/close frames"
                )
                    .hidden(),
                setting(
                    "prefetch_depth",
                    &config_type::client_prefetch_depth,
                    "n: how many work items a client holds at once -- the one(s) being evaluated "
                    "and those fetched ahead, so that the transfer of the next item overlaps the "
                    "evaluation of the current one (how many it evaluates at once: "
                    "--parallel_evaluations)"
                )
                    .formerly("clientPrefetchDepth"),
                setting(
                    "parallel_evaluations",
                    &config_type::client_parallel_evaluations,
                    "m: how many of the items a client holds (--prefetch_depth) it evaluates at "
                    "the "
                    "same time; from 1 to the prefetch depth"
                ),
                setting(
                    "first_contact_limit",
                    &config_type::client_first_contact_limit,
                    "0: for as long as it runs. How long a client tries to reach its server before "
                    "it gives up"
                ),
                setting(
                    "reconnect_limit",
                    &config_type::client_reconnect_limit,
                    "0: for as long as it runs. How long a client that has lost its connection "
                    "tries to reach its server again"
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
