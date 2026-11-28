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

#include "geneva/GModuleLoader.hpp"

// Standard headers go here
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>

// Boost headers go here
#include <boost/core/demangle.hpp>

// Geneva headers go here
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GModuleLoader.hpp"
#include "common/GModuleManifest.hpp"
#include "common/GProviderT.hpp"
#include "geneva/GMarshallerPlugin.hpp" // GMarshallerProviderPtr -- a marshaller's holder
#include "geneva/GMarshallerSetup.hpp"  // marshallerProviderStore() -- the marshallers' store
#include "geneva/oa/GFactoryStore.hpp"  // oaFactoryStore() -- the algorithms' store
#include "geneva/oa/GOAPlugin.hpp"      // GOAProviderPtr -- the OA contribution's void* holder type

namespace Gem::Geneva {

namespace {

using Gem::Common::GContributionContext;
using Gem::Common::GContributionHandler;
using Gem::Common::takeContribution;

/** @brief The handler of a store kind (Gem::Common::storeContributionHandler()) that counts
 *  what it took.
 *  @tparam ptr_type The pointer the kind's factory allocates
 *  @param kind The kind
 *  @param noun What a contribution of the kind is
 *  @param store The kind's store
 *  @param count Where the contributions taken are counted
 *  @return The handler */
template <typename ptr_type, typename store_type>
GContributionHandler countingStoreHandler(
    const char *kind,
    const char *noun,
    std::shared_ptr<store_type> store,
    std::uint32_t &count
) {
    GContributionHandler handler =
        Gem::Common::storeContributionHandler<ptr_type>(kind, noun, std::move(store));
    handler.take =
        [take = std::move(handler.take),
         &count](const GemContribution &contribution, const GContributionContext &context) {
            take(contribution, context);
            ++count;
        };
    return handler;
}

} // namespace

/******************************************************************************/
/**
 * The record of what was taken is a capture of the handlers, which live as long as their caller
 * keeps them.
 */
std::vector<GContributionHandler> genevaContributionHandlers(LoadedModule &taken) {
    return {
        {.kind = INDIVIDUAL_CONTRIBUTION_KIND,
         .noun = "individual",
         .check =
             [&taken, seen = std::make_shared<std::filesystem::path>()](
                 const GemContribution & /*contribution*/,
                 const GContributionContext &context
             ) {
                 // a second individual: in another module, or twice in this one
                 const bool twice = *seen == context.path;
                 *seen = context.path;
                 if(taken.individual or twice) {
                     throw Gem::Common::gem_exception(
                         Gem::Common::g_error_streamer()
                         << "The module " << context.description
                         << " contributes a second individual;"
                         << " a program has one optimization problem." << '\n'
                     );
                 }
             },
         .take =
             [&taken](const GemContribution &contribution, const GContributionContext &context) {
                 taken.individual =
                     takeContribution<GIndividualFactoryPtr>(contribution, context, "individual");
                 taken.individual_module = context.path;
             }},
        countingStoreHandler<GOAProviderPtr>(
            OA_CONTRIBUTION_KIND,
            "optimization algorithm",
            oaFactoryStore(),
            taken.oa_count
        ),
        countingStoreHandler<GMarshallerProviderPtr>(
            MARSHALLER_CONTRIBUTION_KIND,
            "GPU marshaller",
            Gem::Courtier::GPU::marshallerProviderStore(),
            taken.marshaller_count
        ),
    };
}

/******************************************************************************/
/**
 * Loads a module into a Geneva program with Geneva's handlers.
 */
LoadedModule loadModule(const std::filesystem::path &module_path) {
    LoadedModule result;
    Gem::Common::loadModule(module_path, genevaContributionHandlers(result));
    return result;
}

/******************************************************************************/

} /* namespace Gem::Geneva */
