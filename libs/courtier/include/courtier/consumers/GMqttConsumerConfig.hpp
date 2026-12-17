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
#include "courtier/GCourtierEnums.hpp" // CONSUMER_PING_INTERVAL, CLIENT_FIRST_CONTACT_LIMIT
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The configuration of the MQTT consumer GMqttConsumerT and of its client GMqttClientT
 * (mnemonic "mqtt"): server and clients talk through an MQTT broker (see
 * transport/GMqttPeerTransport.hpp).
 *
 * Server and client are built from the same struct; each member says which side reads it. A plain
 * aggregate, to be copied freely. It includes no network library, so a program can name the
 * consumer by its configuration without seeing the consumer's header. Its keys and options are
 * named as those of GWebsocketConsumerConfig, with the prefix mqtt_ for the transport's own. The
 * settings of an encrypted broker connection (TLS) or of a login would join here and reach the
 * transport through GMqttOptions; there are none yet.
 */
struct GMqttConsumerConfig : GNetworkedConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "mqtt";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GMqttConsumer.json";

    /// Both: the name or address of the broker
    std::string ip = "127.0.0.1";
    /// Both: the broker's port
    unsigned short port = 1883;
    /**
     * Both: the prefix of the topics; a server and its clients use the same one, and servers on
     * one broker use different ones
     */
    std::string topic = "gem";
    /// Both: the serialization of work items on the wire
    Gem::Common::SerializationMode serialization_mode = CONSUMER_SERIALIZATION_MODE;
    /**
     * Server: the number of threads the sessions run on (they encode and decode the messages); 0:
     * as many as the hardware threads assigned to the process. The transport moves the bytes on one
     * thread of its own.
     */
    std::size_t n_threads = CONSUMER_LISTENER_THREADS;
    /**
     * Both: the MQTT keep-alive, whole seconds (a fraction is rounded up; 0: off). The broker
     * publishes the will of an end it has not heard from within one and a half intervals, which
     * ends the other end. The server names its value to its clients; a client keeps its own (it
     * is fixed when it connects), so both sides set it alike. A client that waits for its server
     * joins again after two intervals and its reconnect pause (up to 30 s): it finds a server
     * that has started within at most both, about a minute at the defaults (see GMqttClientT).
     */
    Gem::Common::GHmsDuration ping_interval{CONSUMER_PING_INTERVAL};
    /// Client: n, how many work items it holds at once (see GWebsocketConsumerConfig)
    std::size_t client_prefetch_depth = 1;
    /// Client: m, how many of them it evaluates at the same time; from 1 to client_prefetch_depth
    std::size_t client_parallel_evaluations = 1;
    /**
     * Client: seconds it tries to reach a server before its first contact with one (0: for as
     * long as it runs)
     */
    Gem::Common::GHmsDuration client_first_contact_limit{CLIENT_FIRST_CONTACT_LIMIT};
    /**
     * Client: seconds it tries to reach a server again after it has lost its connection (0: for
     * as long as it runs)
     */
    Gem::Common::GHmsDuration client_reconnect_limit{CLIENT_RECONNECT_LIMIT};
    /**
     * Client: how long it waits for its running evaluations once it knows that the run is over;
     * then it asks its external programs to stop and ends its process if an evaluation still runs
     * (0: it waits without end)
     */
    Gem::Common::GHmsDuration client_end_grace{CLIENT_END_GRACE};

    /**
     * @brief The keys of the file and the command-line options, in the order of the help text;
     * their defaults are the members' (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GMqttConsumerConfig;
        return std::tuple_cat(
            std::make_tuple(
                setting("mqtt_ip", &config_type::ip, "The name or ip of the MQTT broker"),
                setting("mqtt_port", &config_type::port, "The port of the MQTT broker"),
                setting(
                    "mqtt_topic",
                    &config_type::topic,
                    "The prefix of the topics: a server and its clients use the same one, servers "
                    "on one broker different ones"
                ),
                setting(
                    "serialization_mode",
                    &config_type::serialization_mode,
                    "The serialization of the items"
                ),
                setting(
                    "n_threads",
                    &config_type::n_threads,
                    "The number of threads the server's sessions run on (0: as many as the "
                    "hardware threads assigned to the process)"
                )
                    .formerly("nThreads"),
                setting(
                    "ping_interval",
                    &config_type::ping_interval,
                    "0: off. The MQTT keep-alive, for server and client, whole seconds (a fraction "
                    "is rounded up): the broker publishes the will of a process it has not heard "
                    "from within one and a half intervals, which ends the other end of its "
                    "connections. A client keeps its own value: set it alike on both sides. A "
                    "client that waits for its server joins again after two intervals and a pause "
                    "that grows to 30 s: it finds a server that has started within at most both, "
                    "about a minute at the defaults"
                ),
                setting(
                    "prefetch_depth",
                    &config_type::client_prefetch_depth,
                    "n: how many work items a client holds at once -- the one(s) being evaluated "
                    "and those fetched ahead (how many it evaluates at once: "
                    "--parallel_evaluations)"
                )
                    .formerly("clientPrefetchDepth"),
                setting(
                    "parallel_evaluations",
                    &config_type::client_parallel_evaluations,
                    "m: how many of the items a client holds it evaluates at the same time; from 1 "
                    "to the prefetch depth"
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
