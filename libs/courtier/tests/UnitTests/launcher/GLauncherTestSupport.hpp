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

/**
 * @file
 * What the tests of the launcher (GCourtierLauncherTests.cpp) share with their consumer modules:
 * a consumer family "needy" that records the configuration it was built with and misses a
 * prerequisite until a test supplies it -- the shape of the batch consumer, which needs a
 * marshaller, without a backend. Its statics are shared by the test program and the module because
 * the program is linked with exported symbols.
 */

// Standard header files go here
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// Geneva header files go here
#include "courtier/GConsumerProviderT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"

namespace Gem::Courtier::Tests {

/******************************************************************************/
/** @brief The configuration of the family "needy" */
struct GNeedyConsumerConfig {
    /// The mnemonic of the family
    static constexpr std::string_view MNEMONIC = "needy";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GNeedyConsumer.json";
    /// A number, set with --needy_threads
    unsigned int n_threads = 1;
    /// A text, set with --needy_label
    std::string label = "plain";

    /**
     * @brief The command-line options, in the order of the help text; their defaults are the
     * members' unless an entry names its own (common/GSettings.hpp)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using config_type = GNeedyConsumerConfig;
        return std::make_tuple(
            setting("needy_threads", &config_type::n_threads, "[needy] threads"),
            setting("needy_label", &config_type::label, "[needy] a label").hidden()
        );
    }
};

/** @brief The configuration the last "needy" consumer was built with @return It */
inline std::optional<GNeedyConsumerConfig> &lastNeedyConfig() {
    static std::optional<GNeedyConsumerConfig> config;
    return config;
}

/** @brief Whether the prerequisite of "needy" was supplied @return The flag */
inline bool &needySupplied() {
    static bool supplied = false;
    return supplied;
}

/**
 * @brief Whether "needy" says it has clients (needsClient()), so that the launcher accepts
 * --wait_for_clients for it @return The flag
 */
inline bool &needyHasClients() {
    static bool has_clients = false;
    return has_clients;
}

/******************************************************************************/
/**
 * @brief A provider that builds a thread pool, records its configuration and needs something
 * the program must supply (needySupplied()); it claims clients if the test says so
 * (needyHasClients())
 * @tparam processable_type The item type
 */
template <ProcessableItem processable_type>
class GNeedyConsumerProviderT final
  : public GConfiguredConsumerProviderT<processable_type, GNeedyConsumerConfig> {
    using base_type = GConfiguredConsumerProviderT<processable_type, GNeedyConsumerConfig>;

public:
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another provider may build its name, which a view would leave dangling
    [[nodiscard]] std::string name() const override {
        return "GNeedyConsumer";
    }
    [[nodiscard]] bool needsClient() const override {
        return needyHasClients();
    }
    [[nodiscard]] std::string missingPrerequisite() const override {
        return needySupplied() ? std::string() : std::string("the test has supplied nothing");
    }
    base_type::consumer_ptr setup(const ConsumerSpec &spec) override {
        const auto config = configOf<GNeedyConsumerConfig>(spec);
        lastNeedyConfig() = config;
        return std::make_shared<GStdThreadConsumerT<processable_type>>(
            GStdThreadConsumerConfig{.n_threads = config.n_threads}
        );
    }
    [[nodiscard]] base_type::client_ptr buildClient(const ConsumerSpec &) const override {
        return nullptr;
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::Tests */
