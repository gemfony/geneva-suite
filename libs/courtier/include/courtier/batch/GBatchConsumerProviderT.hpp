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
#include <any>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

// Geneva header files go here
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GSettings.hpp"
#include "common/GTypeToStringT.hpp"
#include "courtier/GConsumerProviderT.hpp"
#include "courtier/GCourtierEnums.hpp" // BATCH_CONSUMER_CONFIG_FILE, CUDA_BACKEND_CONFIG_FILE
#include "courtier/batch/GBatchConsumerConfig.hpp"
#include "courtier/batch/GCUDABackendConfig.hpp"
#include "courtier/batch/GEvaluationBackendIT.hpp"
#include "courtier/batch/GMarshallerProviderT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief The provider of the batch consumer ("batch"): local, no clients. It is the one consumer
 * that needs something of the problem -- a marshaller for its item type, in
 * marshallerProviderStore() -- and says so in missingPrerequisite(), which the launcher asks when
 * the consumer is chosen, after all modules are loaded. Its configuration is its file
 * (BATCH_CONSUMER_CONFIG_FILE) and the file of its backend, not the command line.
 * @tparam processable_type The item type
 */
template <ProcessableItem processable_type>
class GBatchConsumerProviderT final : public GConsumerProviderT<processable_type> {
    using base_type = GConsumerProviderT<processable_type>;

public:
    /** @brief The mnemonic */
    static constexpr std::string_view MNEMONIC = "batch";

    [[nodiscard]] std::string mnemonic() const override {
        return std::string(MNEMONIC);
    }
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another provider may build its name, which a view would leave dangling
    [[nodiscard]] std::string name() const override {
        return "GBatchConsumerT";
    }
    /** @brief The batch consumer has no command-line options @param gpb Unused */
    void registerOptions(Gem::Common::GParserBuilder &gpb) override {
        (void)gpb;
    }
    /** @brief No configuration of the command line @return Empty */
    [[nodiscard]] std::any
    configuration(const Gem::Common::GParserBuilder &, const std::any &) const override {
        return {};
    }
    [[nodiscard]] bool needsClient() const override {
        return false;
    }

    /**
     * @brief Writes the consumer's configuration file and that of every registered backend
     * (--update_configs; GEvaluationBackendIT::materializeConfigFile()), a backend of a module or
     * of the program included. The CUDA backend's file is written whether the build has the backend
     * or not, so that every build writes the same files.
     */
    void materializeConfigFiles() const override {
        (void)Gem::Common::readSettings<GBatchConsumerConfig>(
            std::filesystem::path(Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE)
        );
        (void)Gem::Common::readSettings<GCUDABackendConfig>(
            std::filesystem::path(Gem::Courtier::CUDA_BACKEND_CONFIG_FILE)
        );
        materializeBackendFiles_<double>();
        materializeBackendFiles_<float>();
    }

    /** @brief A marshaller for the item type, or what is missing @return Empty if there is one */
    [[nodiscard]] std::string missingPrerequisite() const override {
        if(marshaller_()) {
            return {};
        }
        return "no marshaller is registered for the item type " +
               Gem::Common::typeName<processable_type>() +
               ". The problem registers one (registerMarshaller() in a program before its"
               " launcher runs, or a module that contributes one).";
    }

    /** @brief Builds the batch consumer around the registered marshaller @return It */
    base_type::consumer_ptr setup(const ConsumerSpec &) override {
        const auto provider = marshaller_();
        if(not provider) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << missingPrerequisite() << '\n'
            );
        }
        return provider->makeConsumer();
    }
    /** @brief There is no client @return nullptr */
    [[nodiscard]] base_type::client_ptr buildClient(const ConsumerSpec &) const override {
        return nullptr;
    }

private:
    /** @brief Writes the file of every backend registered for @p scalar_type */
    template <typename scalar_type>
    static void materializeBackendFiles_() {
        for(const auto &provider : backendProviderStore<scalar_type>()->values()) {
            provider->provide()->materializeConfigFile();
        }
    }

    /** @brief The registered marshaller's provider, or null @return It */
    static std::shared_ptr<GMarshallerProviderIT<processable_type>> marshaller_() {
        std::shared_ptr<GMarshallerProviderIT<processable_type>> provider;
        if(not marshallerProviderStore<processable_type>()
                   ->get(marshallerKey<processable_type>(), provider)) {
            return nullptr;
        }
        return provider;
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
