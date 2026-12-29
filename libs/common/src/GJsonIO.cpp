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

#include "common/GJsonIO.hpp"

// Standard library headers used directly in this translation unit
#include <algorithm>
#include <cstddef>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// Boost headers used directly in this translation unit
#include <boost/json/kind.hpp>
#include <boost/json/parse.hpp>
#include <boost/json/parse_options.hpp>
#include <boost/json/serialize.hpp>

// Other Geneva headers whose symbols are used directly
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp" // loadTextDataFromFile(), replaceFileAtomically()
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"

namespace {

/******************************************************************************/
/**
 * The parse options used for every JSON document read through these helpers. Comments and trailing
 * commas are tolerated so that hand-edited configuration files remain forgiving, and numbers are
 * parsed with full precision so a floating-point value round-trips exactly.
 *
 * @return The shared parse options
 */
boost::json::parse_options gemParseOptions() {
    boost::json::parse_options opts;
    opts.allow_comments = true;
    opts.allow_trailing_commas = true;
    opts.numbers = boost::json::number_precision::precise;
    return opts;
}

/******************************************************************************/
/**
 * Recursively writes @p jv to @p os with a four-space indent, placing every object member and every
 * array element on its own line. Empty objects/arrays are emitted compactly. Scalars are rendered by
 * Boost.JSON's own serializer (correct string escaping and shortest-round-trip numbers).
 *
 * @param os The stream to write to
 * @param jv The JSON value to serialize
 * @param depth The current indentation depth (number of four-space levels)
 */
void prettyPrintImpl(std::ostream &os, boost::json::value const &jv, std::size_t depth) {
    constexpr std::size_t INDENT_WIDTH = 4;
    const std::string pad(depth * INDENT_WIDTH, ' ');
    const std::string child_pad((depth + 1) * INDENT_WIDTH, ' ');

    switch(jv.kind()) {
    case boost::json::kind::object: {
        boost::json::object const &obj = jv.get_object();
        if(obj.empty()) {
            os << "{}";
            break;
        }
        os << "{\n";
        bool first = true;
        for(auto const &member : obj) {
            if(not first) {
                os << ",\n";
            }
            first = false;
            os << child_pad << boost::json::serialize(member.key()) << ": ";
            prettyPrintImpl(os, member.value(), depth + 1);
        }
        os << '\n' << pad << '}';
        break;
    }
    case boost::json::kind::array: {
        boost::json::array const &arr = jv.get_array();
        if(arr.empty()) {
            os << "[]";
            break;
        }
        os << "[\n";
        bool first = true;
        for(auto const &element : arr) {
            if(not first) {
                os << ",\n";
            }
            first = false;
            os << child_pad;
            prettyPrintImpl(os, element, depth + 1);
        }
        os << '\n' << pad << ']';
        break;
    }
    default:
        // string / int64 / uint64 / double / bool / null: let Boost.JSON render the scalar token.
        os << boost::json::serialize(jv);
        break;
    }
}

/******************************************************************************/
/**
 * The end of a comment or a text of a document whose syntax is known to be right
 *
 * @param text The document
 * @param begin The position of the comment's first '/' or of the text's opening quote
 * @return The position of the last character of the comment, or of the closing quote
 */
std::size_t endOfCommentOrText(std::string_view text, std::size_t begin) {
    if(text[begin] == '/') {
        return text[begin + 1] == '/' ? std::min(text.find('\n', begin), text.size())
                                      : text.find("*/", begin + 2) + 1;
    }
    std::size_t end = begin + 1;
    while(text[end] != '"') {
        end += text[end] == '\\' ? 2 : 1;
    }
    return end;
}

/******************************************************************************/
/**
 * Refuses a document with a key that stands twice in one object: of the two, Boost.JSON silently
 * keeps the last. The text has been parsed, so its syntax is known to be right: outside of texts and
 * comments a colon follows a key only.
 *
 * @param text The document
 * @param context Where the document comes from, for the error message
 * @throws GException naming the key and the line of its second place
 */
void refuseRepeatedKeys(std::string_view text, std::string_view context) {
    std::vector<std::set<std::string_view>> objects; // the keys of the objects open at this place
    std::string_view last_text;
    // Counted along the way: checkThat() is handed its message on every call, also when it holds
    std::size_t line = 1;
    for(std::size_t i = 0; i < text.size(); ++i) {
        char const c = text[i];
        if(c == '\n') {
            ++line;
        }
        else if(c == '{') {
            objects.emplace_back();
        }
        else if(c == '}') {
            objects.pop_back();
        }
        else if(c == '/' || c == '"') {
            std::size_t const begin = i;
            i = endOfCommentOrText(text, begin);
            if(c == '"') {
                last_text = text.substr(begin + 1, i - begin - 1);
            }
            else {
                line += std::ranges::count(text.substr(begin, i - begin + 1), '\n');
            }
        }
        else if(c == ':') {
            Gem::Common::checkThat(
                objects.back().insert(last_text).second,
                "The key \"",
                last_text,
                "\" stands twice in one object of ",
                context,
                ", the second time in line ",
                line
            );
        }
    }
}

} /* anonymous namespace */

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief Parses a JSON document held in a string, tolerating comments and trailing commas.
 *
 * @param text The JSON text to parse
 * @param context An optional description of the source (used only in the error message)
 * @param non_finite Whether NaN, Infinity and -Infinity are read as numbers
 * @return The parsed JSON value
 */
