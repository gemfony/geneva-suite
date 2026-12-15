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

// Geneva headers
#include "common/GChecks.hpp"
#include "common/GProviderStoreT.hpp"
#include "common/GTypeToStringT.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief The provider of a problem's marshaller for the item type @p processable_type, as the
 * batch consumer's provider finds it: it builds the batch consumer around a new marshaller. The
 * scalar of the marshaller is known to the provider's implementation, not to its user.
 * @tparam processable_type The item type
 */
template <typename processable_type>
class GMarshallerProviderIT { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    using consumer_ptr = std::shared_ptr<Gem::Courtier::GBaseConsumerT<processable_type>>;

    /** @brief The (defaulted) destructor */
    virtual ~GMarshallerProviderIT() = default;

    /**
     * @brief The key in the marshaller store (marshallerKey())
     * @return The key
     */
    [[nodiscard]] virtual std::string mnemonic() const = 0;
    /**
     * @brief A human-readable name, for messages
     * @return The provider's name
     */
    [[nodiscard]] virtual std::string name() const = 0;
    /**
     * @brief Builds the batch consumer around a new marshaller
     * @return The consumer
     * @throws GException if the backend its configuration names is not registered
     */
    [[nodiscard]] virtual consumer_ptr makeConsumer() const = 0;
    /**
     * @brief The marshaller store of the item type as the provider's own code sees it. A module
     * whose code sees another store than the program (the program is not linked with exported
     * symbols) is refused by the handler of its kind (Gem::Common::storeContributionHandler()).
     * @return The address of the store
     */
    [[nodiscard]] virtual const void *storeWitness() const;
};

/******************************************************************************/
/**
 * @brief The store of the marshaller providers of one item type: one per process and item type,
 * holding at most one marshaller (one problem per process), under marshallerKey(). Filled by the
 * problem (registerMarshaller(), or a module through the handler of its library); never
 * destroyed.
 */
template <typename processable_type>
using GMarshallerStoreT =
    Gem::Common::GProviderStoreT<processable_type, GMarshallerProviderIT<processable_type>>;

/**
 * @brief The marshaller store of @p processable_type
 * @return It (never null)
 */
template <typename processable_type>
[[nodiscard]] inline auto marshallerProviderStore() {
    return GMarshallerStoreT<processable_type>::instance();
}

/**
 * @brief The key of the one marshaller of @p processable_type in its store: the item type's name
 * @return The key
 */
template <typename processable_type>
[[nodiscard]] std::string marshallerKey() {
    return Gem::Common::typeName<processable_type>();
}

template <typename processable_type>
const void *GMarshallerProviderIT<processable_type>::storeWitness() const {
    return marshallerProviderStore<processable_type>().get();
}

/******************************************************************************/
/**
 * @brief The provider of the marshaller type @p marshaller_type: default-constructs a new
 * marshaller for each consumer and builds the batch consumer of the marshaller's item type and
 * scalar around it.
 * @tparam marshaller_type A default-constructible GEvaluationMarshallerIT
 */
template <typename marshaller_type>
class GMarshallerProviderT final
  : public GMarshallerProviderIT<typename marshaller_type::item_type> {
    using item_type = marshaller_type::item_type;
    using scalar_type = marshaller_type::value_type;

public:
    /** @brief The key in the store @return marshallerKey() of the item type */
    [[nodiscard]] std::string mnemonic() const override {
        return marshallerKey<item_type>();
    }
    /** @brief A human-readable name @return It */
    [[nodiscard]] std::string name() const override {
        return "marshaller " + Gem::Common::typeName<marshaller_type>();
    }
    /** @brief The batch consumer around a new marshaller @return It */
    [[nodiscard]] GMarshallerProviderIT<item_type>::consumer_ptr makeConsumer() const override {
        return std::make_shared<GBatchConsumerT<item_type, scalar_type>>(
            std::make_shared<marshaller_type>()
        );
    }
};

/******************************************************************************/
/**
 * @brief Registers the marshaller type @p marshaller_type for its item type, so that
 * `--consumer batch` can build the batch consumer. A program calls it once, before its launcher
 * runs (a module contributes its marshaller instead).
 * @tparam marshaller_type A default-constructible GEvaluationMarshallerIT
 * @throws GException if a marshaller for the item type is registered already
 */
template <typename marshaller_type>
void registerMarshaller() {
    using item_type = marshaller_type::item_type;
    Gem::Common::checkThat(
        marshallerProviderStore<item_type>()->setOnce(
            marshallerKey<item_type>(),
            std::make_shared<GMarshallerProviderT<marshaller_type>>()
        ),
        "registerMarshaller(): a marshaller for the item type ",
        marshallerKey<item_type>(),
        " is registered already (one problem per process)"
    );
}

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
