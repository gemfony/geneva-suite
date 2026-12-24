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

// Standard headers
#include <memory>
#include <string>
#include <utility>

// Geneva headers
#include "common/GChecks.hpp"
#include "common/GProviderStoreT.hpp"
#include "common/GProviderT.hpp"
#include "courtier/batch/GEvaluationMarshallerIT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief An evaluation backend: evaluates a whole packed batch at once -- on a device, by an
 * external program, by a user's own machinery. It reads the parameters and the problem constants
 * of a BatchView and writes the results and, for an item it could not evaluate, the reason; it
 * never sees an item. The batch consumer (GBatchConsumerT) calls it from one thread only, the
 * consumer's evaluation thread, so a backend needs no lock of its own.
 *
 * A backend is found by its name in the backend registry (backendProviderStore(),
 * registerBackend()), which the key "backend" of the batch consumer's configuration names. Its
 * own settings are in a configuration file of its own, read in initialize().
 *
 * @tparam scalar_type The element of the parameters and the results (float or double)
 */
template <typename scalar_type>
class GEvaluationBackendIT { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    using value_type = scalar_type; ///< The scalar, for the registry

    /** @brief The (defaulted) destructor */
    virtual ~GEvaluationBackendIT() = default;

    /**
     * @brief Prepares the backend, once, before the first batch: reads its configuration file and
     * acquires what it evaluates with. A backend that needs more of the problem than the packed
     * batch asks @p marshaller for its own interface here (a dynamic_cast), and uses its defaults
     * when the marshaller does not implement it. The marshaller outlives the backend's use of it.
     * @param marshaller The problem's marshaller
     */
    virtual void initialize(const GMarshallerBase &marshaller) = 0;

    /**
     * @brief Evaluates the whole batch: writes batch.n_results results per item into
     * batch.results and, for an item it could not evaluate, the reason into batch.failures. A
     * backend that cannot evaluate the batch at all throws; the consumer calls it once more, with
     * fresh result buffers, and after a second failure fails every item of the batch with its
     * reason. A backend, or its kernel, that has no value for an item and gives no reason writes NaN,
     * which fails the item in Geneva, or the infinity of the worse side (+infinity when minimizing).
     * The largest float of the better side is an ordinary number and would be taken for the best result.
     * @param batch The packed batch and the buffers of its results
     */
    virtual void evaluate(const BatchView<scalar_type> &batch) = 0;

    /**
     * @brief The name the backend is registered under, for messages
     * @return The backend's name
     */
    [[nodiscard]] virtual std::string name() const = 0;

    /**
     * @brief Writes the backend's configuration file with its defaults, keeping the values of a
     * present one (--update_configs). Default: the backend has no file.
     */
    virtual void materializeConfigFile() const { /* no file */
    }
};

/******************************************************************************/
/**
 * @brief The process-global registry of the evaluation backends of one scalar, keyed by name. The
 * shipped backends join it when the library is loaded; a program adds its own with
 * registerBackend() before its consumer is built.
 * @tparam scalar_type The scalar of the backends
 * @return The registry (never null)
 */
template <typename scalar_type>
[[nodiscard]] inline auto backendProviderStore() {
    return Gem::Common::providerStore<GEvaluationBackendIT<scalar_type>>();
}

/******************************************************************************/
/**
 * @brief The provider of a backend of type @p backend_type: hands out a new, default-constructed
 * backend for every consumer.
 * @tparam backend_type A default-constructible GEvaluationBackendIT
 */
template <typename backend_type>
class GBackendProviderT final
  : public Gem::Common::GProviderT<GEvaluationBackendIT<typename backend_type::value_type>> {
public:
    /** @brief A provider under @p name @param name The name in the registry */
    explicit GBackendProviderT(std::string name)
      : name_(std::move(name)) { /* nothing */
    }

    /** @brief A provider under the name the backend gives itself (its name()) */
    GBackendProviderT()
      : name_(backend_type().name()) { /* nothing */
    }

    /** @brief A new backend @return It */
    std::unique_ptr<GEvaluationBackendIT<typename backend_type::value_type>> provide() override {
        return std::make_unique<backend_type>();
    }
    /** @brief The name in the registry @return It */
    [[nodiscard]] std::string mnemonic() const override {
        return name_;
    }
    /** @brief A name for help output @return It */
    [[nodiscard]] std::string name() const override {
        return "evaluation backend " + name_;
    }

private:
    std::string name_; ///< The name in the registry
};

/******************************************************************************/
/**
 * @brief Registers the backend type @p backend_type under @p name, for the scalar it is built
 * for; a backend that serves both scalars is registered once for each. Called before the consumer
 * is built (a program: before its launcher runs).
 * @tparam backend_type A default-constructible GEvaluationBackendIT
 * @param name The name the key "backend" of the batch consumer's configuration gives
 * @throws GException if a backend of the same scalar is registered under @p name already
 */
template <typename backend_type>
void registerBackend(const std::string &name) {
    using scalar_type = backend_type::value_type;
    Gem::Common::checkThat(
        backendProviderStore<scalar_type>()
            ->setOnce(name, std::make_shared<GBackendProviderT<backend_type>>(name)),
        "registerBackend(): the evaluation backend '",
        name,
        "' is registered already for this scalar"
    );
}

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
