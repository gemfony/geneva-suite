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
#include "courtier/GConsumerProviderT.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The provider of a networked consumer whose server is built from its configuration and
 * started, and whose client is built from the same configuration (websocket, MQTT): what such a
 * provider says and does is the same for every transport. Its options are the description of the
 * consumer's configuration struct (consumer_type::config_type).
 * @tparam processable_type The item type
 * @tparam consumer_family_type The consumer (its CLASS_NAME names it in listings)
 * @tparam client_family_type Its client
 */
template <
    ProcessableItem processable_type,
    template <typename> typename consumer_family_type,
    template <typename> typename client_family_type>
class GPeerConsumerProviderT final
  : public GConfiguredConsumerProviderT<
        processable_type,
        typename consumer_family_type<processable_type>::config_type> {
    using consumer_type = consumer_family_type<processable_type>;
    using config_type = consumer_type::config_type;
    using base_type = GConfiguredConsumerProviderT<processable_type, config_type>;

public:
    /** @brief The consumer's class @return Its name */
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another provider may build its name, which a view would leave dangling
    [[nodiscard]] std::string name() const override {
        return std::string(consumer_type::CLASS_NAME);
    }
    /** @brief A networked consumer @return true */
    [[nodiscard]] bool needsClient() const override {
        return true;
    }

    /** @brief Builds the server and starts it @param spec Mnemonic and configuration @return It */
    base_type::consumer_ptr setup(const ConsumerSpec &spec) override {
        auto consumer = std::make_shared<consumer_type>(configOf<config_type>(spec));
        consumer->startServer();
        return consumer;
    }
    /** @brief Builds a client of the server @param spec Mnemonic and configuration @return It */
    [[nodiscard]] base_type::client_ptr buildClient(const ConsumerSpec &spec) const override {
        return std::make_shared<client_family_type<processable_type>>(configOf<config_type>(spec));
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
