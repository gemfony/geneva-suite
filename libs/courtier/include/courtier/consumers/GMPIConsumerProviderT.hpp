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
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "courtier/GConsumerProviderT.hpp"
#include "courtier/consumers/GMPIConsumerConfig.hpp"
#include "courtier/consumers/GMPIConsumerT.hpp"
#include "courtier/mpi/GMPIEnvironmentAccess.hpp" // mpiEnvironment(), mpiProcessRole()

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The provider of the MPI consumer ("mpi"). The role of a process follows its rank in
 * courtier's communicator (mpiEnvironment()): the submitter builds the consumer, a client the MPI
 * client, a bystander neither; --client plays no part. A module with this provider links
 * courtier's MPI library (libgemfony-courtier-mpi), which holds the process's one MPI environment.
 * @tparam processable_type The item type
 */
template <ProcessableItem processable_type>
class GMPIConsumerProviderT final
  : public GConfiguredConsumerProviderT<processable_type, Consumers::MPIConsumerConfig> {
    using base_type = GConfiguredConsumerProviderT<processable_type, Consumers::MPIConsumerConfig>;
    using config_type = Consumers::MPIConsumerConfig;

public:
    /** @brief The consumer's class @return Its name */
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another provider may build its name, which a view would leave dangling
    [[nodiscard]] std::string getName() const override {
        return "GMPIConsumerT";
    }
    /** @brief A networked consumer @return true */
    [[nodiscard]] bool needsClient() const override {
        return true;
    }
    /** @brief The role follows the rank @return true */
    [[nodiscard]] bool determinesRoleAtRuntime() const override {
        return true;
    }
    /**
     * @brief The role of this process in the MPI environment; --client plays no part
     * @return The role of this process
     */
    [[nodiscard]] processRole role(const ConsumerSpec &, bool) const override {
        return mpiProcessRole();
    }

    /**
     * @brief Builds the consumer and starts it; on the submitter only
     * @param spec Mnemonic and configuration @return It
     */
    base_type::consumer_ptr setup(const ConsumerSpec &spec) override {
        requireRole_(processRole::SUBMITTER, "setup");
        auto consumer = std::make_shared<GMPIConsumerT<processable_type>>(
            mpiEnvironment(),
            configOf<config_type>(spec)
        );
        consumer->startServer();
        return consumer;
    }
    /**
     * @brief Builds the MPI client; on a client only @param spec Mnemonic and configuration
     * @return It
     */
    [[nodiscard]] base_type::client_ptr buildClient(const ConsumerSpec &spec) const override {
        requireRole_(processRole::CLIENT, "buildClient");
        return std::make_shared<Consumers::GMPIConsumerWorkerNodeT<processable_type>>(
            mpiEnvironment(),
            configOf<config_type>(spec)
        );
    }

protected:
private:
    /**
     * @brief Throws unless this process has the role @p wanted
     * @param wanted The role the caller is for @param caller The calling function
     */
    static void requireRole_(processRole wanted, const char *caller) {
        const processRole actual = mpiProcessRole();
        if(actual != wanted) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "In GMPIConsumerProviderT::" << caller << "(): Error!" << '\n'
                << "This process has the role " << Gem::Common::enumName(actual) << " in the MPI "
                << "environment, but " << caller << "() is for the role "
                << Gem::Common::enumName(wanted) << " only" << '\n'
            );
        }
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
