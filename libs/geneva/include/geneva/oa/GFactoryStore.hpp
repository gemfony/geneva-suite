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
#include "geneva/GNamespaceAliases.hpp"

// Standard header files go here
#include <algorithm>
#include <ranges>
#include <string>
#include <vector>

// Boost header files go here

// Geneva headers go here
#include "common/GProviderStoreT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

// A global store for optimization-algorithm providers. A provider here IS the algorithm's
// config-file-driven factory (GOAFactoryT implements Gem::Common::GProviderT), so every provide() call
// produces a freshly configured algorithm. This is the optimization-algorithm instantiation of the shared
// common/ provider-store template.
using GOAStore = Gem::Common::GProviderStoreT<OA::GOptimizationAlgorithmBase>;
/**
 * @brief Returns the global optimization-algorithm-provider store singleton.
 *
 * @return A shared pointer to the singleton store mapping keys to
 *         optimization-algorithm providers (never nullptr)
 */
[[nodiscard]] inline std::shared_ptr<GOAStore::STYPE> oaFactoryStore() {
    return GOAStore::instance();
}

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief The handle an optimization-algorithm factory is registered and stored under: a provider over the
 * algorithm base. Every GOAFactoryT<GOptimizationAlgorithmBase> subclass IS one, so a module hands the
 * loader its factory and the loader never learns the concrete algorithm type.
 */
using GOAProviderPtr = std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>>;

/******************************************************************************/
/**
 * @brief THE registration of an optimization algorithm: its factory joins oaFactoryStore() under
 * its own mnemonic, once.
 *
 * A built-in algorithm registers here at static-init time, through GInitializerT. A runtime-loaded
 * algorithm module makes the same registration at dlopen time, through the handler every store kind
 * of module shares (Gem::Common::storeContributionHandler(), which turns a taken mnemonic into a
 * diagnostic naming the module): the same object, the same key, the same refusal. Nothing else
 * writes to oaFactoryStore().
 *
 * @param provider The algorithm's factory, as the provider handle the store holds (must not be empty)
 * @return true if the algorithm was registered, false if its mnemonic was already taken
 */
// clang-format off
//! [geneva.oa.registration#1]
[[nodiscard]] inline bool
registerOptimizationAlgorithm(const GOAProviderPtr &provider) {
    return oaFactoryStore()->setOnce(provider->getMnemonic(), provider);
}
//! [geneva.oa.registration#1]
// clang-format on

/******************************************************************************/
/**
 * @brief The text that lists the mnemonics of the available algorithms, for a refusal that names
 * an unknown one
 *
 * @return "The available algorithms are: ..." and where those of a module come from, two lines
 */
[[nodiscard]] inline std::string availableAlgorithms() {
    std::vector<std::string> available = oaFactoryStore()->keys();
    std::ranges::sort(available);
    return "The available algorithms are: " +
           (available | std::views::join_with(std::string(", ")) | std::ranges::to<std::string>()) +
           "\n(an algorithm of a module is available once the module is given with --module).\n";
}

/******************************************************************************/

} /* namespace Gem::Geneva */
