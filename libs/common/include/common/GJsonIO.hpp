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
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Boost headers go here
#include <boost/json/object.hpp>
#include <boost/json/value.hpp>

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief The JSON I/O facilities for every part of a program that reads or writes JSON.
 *
 * This is the single seam over Boost.JSON. It provides the two things Boost.JSON does not offer
 * out of the box:
 *
 *  - a filesystem-path-aware parser that accepts a lenient dialect (comments and
 *    trailing commas tolerated) and parses numbers with full round-trip precision, and
 *  - a pretty-printer that lays out every object member and every array element on its own line,
 *    so generated configuration files stay human-readable and hand-editable (in particular a
 *    `"comment"` array prints one comment line per line).
 *
 * Boost.JSON's own @c serialize() produces compact, single-line output with no pretty-printing,
 * which is why these helpers exist. A JSON producer that routes through prettyPrintJson() gets the
 * layout above; GParserBuilder's configuration writer does.
 */

/******************************************************************************/
/**
 * @brief Whether a parsed document may hold NaN, Infinity and -Infinity, which are no JSON but which
 * many programs write (Python's json.dump does so unasked)
 */
enum class NonFiniteNumbers : std::uint8_t {
    REFUSE, ///< The document is malformed (a configuration file)
    ACCEPT  ///< They are read as numbers (the results of another program)
};

/******************************************************************************/
/**
 * @brief Parses a JSON document held in a string, tolerating comments and trailing commas.
 *
 * Numbers are parsed with full precision so a floating-point value round-trips exactly. On a parse
 * error a Gem::Common::GException is thrown.
 */
boost::json::value parseJsonString(
    std::string_view text,
    std::string_view context = "",
    NonFiniteNumbers non_finite = NonFiniteNumbers::REFUSE
);

/******************************************************************************/
/**
 * @brief Reads and parses a JSON document from a file, tolerating comments and trailing commas.
 *
 * A thin convenience wrapper around the Boost.JSON parser: it accepts a std::filesystem::path (which
 * Boost.JSON's parser does not) and reports the file name on error. A key that stands twice in one
 * object is refused (a block copied by hand of which one copy was edited): Boost.JSON would keep the
 * last one without a word.
 */
boost::json::value parseJsonFile(std::filesystem::path const &path);

/******************************************************************************/
/**
 * @brief Writes @p jv to @p os as indented JSON, one object member / array element per line.
 *
 * Uses a four-space indent (the layout of the configuration files GParserBuilder writes). Empty
 * objects and arrays are emitted compactly (`{}` / `[]`). No trailing newline is appended (see
 * writeJsonFile()).
 */
void prettyPrintJson(std::ostream &os, boost::json::value const &jv);

/******************************************************************************/
/**
 * @brief Returns @p jv as an indented JSON string (see the streaming overload).
 */
std::string prettyPrintJson(boost::json::value const &jv);

/******************************************************************************/
/**
 * @brief Writes @p jv to @p path as indented JSON, terminated by a single newline.
 *
 * The file is replaced as a whole (replaceFileAtomically()): a reader sees the old file or the
 * new one, and a failed write (a full disk) leaves the old file and throws a GException. The
 * directory must exist; @p path is replaced, so a symbolic link there is replaced by a file.
 */
void writeJsonFile(std::filesystem::path const &path, boost::json::value const &jv);

/******************************************************************************/
/**
 * @brief Overlays override values onto a generated configuration document, in place.
 *
 * This is the merge step of the "configs derived from code + a handful of per-example overrides"
 * model: a binary emits its parameter defaults as a canonical configuration (every parameter a
 * node carrying @c "comment", @c "default" and @c "value"), and this helper then layers the small
 * set of intentional non-default values on top, keyed by parameter name.
 *
 * A configuration is a JSON object whose members are either **parameter nodes** (objects carrying a
 * @c "value" member that is no object itself) or **groups** (objects whose members are themselves
 * parameter nodes or nested groups, e.g. @c checkpoint; one of them may be called "value"). An override document mirrors that shape but carries, for
 * each parameter it changes, only the bare replacement value (a group is a nested object recursing
 * into it). For every key in @p overrides:
 *
 *  - if the matching node in @p base is a parameter node, its @c "value" is replaced by the override
 *    value (an array value is replaced wholesale); the code-owned @c "default" and @c "comment" are
 *    left untouched, so an override stays valid across future default/comment changes;
 *  - if it is a group and the override value is an object, the overlay recurses into it;
 *  - otherwise the override names a key the configuration does not contain, or its shape does not
 *    match the target node, and a Gem::Common::GException is thrown — a stale or mistyped
 *    override fails loudly rather than being silently ignored.
 */
void applyConfigOverrides(boost::json::value &base, boost::json::value const &overrides);

/******************************************************************************/
/**
 * @brief The configuration files of a directory with overrides applied: for a run of a program
 * with the configuration of another one and a few changes (a user such as Geneva's meta-optimizer
 * and its external post-optimizer)
 *
 * Every *.json file of @p directory is read; where @p overrides names it (a member of the file's
 * name, in the form of config-overrides.json), the overrides are applied with
 * applyConfigOverrides(). An override that names a file the directory does not hold is refused.
 * The result is each file's name and indented JSON text.
 */
[[nodiscard]] std::vector<std::pair<std::filesystem::path, std::string>> configFilesWithOverrides(
    std::filesystem::path const &directory,
    boost::json::object const &overrides
);

/******************************************************************************/

} /* namespace Gem::Common */
