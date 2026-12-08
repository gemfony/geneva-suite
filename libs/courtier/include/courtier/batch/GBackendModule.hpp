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
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>

// Geneva headers
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GModuleLoader.hpp" // GContributionHandler, storeContributionHandler()
#include "common/GModuleManifest.hpp"
#include "common/GProviderStoreT.hpp"
#include "common/GTypeToStringT.hpp"
#include "courtier/batch/GEvaluationBackendIT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief The kind of a module contribution that carries an evaluation backend: a name with the
 * prefix of the library that handles it (common/GModuleManifest.hpp). A change to the interface
 * of GEvaluationBackendIT or of BatchView bumps GEM_MODULE_ABI_VERSION.
 */
inline constexpr const char *BACKEND_CONTRIBUTION_KIND = "courtier.backend";

/**
 * @brief What a backend contribution hands over: the provider of a backend of one scalar, the
 * type the backend registry of that scalar holds
 * @tparam scalar_type The scalar of the backend (float or double)
 */
template <typename scalar_type>
using GBackendProviderPtrT =
    std::shared_ptr<Gem::Common::GProviderT<GEvaluationBackendIT<scalar_type>>>;

/******************************************************************************/
/**
 * @brief The manifest of a backend module: one contribution, the backend @p backend_type under
 * the name its name() gives, for the scalar it is built for. A backend module -- a third party's
 * FPGA, a cluster's queue -- is one source file with one entry point:
 * @code
 *   extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
 *       return Gem::Courtier::Batch::backendManifest<MyBackend>();
 *   }
 * @endcode
 * Loaded with --module, the backend joins the backend registry of its scalar before the batch
 * consumer is built, and the key "backend" of the batch consumer's configuration names it as it
 * names a shipped one. A backend that serves both scalars is two contributions of a manifest the
 * module assembles itself (common/GModuleManifest.hpp).
 * @tparam backend_type A default-constructible GEvaluationBackendIT whose constructor does no work
 *         (the work is initialize()'s)
 * @return The module's process-lifetime manifest
 */
template <typename backend_type>
const GemModuleManifest *backendManifest() {
    using scalar_type = backend_type::value_type;
    static const std::string NAME = backend_type().name();
    return Gem::Common::singleContributionManifest<GBackendProviderPtrT<scalar_type>>(
        BACKEND_CONTRIBUTION_KIND,
        NAME,
        [] { return std::make_shared<GBackendProviderT<backend_type>>(); },
        typeid(scalar_type).name()
    );
}

/******************************************************************************/
/**
 * @brief The handler of backend contributions (Gem::Common::loadModule()). The contribution's
 * subject names its scalar; a backend for float joins the registry of float backends, one for
 * double that of double backends, with the checks of every store kind
 * (Gem::Common::storeContributionHandler(): a name, not taken yet). Any other subject is refused
 * before anything of the module is called.
 * @return The handler
 */
inline Gem::Common::GContributionHandler backendContributionHandler() {
    using Gem::Common::GContributionContext;
    using Gem::Common::GContributionHandler;
    constexpr std::string_view NOUN = "evaluation backend";
    const auto stores = std::make_shared<const std::array<GContributionHandler, 2>>(std::array{
        Gem::Common::storeContributionHandler<GBackendProviderPtrT<double>>(
            BACKEND_CONTRIBUTION_KIND,
            std::string(NOUN),
            backendProviderStore<double>()
        ),
        Gem::Common::storeContributionHandler<GBackendProviderPtrT<float>>(
            BACKEND_CONTRIBUTION_KIND,
            std::string(NOUN),
            backendProviderStore<float>()
        )
    });
    // The handler of the contribution's scalar
    const auto of = [stores](
                        const GemContribution &contribution,
                        const GContributionContext &context
                    ) -> const GContributionHandler & {
        const std::string_view subject =
            contribution.subject != nullptr ? contribution.subject : std::string_view();
        if(subject == typeid(double).name()) {
            return (*stores)[0];
        }
        if(subject == typeid(float).name()) {
            return (*stores)[1];
        }
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The module " << context.description << " contributes an evaluation backend for "
            << (subject.empty() ? std::string("no scalar (its subject is null)")
                                : "the values " + Gem::Common::typeName(contribution.subject))
            << "; a backend evaluates float or double values." << '\n'
        );
    };
    return {
        .kind = BACKEND_CONTRIBUTION_KIND,
        .noun = std::string(NOUN),
        .check =
            [of](const GemContribution &contribution, const GContributionContext &context) {
                of(contribution, context).check(contribution, context);
            },
        .take =
            [of](const GemContribution &contribution, const GContributionContext &context) {
                of(contribution, context).take(contribution, context);
            }
    };
}

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
