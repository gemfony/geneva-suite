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
#include <memory>
#include <string>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "courtier/GConsumerProviderT.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GWebsocketTransportT.hpp" // GWebsocketClientT

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The provider of the websocket consumer ("websocket"): a server and its clients, which
 * connect to it. Its options are the description of GWebsocketConsumerConfig.
 * @tparam processable_type The item type
 */
template <ProcessableItem processable_type>
class GWebsocketConsumerProviderT final
  : public GConfiguredConsumerProviderT<processable_type, GWebsocketConsumerConfig> {
    using base_type = GConfiguredConsumerProviderT<processable_type, GWebsocketConsumerConfig>;
    using config_type = GWebsocketConsumerConfig;

public:
    /** @brief The consumer's class @return Its name */
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another provider may build its name, which a view would leave dangling
    [[nodiscard]] std::string name() const override {
        return "GWebsocketConsumerT";
    }
    /** @brief A networked consumer @return true */
    [[nodiscard]] bool needsClient() const override {
        return true;
    }

    /** @brief Builds the server and starts it @param spec Mnemonic and configuration @return It */
    base_type::consumer_ptr setup(const ConsumerSpec &spec) override {
        auto consumer =
            std::make_shared<GWebsocketConsumerT<processable_type>>(configOf<config_type>(spec));
        consumer->startServer();
        return consumer;
    }
    /** @brief Builds a client of the server @param spec Mnemonic and configuration @return It */
    [[nodiscard]] base_type::client_ptr buildClient(const ConsumerSpec &spec) const override {
        return std::make_shared<Consumers::GWebsocketClientT<processable_type>>(
            configOf<config_type>(spec)
        );
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
