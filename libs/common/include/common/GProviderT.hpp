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

// Geneva headers go here
#include "common/GGlobalOptionsT.hpp"
#include "common/GSingletonT.hpp"

namespace Gem::Common {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A common provisioning interface for the mnemonic-keyed global stores. The
 * objects of such a store are looked up by mnemonic and then asked for an object via
 * provide(). Every call makes a new one, which the caller owns alone: two runs that ask one
 * provider never work on the same object.
 *
 * The remaining methods (mnemonic / name) expose metadata without producing
 * an object, which is what the help output needs.
 *
 * @tparam T The type of object handed out by provide()
 */
template <typename T>
class GProviderT { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /** @brief The default constructor */
    GProviderT() = default;
    /** @brief The (defaulted) destructor */
    virtual ~GProviderT() = default;

    /**
     * @brief Makes a new object, ready for use (e.g. configured from its configuration file)
     * @return The object, owned by the caller alone
     */
    virtual std::unique_ptr<T> provide() = 0;
    /**
     * @brief The mnemonic this provider is registered under
     * @return The short mnemonic key used to look this provider up in the global store
     */
    [[nodiscard]] virtual std::string mnemonic() const = 0;
    /**
     * @brief A human-readable name, for help output (produces no object)
     * @return The provider's descriptive name
     */
    [[nodiscard]] virtual std::string name() const = 0;
    /**
     * @brief The store of this provider's kind (GProviderStoreT<T>) as the provider's own code sees
     * it. A module whose code sees another store than the program (the program is not linked with
     * exported symbols) is refused by the handler of its kind (storeContributionHandler()).
     * @return The address of the store
     */
    [[nodiscard]] virtual const void *storeWitness() const;
};

/******************************************************************************/
/**
 * @brief A process-global, mnemonic-keyed registry of providers for an interface @c T.
 *
 * This is the single, reusable spelling of the "map of named providers" idiom: a
 * @c GSingletonT wrapping a @c GGlobalOptionsT (a keyed store over
 * @c GThreadSafeKeyedStoreT) of @c GProviderT<T> handles. Each provider self-registers under its
 * mnemonic at static init and makes a new @c T on @c provide(). A library that needs a registry of
 * named providers instantiates THIS template rather than building a bespoke store; a provider with
 * an interface of its own (not @c provide()) names it as @p provider_type. It is defined here,
 * beside the interface whose storeWitness() names it; common/GProviderStoreT.hpp is the header
 * its users include.
 *
 * The keyed store it holds satisfies the
 * KeyedStore concept (@c common/concurrency/GStoreCommon.hpp), which @c GGlobalOptionsT static_asserts.
 *
 * @tparam T The interface type the registered providers hand out (e.g. an optimization-algorithm base)
 * @tparam provider_type The providers' interface; GProviderT<T> unless the providers have one of
 *         their own (a user such as courtier's consumer catalogue)
 */
template <typename T, typename provider_type = GProviderT<T>>
using GProviderStoreT = GSingletonT<GGlobalOptionsT<std::shared_ptr<provider_type>>>;

/******************************************************************************/
/**
 * @brief Returns the process-global provider store for interface @c T (created on first access).
 *
 * @tparam T The interface type the registered providers hand out
 * @return A shared pointer to the singleton keyed provider store (never nullptr)
 */
template <typename T>
[[nodiscard]] inline std::shared_ptr<typename GProviderStoreT<T>::STYPE> providerStore() {
    return GProviderStoreT<T>::instance();
}

/******************************************************************************/

template <typename T>
const void *GProviderT<T>::storeWitness() const {
    return providerStore<T>().get();
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Common */