boost::json::value
parseJsonString(std::string_view text, std::string_view context, NonFiniteNumbers non_finite) {
    boost::json::parse_options opts = gemParseOptions();
    opts.allow_infinity_and_nan = non_finite == NonFiniteNumbers::ACCEPT;
    std::error_code ec;
    boost::json::value result = boost::json::parse(text, ec, {}, opts);
    if(ec) {
        throw GException(
            GErrorStreamer() << "Could not parse JSON"
                             << (context.empty() ? std::string()
                                                 : (std::string(" from ") + std::string(context)))
                             << ": " << ec.message() << '\n'
        );
    }
    return result;
}

/******************************************************************************/
/**
 * @brief Reads and parses a JSON document from a file, tolerating comments and trailing commas.
 *
 * @param path The path of the JSON file to read
 * @return The parsed JSON value
 * @throws GException if the file cannot be read or parsed, or a key stands twice in one object
 */
boost::json::value parseJsonFile(std::filesystem::path const &path) {
    std::string const text = loadTextDataFromFile(path);
    boost::json::value document = parseJsonString(text, path.string());
    refuseRepeatedKeys(text, path.string());
    return document;
}

/******************************************************************************/
/**
 * @brief Writes @p jv to @p os as indented JSON, one object member / array element per line.
 *
 * @param os The stream to write to
 * @param jv The JSON value to serialize
 */
void prettyPrintJson(std::ostream &os, boost::json::value const &jv) {
    prettyPrintImpl(os, jv, 0);
}

/******************************************************************************/
/**
 * @brief Returns @p jv as an indented JSON string.
 *
 * @param jv The JSON value to serialize
 * @return The indented JSON representation
 */
std::string prettyPrintJson(boost::json::value const &jv) {
    std::ostringstream oss;
    prettyPrintImpl(oss, jv, 0);
    return oss.str();
}

/******************************************************************************/
/**
 * @brief Writes @p jv to @p path as indented JSON, terminated by a single newline, through
 * replaceFileAtomically(): the file holds the whole document or is left as it was.
 *
 * @param path The file to write
 * @param jv The JSON value to serialize
 */
void writeJsonFile(std::filesystem::path const &path, boost::json::value const &jv) {
    replaceFileAtomically(
        path,
        [&jv](std::ostream &os) {
            prettyPrintImpl(os, jv, 0);
            os << '\n';
        },
        "writeJsonFile(" + path.string() + ")"
    );
}

/******************************************************************************/
/**
 * @brief Overlays override values onto a generated configuration document, in place.
 *
 * @param base The generated configuration value to overlay onto (modified in place)
 * @param overrides An object mapping parameter/group names to replacement values
 */
void applyConfigOverrides(boost::json::value &base, boost::json::value const &overrides) {
    if(not overrides.is_object()) {
        throw GException(
            GErrorStreamer() << "The override document must be a JSON object, but is of kind "
                             << boost::json::to_string(overrides.kind()) << '\n'
        );
    }
    if(not base.is_object()) {
        throw GException(
            GErrorStreamer()
            << "The configuration to overlay onto must be a JSON object, but is of kind "
            << boost::json::to_string(base.kind()) << '\n'
        );
    }

    boost::json::object &base_obj = base.get_object();
    for(auto const &member : overrides.get_object()) {
        std::string_view const key = member.key();
        boost::json::value const &override_value = member.value();

        auto *const it = base_obj.find(key);
        if(it == base_obj.end()) {
            throw GException(
                GErrorStreamer() << "The override names the parameter \"" << key
                                 << "\", which the configuration"
                                 << " does not contain (a stale or mistyped override)." << '\n'
            );
        }

        boost::json::value &target = it->value();
        auto const *const value =
            target.is_object() ? target.get_object().if_contains("value") : nullptr;
        // The value of a parameter is never an object: one under "value" is a parameter of that name
        if(value != nullptr && not value->is_object()) {
            // A parameter node: replace only its value, leaving the code-owned default/comment.
            target.get_object()["value"] = override_value;
        }
        else if(target.is_object() && override_value.is_object()) {
            // A group node: recurse into it with the nested override object.
            applyConfigOverrides(target, override_value);
        }
        else {
            throw GException(
                GErrorStreamer()
                << "The override for \"" << key << "\" does not match the structure of the"
                << " configuration (neither a parameter node nor a group with a nested override)."
                << '\n'
            );
        }
    }
}

/******************************************************************************/
/**
 * The configuration files of a directory with overrides applied (see the declaration).
 *
 * @param directory The configuration directory
 * @param overrides File name -> overrides of that file
 * @return File name and indented JSON text of each file
 * @throws GException if a file cannot be read, an override does not fit its file, or an override
 *         names a file the directory does not hold
 */
std::vector<std::pair<std::filesystem::path, std::string>> configFilesWithOverrides(
    std::filesystem::path const &directory,
    boost::json::object const &overrides
) {
    std::vector<std::pair<std::filesystem::path, std::string>> files;
    std::set<std::string> found;
    for(auto const &entry : std::filesystem::directory_iterator(directory)) {
        if(entry.path().extension() != ".json") {
            continue;
        }
        std::string const name = entry.path().filename().string();
        boost::json::value doc = parseJsonFile(entry.path());
        if(auto const *const override_doc = overrides.if_contains(name)) {
            applyConfigOverrides(doc, *override_doc);
            found.insert(name);
        }
        files.emplace_back(name, prettyPrintJson(doc));
    }
    for(auto const &member : overrides) {
        checkThat(
            found.contains(std::string(member.key())),
            "The configuration directory ",
            directory.string(),
            " holds no ",
            std::string(member.key())
        );
    }
    return files;
}

/******************************************************************************/

} /* namespace Gem::Common */
