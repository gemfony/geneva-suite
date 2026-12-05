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
#include "common/GGlobalDefines.hpp" // GEM_VERSION (the ABI token)

// Standard headers go here
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

// Boost headers go here
#include <boost/config.hpp> // BOOST_SYMBOL_EXPORT

// Geneva headers go here
#include "common/GFactoryT.hpp"
#include "common/GModuleManifest.hpp" // the unified module manifest (GemCompat + contributions)
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief The kind of a module contribution that carries an individual: a name with
 * the prefix of the library that handles it (common/GModuleManifest.hpp).
 */
inline constexpr const char *INDIVIDUAL_CONTRIBUTION_KIND = "geneva.individual";

/******************************************************************************/
/**
 * @brief The factory type a module hands back: the same content-creator type
 * GOptimizer::registerContentCreator accepts, so a loaded problem is indistinguishable from a
 * compiled-in one downstream.
 */
using GIndividualFactoryPtr = std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>>;

/** @brief The compile-time fixed string NTTP the manifest helpers use (shared, in common). */
using Gem::Common::GFixedString;

/******************************************************************************/
/**
 * @brief Builds the module manifest for a runtime-loadable individual, entirely in C++ (no macro).
 *
 * A loadable individual's source hand-writes ONE small entry point that delegates here:
 * @code
 *   extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
 *       return Gem::Geneva::individualManifest<Gem::Geneva::Genome::GIndividualFactoryT<MyProblem>>();
 *   }
 * @endcode
 * The factory then reads ./config/\<class_name\>.json, and the module is named after the class_name
 * (a factory of GIndividualFactoryT); both can be given instead:
 * individualManifest<factory_type, "./config/other.json", "OtherName">().
 * The @c extern @c "C" wrapper is irreducible: the loader resolves the fixed, unmangled symbol
 * @c gem_module_manifest via a dlsym-style lookup, which no template can synthesize. Everything else is
 * this typed template.
 *
 * The returned manifest carries this module's @c GemCompat fingerprint (which the loader validates BEFORE
 * touching any C++ contribution) and a single INDIVIDUAL contribution whose factory thunk hands back a
 * heap-allocated content-creator factory as a @c void* (so the boundary stays plain C); the loader
 * moves-from and deletes it. The statics live for the process; the .so is kept resident by the loader. The
 * individual registers itself for archives (GGenomeT) when the module is loaded; this function adds
 * nothing to that.
 *
 * @tparam factory_type The content-creator factory (a GFactoryT<GGenome>, e.g.
 *         GIndividualFactoryT<MyProblem>)
 * @tparam CONFIG The factory's configuration-file path (a string literal), passed to its
 *         constructor; empty: the factory's default constructor (./config/\<class_name\>.json)
 * @tparam NAME   The module/contribution name, for diagnostics (a string literal); empty: the
 *         class_name of the factory's individual_type
 * @return A pointer to this module's process-lifetime manifest
 */
template <typename factory_type, GFixedString CONFIG = "", GFixedString NAME = "">
const GemModuleManifest *individualManifest() {
    constexpr bool CONFIG_GIVEN = CONFIG.c_str()[0] != '\0';
    constexpr bool NAME_GIVEN = NAME.c_str()[0] != '\0';
    std::string_view name;
    if constexpr(NAME_GIVEN) {
        name = NAME.c_str();
    }
    else {
        name = factory_type::individual_type::class_name;
    }
    // CONFIG is a template-parameter object, usable without a capture
    return Gem::Common::singleContributionManifest<GIndividualFactoryPtr>(
        INDIVIDUAL_CONTRIBUTION_KIND,
        name,
        [] {
            if constexpr(CONFIG_GIVEN) {
                return std::make_shared<factory_type>(CONFIG.c_str());
            }
            else {
                return std::make_shared<factory_type>();
            }
        }
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva */

/******************************************************************************/
