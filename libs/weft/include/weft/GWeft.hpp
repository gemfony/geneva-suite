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

// Standard header files go here
#include <string_view>

/**
 * @file GWeft.hpp
 * @brief Umbrella header and library identity for Weft, the standalone
 * serialization engine.
 *
 * @mainpage Weft — a self-contained C++23 serialization engine
 *
 * Weft (German @e Schussfaden — the weft thread woven through the warp) is the
 * foundation layer of the Geneva library collection: a small, dependency-free
 * serialization engine that other libraries are woven onto. It provides
 *
 *   - an intrusive or non-intrusive @c serialize contract (a member @c serialize
 *     reachable through @c Gem::Weft::GAccess, or a free @c gem_archive_serialize
 *     found by ADL);
 *   - two value codecs — a compact little-endian binary codec
 *     (@ref Gem::Weft::GBinaryOArchive / @ref Gem::Weft::GBinaryIArchive) and a
 *     human-readable JSON codec (@ref Gem::Weft::GJsonOArchive /
 *     @ref Gem::Weft::GJsonIArchive);
 *   - numbers in little-endian byte order for any binary format
 *     (@ref Gem::Weft::appendLittleEndian, @ref Gem::Weft::readLittleEndian);
 *   - whether a text is valid UTF-8 (@ref Gem::Weft::isUtf8, @ref Gem::Weft::forEachUtf8);
 *   - pointers to a polymorphic hierarchy, archived as the dynamic type of the object
 *     through the registry of its hierarchy (@ref Gem::Weft::GPolymorphicRegistryT,
 *     @ref GEM_REGISTER_ARCHIVABLE);
 *   - its own tiny error facility (@ref Gem::Weft::GWeftException).
 *
 * Weft depends on nothing beyond the C++23 standard library, Boost.JSON for the
 * JSON codec, Boost.Core (header-only) for the readable type names in the
 * registry's messages and Boost.Locale's header for UTF-8, so it can be reused outside Geneva. This umbrella
 * header pulls in the whole public surface.
 */

// Weft header files go here
#include "weft/GArchive.hpp"
#include "weft/GArchivePolymorphic.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GByteOrder.hpp"
#include "weft/GJsonArchive.hpp"
#include "weft/GPolymorphicRegistryT.hpp"
#include "weft/GTemplateInstance.hpp"
#include "weft/GUtf8.hpp"
#include "weft/GWeftError.hpp"

namespace Gem::Weft {

/******************************************************************************/
/**
 * @brief Returns the Weft library version as a human-readable string, a view of a
 * string literal (valid for the whole run of the program).
 *
 * The library's sources are this function, the hexadecimal text of a @c long
 * @c double for a standard library without an exact @c std::to_chars, and the JSON
 * form of a text that is no UTF-8; the codecs
 * and the registry are header-only templates.
 */
[[nodiscard]] std::string_view version();

/******************************************************************************/

} // namespace Gem::Weft
