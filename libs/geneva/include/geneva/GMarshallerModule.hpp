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

// Standard headers go here
#include <memory>
#include <string>

// Boost headers go here
#include <boost/config.hpp> // BOOST_SYMBOL_EXPORT

// Geneva headers go here
#include "common/GModuleManifest.hpp" // the unified module manifest (GemCompat + contributions)
#include "courtier/batch/GMarshallerProviderT.hpp" // the marshaller store and its providers
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief The kind of a module contribution that carries a marshaller for the batch consumer: a
 * name with the prefix of the library that handles it (common/GModuleManifest.hpp).
 */
inline constexpr const char *MARSHALLER_CONTRIBUTION_KIND = "geneva.marshaller";

/******************************************************************************/
/**
 * @brief The type a loaded marshaller contribution hands back: a provider of a marshaller for
 * Geneva's item type, the exact provider type the marshaller store of @c GGenome holds. The module
 * builds it (where the concrete marshaller type is known) and the loader registers it type-erased,
 * so the loader stays free of the concrete marshaller.
 */
using GMarshallerProviderPtr =
    std::shared_ptr<Gem::Courtier::Batch::GMarshallerProviderIT<Gem::Geneva::Genome::GGenome>>;

/******************************************************************************/
/**
 * @brief The name of a marshaller contribution: the key of the marshaller store of @c GGenome
 * (courtier's marshallerKey()), for a module that assembles its manifest by hand
 * @return The name, with static storage duration
 */
[[nodiscard]] inline const char *marshallerContributionName() {
    static const std::string NAME =
        Gem::Courtier::Batch::marshallerKey<Gem::Geneva::Genome::GGenome>();
    return NAME.c_str();
}

/******************************************************************************/
/**
 * @brief Builds the module manifest for a runtime-loadable marshaller, entirely in C++ (no macro).
 *
 * The marshaller analogue of @c oaManifest(). A loadable marshaller's source hand-writes ONE small
 * entry point that delegates here:
 * @code
 *   extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
 *       return Gem::Geneva::marshallerManifest<MyMarshaller>();
 *   }
 * @endcode
 * The @c extern @c "C" wrapper is irreducible (the loader resolves the fixed, unmangled symbol
 * @c gem_module_manifest via dlsym); everything else is this typed template. A single module may
 * pack a marshaller contribution ALONGSIDE its individual contribution (append both to a
 * multi-entry manifest), so one @c .so carries both a problem and its evaluation adapter -- the
 * @c --individual @c foo.so @c --consumer @c batch case.
 *
 * Like an OA (and unlike a claim-once individual), a marshaller joins a shared store: the
 * contribution's factory thunk hands back a fully-built provider (as a @c GMarshallerProviderPtr
 * on the heap, the plain-C @c void* boundary); the loader moves it out and registers it into the
 * marshaller store of @c GGenome under its key (courtier's marshallerKey()). A second marshaller
 * -- compiled in, or from another module -- is a hard error: one problem per process means at
 * most one marshaller. Which backend evaluates the batch, and the backend's settings, are the
 * configuration files of the consumer and the backend, not the marshaller's.
 *
 * @tparam marshaller_type The concrete marshaller of @c GGenome (a @c GGenomeMarshallerT
 *         subclass); default-constructed by the provider
 * @return A pointer to this module's process-lifetime manifest
 */
template <typename marshaller_type>
const GemModuleManifest *marshallerManifest() {
    return Gem::Common::singleContributionManifest<GMarshallerProviderPtr>(
        MARSHALLER_CONTRIBUTION_KIND,
        marshallerContributionName(),
        [] {
            return std::make_shared<Gem::Courtier::Batch::GMarshallerProviderT<marshaller_type>>();
        }
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva */
