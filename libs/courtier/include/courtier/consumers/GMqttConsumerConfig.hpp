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
#include "courtier/GCourtierEnums.hpp" // GMQTTDEFAULT*, GBEASTCONSUMERPINGINTERVAL

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The configuration of the MQTT consumer GMqttConsumerT and of its client GMqttClientT
 * (mnemonic "mqtt"): server and clients talk through an MQTT broker (see
 * transport/GMqttPeerTransport.hpp).
 *
 * Server and client are built from the same struct; each member says which side reads it. A plain
 * aggregate, to be copied freely. It includes no network library, so a program can name the
 * consumer by its configuration without seeing the consumer's header. The settings of an encrypted
 * broker connection (TLS) or of a login would join here and reach the transport through
 * GMqttOptions; there are none yet.
 */
struct GMqttConsumerConfig {
    /// The mnemonic of the consumer family this struct configures, as chosen with --consumer
    static constexpr std::string_view MNEMONIC = "mqtt";

    /// Both: the name or address of the broker
    std::string ip = GMQTTDEFAULTBROKER;
    /// Both: the broker's port
    unsigned short port = GMQTTDEFAULTPORT;
    /**
     * Both: the prefix of the topics; a server and its clients use the same one, and servers on
     * one broker use different ones
     */
    std::string topic = GMQTTDEFAULTTOPIC;
    // NOLINTBEGIN(readability-identifier-naming): frozen public names (CODING-STYLE 4.4)
    /// Both: the serialization of work items on the wire
    Gem::Common::SerializationMode serializationMode = GCONSUMERSERIALIZATIONMODE;
    /**
     * Server: the number of threads the sessions run on (they encode and decode the messages); 0:
     * as many as the hardware threads assigned to the process. The transport moves the bytes on one
     * thread of its own.
     */
    std::size_t nThreads = GCONSUMERLISTENERTHREADS;
    /**
     * Both: the MQTT keep-alive in seconds (0: off). The broker publishes the will of an end it
     * has not heard from within one and a half intervals, which ends the other end. The server
     * names its value to its clients; a client keeps its own (it is fixed when it connects), so
     * both sides set it alike. A client that waits for its server joins again after two
     * intervals and its reconnect pause (up to 30 s): it finds a server that has started within
     * at most both, about a minute at the defaults (see GMqttClientT).
     */
    Gem::Common::GHmsDuration pingInterval{GBEASTCONSUMERPINGINTERVAL};
    /// Client: n, how many work items it holds at once (see GWebsocketConsumerConfig)
    std::size_t clientPrefetchDepth = 1;
    /// Client: m, how many of them it evaluates at the same time; from 1 to clientPrefetchDepth
    std::size_t clientParallelEvaluations = 1;
    /**
     * Client: seconds it tries to reach a server before its first contact with one (0: for as
     * long as it runs)
     */
    Gem::Common::GHmsDuration clientFirstContactLimit{GCLIENTFIRSTCONTACTLIMIT};
    /**
     * Client: seconds it tries to reach a server again after it has lost its connection (0: for
     * as long as it runs)
     */
    Gem::Common::GHmsDuration clientReconnectLimit{GCLIENTRECONNECTLIMIT};
    // NOLINTEND(readability-identifier-naming)

    /**
     * @brief The command-line options, in the order of the help text; their defaults are the
     * members' unless an entry names its own (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GMqttConsumerConfig;
        return std::make_tuple(
            setting("mqtt_ip", &config_type::ip, "[mqtt] The name or ip of the MQTT broker"),
            setting("mqtt_port", &config_type::port, "[mqtt] The port of the MQTT broker"),
            setting(
                "mqtt_topic",
                &config_type::topic,
                "[mqtt] The prefix of the topics: a server and its clients use the same "
                "one, servers on one broker different ones"
            ),
            setting(
                "mqtt_serialization_mode",
                &config_type::serializationMode,
                "[mqtt] The serialization of the items"
            )
                .hidden(),
            setting(
                "mqtt_ping_interval",
                &config_type::pingInterval,
                "[mqtt] The MQTT keep-alive (hh:mm:ss, mm:ss or seconds), for server and client (0 "
                "== off): "
                "the broker publishes the will of a process it has not heard from within one "
                "and a half intervals, which ends the other end of its connections. A client "
                "keeps its own value: set it alike on both sides. A client that waits for its "
                "server joins again after two intervals and a pause that grows to 30 s: it "
                "finds a server that has started within at most both, about a minute at the "
                "defaults"
            )
                .hidden(),
            setting(
                "mqtt_prefetch_depth",
                &config_type::clientPrefetchDepth,
                "[mqtt] n: how many work items a client holds at once (see "
                "--beast_prefetch_depth)"
            )
                .hidden(),
            setting(
                "mqtt_parallel_evaluations",
                &config_type::clientParallelEvaluations,
                "[mqtt] m: how many of the items a client holds it evaluates at the same "
                "time; from 1 to the prefetch depth"
            )
                .hidden(),
            setting(
                "mqtt_first_contact_limit",
                &config_type::clientFirstContactLimit,
                "[mqtt] How long a client tries to reach its server before it gives up "
                "(0 == for as long as it runs)"
            )
                .hidden(),
            setting(
                "mqtt_reconnect_limit",
                &config_type::clientReconnectLimit,
                "[mqtt] How long a client that has lost its connection tries to reach its "
                "server again (0 == for as long as it runs)"
            )
                .hidden()
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
