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

class GParserBuilder;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A common provisioning interface for the mnemonic-keyed global stores. The
 * objects of such a store are looked up by mnemonic and then asked to hand out a
 * usable object via provide(). Providers come in two flavours, which differ only
 * in how provide() is implemented:
 *
 *  - a provider that wraps a config-file-driven factory produces a freshly
 *    configured object on every call (many instances per run);
 *  - a provider that wraps a single prototype instance returns that same instance
 *    on every call (one instance per run, used in place).
 *
 * The remaining methods (getMnemonic / getName / addCLOptions) expose metadata
 * and command-line options without producing an object, which is what the help
 * output and option parsing need.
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
     * @brief Hands out a usable object (produced or prototype, depending on the flavour)
     * @return A usable object of type T (a freshly produced instance or a shared prototype)
     */
    virtual std::shared_ptr<T> provide() = 0;
    /**
     * @brief The mnemonic this provider is registered under
     * @return The short mnemonic key used to look this provider up in the global store
     */
    [[nodiscard]] virtual std::string getMnemonic() const = 0;
    /**
     * @brief A human-readable name, for help output (produces no object)
     * @return The provider's descriptive name
     */
    [[nodiscard]] virtual std::string getName() const = 0;
    /**
     * @brief Registers the provided object's command-line options (produces no object); an option
     * that only --showAll lists is hidden (GCLParsableI::setHidden())
     * @param gpb The parser of the program's command line
     */
    virtual void addCLOptions(GParserBuilder &gpb) = 0;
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
 * @c GSingletonT wrapping a @c GGlobalOptionsT (the sanctioned keyed store over
 * @c GThreadSafeKeyedStoreT, Inv 2) of @c GProviderT<T> handles. Each provider self-registers under its
 * mnemonic at static init and hands out a usable @c T on @c provide() (see @c GProviderT for the two
 * flavours -- a config-driven factory, or a shared prototype). A library that needs a registry of
 * named providers instantiates THIS template rather than building a bespoke store; a provider with
 * an interface of its own (not @c provide()) names it as @p provider_type. It is defined here,
 * beside the interface whose storeWitness() names it; common/GProviderStoreT.hpp is the header
 * its users include.
 *
 * @par The three-store rule (binding)
 * There are exactly three store shapes in @c common/, and any new "registry", "global constant" or
 * process-global slot must be an instantiation of one of them, never a hand-rolled fourth:
 *  - @c GProviderStoreT<T> (this) -- a mutable, keyed, iterable map of named providers;
 *  - @c Gem::Common::Concurrency::GLoadOnceCellT<T> -- one load-once-then-immutable payload; and
 *  - @c Gem::Common::Concurrency::GMutableCellT<T> -- one mutable slot that may be set, replaced and
 *    cleared at any time.
 * Growing a bespoke registry (a table + switch, an ad-hoc mutex + map), a bespoke load-once constant (a
 * hand-rolled @c once_flag + @c atomic) or a bespoke global slot (a mutex + pointer) instead of these is an
 * Inv-2 violation. The keyed shape is the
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
