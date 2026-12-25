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
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Boost headers go here
#include <boost/json/serialize.hpp>
#include <boost/json/value.hpp>

// The command-line part of the parser builder is in common/GCommandLineParser.hpp, which includes
// Boost.ProgramOptions; here only two of its classes are named.
// NOLINTBEGIN(readability-identifier-naming): Boost's names, not ours
namespace boost::program_options {
class options_description;
class variables_map;
} // namespace boost::program_options
// NOLINTEND(readability-identifier-naming)

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GDefaultValueT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GLogger.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GNumberOrAuto.hpp"
#include "weft/GTemplateInstance.hpp"

namespace Gem::Common {

// Forward declarations
class GParserBuilder;
class GCLParsableI; // common/GCommandLineParser.hpp
template <typename parameter_type>
class GCLReferenceParsableParameterT; // common/GCommandLineParser.hpp
namespace Detail {
template <typename parameter_type>
struct GCLCallBackOptionT; // below
} /* namespace Detail */

/******************************************************************************/
/**
 * Internal helpers shared by the file-parameter proxies for reading and writing the JSON
 * configuration format. A parameter node is a JSON object `{ "comment": [ ... ], "default": ...,
 * "value": ... }`; scalars are stored natively (arithmetic types as JSON numbers, an enumeration
 * as the JSON string of its name (gem_enum_names()), booleans as JSON bools, strings as JSON strings,
 * a duration with an integral count (IntegralDuration) as the JSON number of its count, in its
 * unit, a GNumberOrAuto as a JSON number or the string "auto", and other custom types as strings
 * via Gem::Common::to_string), and vectors / arrays
 * store their elements as JSON arrays under the "default"/"value" keys. A number or a boolean in
 * quotes is refused (cfgScalarFromJson()); an enumeration is read by its name or by its number
 * without quotes. Comments, and the "names" array of an enumeration's values, are write-only
 * decoration (regenerated from each proxy's registered comment and the name table on every write)
 * and are never read back.
 */
namespace Detail {

/******************************************************************************/
/** @brief A parameter type that is a text in the file: a std::string or a path */
template <typename T>
concept TextValue = std::is_same_v<T, std::string> || std::is_same_v<T, std::filesystem::path>;

/******************************************************************************/
/**
 * @brief Names, for an error text, what a configuration value of type T must be.
 * @tparam T The type of the value
 * @return "a boolean (true, false, 1 or 0)", "an integer from 0 to 255" (an 8-bit integer), "an
 * integer", "an integer >= 0", "a number", "one of the names A, B or C" (an enum, see
 * gem_enum_names()), the rule of a time limit (a duration, see checkedDuration()), "a path", "a text"
 * or "a value of its type"
 */
template <typename T>
std::string cfgExpectedValue() {
    if constexpr(std::is_same_v<T, bool>) {
        return "a boolean (true, false, 1 or 0)";
    }
    else if constexpr(std::is_same_v<T, std::int8_t> || std::is_same_v<T, std::uint8_t>) {
        return "an integer from " + std::to_string(+std::numeric_limits<T>::min()) + " to " +
               std::to_string(+std::numeric_limits<T>::max());
    }
    else if constexpr(std::is_integral_v<T> && std::is_unsigned_v<T>) {
        return "an integer >= 0";
    }
    else if constexpr(std::is_integral_v<T>) {
        return "an integer";
    }
    else if constexpr(std::is_floating_point_v<T>) {
        return "a number";
    }
    else if constexpr(NamedEnum<T>) {
        return "one of the names " + enumNameList<T>();
    }
    else if constexpr(IntegralDuration<T>) {
        return Detail::durationRule<T>();
    }
    else if constexpr(std::is_same_v<T, GHmsDuration>) {
        return R"(a time limit "hh:mm:ss" (or "mm:ss" or "ss"; the seconds to the millisecond))";
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        return "a number or \"auto\"";
    }
    else if constexpr(std::is_same_v<T, std::filesystem::path>) {
        return "a path";
    }
    else if constexpr(std::is_same_v<T, std::string>) {
        return "a text";
    }
    else {
        return "a value of its type";
    }
}

/******************************************************************************/
/**
 * @brief Parses an on-disk scalar string back into its parameter type (inverse of
 * Gem::Common::to_string()), with the collection's strict reader Gem::Common::parseWhole(): a value
 * that does not read as a whole as its type is refused, never read as far as it goes or wrapped around.
 * Besides parseWhole()'s cases, refused is a value the type's own reader fails on (a number that is
 * none of an enum's values, see gem_enum_names()).
 * @tparam T The scalar parameter type
 * @param s The string to parse
 * @param key The configuration key the value belongs to (named in the error text)
 * @return The parsed value
 * @throws GException if @p s is not a value of type T
 */
template <typename T>
T cfgScalarFromString(std::string const &s, std::string const &key) {
    std::optional<T> value = Gem::Common::parseWhole<T>(s);
    checkThat(
        value.has_value(),
        "The configuration entry \"",
        key,
        "\" has the value \"",
        s,
        "\", which is not ",
        cfgExpectedValue<T>()
    );
    return std::move(value).value();
}

/******************************************************************************/
/**
 * @brief Converts a scalar configuration value to its on-disk JSON form.
 *
 * Plain arithmetic types and booleans are stored as native JSON numbers / bools, an enumeration
 * as the JSON string of its name (every enumeration of a configuration file has a name table,
 * gem_enum_names(); this is checked at compile time); strings are stored as JSON strings, a
 * duration as the JSON number of its count; everything else is stored as a JSON string produced
 * by Gem::Common::to_string(), preserving that type's to_string/from_string round-trip. A
 * std::optional that is not set is JSON null. The read path is cfgScalarFromJson().
 * @tparam T The scalar parameter type
 * @param v The value to convert
 * @return The JSON value stored under a parameter's "value"/"default" key
 */
template <typename T>
boost::json::value cfgScalarToJson(T const &v) {
    static_assert(
        not std::is_enum_v<T> || NamedEnum<T>,
        "An enumeration in a configuration file is written by name: give it a name table "
        "(gem_enum_names(), see common/GCommonEnums.hpp)"
    );
    if constexpr(Gem::Weft::InstanceOf<T, std::optional>) {
        // A value that is not set is JSON null
        return v ? cfgScalarToJson(*v) : boost::json::value(nullptr);
    }
    else if constexpr(std::is_same_v<T, std::int8_t> || std::is_same_v<T, std::uint8_t>) {
        // Widen (u)int8_t so it is emitted as a numeric value rather than a single character; the
        // symmetric read path (cfgScalarFromString) parses it back through the same wider integer.
        using wider = std::conditional_t<std::is_signed_v<T>, int, unsigned int>;
        return boost::json::value(static_cast<wider>(v));
    }
    else if constexpr(std::is_same_v<T, std::string> || std::is_arithmetic_v<T>) {
        // A string, a bool or another arithmetic type has a native JSON form
        return boost::json::value(v);
    }
    else if constexpr(NamedEnum<T>) {
        return boost::json::value(enumName(v));
    }
    else if constexpr(IntegralDuration<T>) {
        return boost::json::value(v.count()); // the count, in the duration's unit
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        return v.isAutomatic() ? boost::json::value(GNumberOrAuto::AUTO_TEXT)
                               : boost::json::value(v.number().value());
    }
    else {
        return boost::json::value(Gem::Common::to_string(v));
    }
}

/******************************************************************************/
/**
 * @brief Refuses a default that a configuration file cannot hold, where the parameter is registered:
 * the program would write a file that it then refuses. That is a floating-point number that is not
 * finite, a NaN of a GNumberOrAuto, and the empty text of a std::optional, which a file says as null.
 * A char does not compile: the file would hold its number, which does not read as a char.
 * @tparam T The scalar parameter type
 * @param key The key of the parameter (a group's sub-key as "group/key")
 * @param def_val The default
 * @throws GException if @p def_val is such a default
 */
template <typename T>
void cfgCheckDefault(std::string const &key, T const &def_val) {
    static_assert(
        not std::is_same_v<T, char>,
        "A char cannot be a parameter of a configuration file: use a std::string or a std::int8_t"
    );
    if constexpr(Gem::Weft::InstanceOf<T, std::optional>) {
        if(not def_val) {
            return;
        }
        if constexpr(TextValue<typename T::value_type>) {
            checkThat(
                not def_val->empty(),
                "The default of \"",
                key,
                "\" is the empty string. A value that is not set is std::nullopt"
            );
        }
        cfgCheckDefault(key, *def_val);
    }
    else if constexpr(std::is_floating_point_v<T>) {
        checkThat(
            std::isfinite(def_val),
            "The default ",
            def_val,
            " of \"",
            key,
            "\" is no finite number, which a configuration file cannot hold"
        );
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        checkThat(
            not std::isnan(def_val.valueOr(0.)),
            "The default of \"",
            key,
            "\" is not a number, which a configuration file cannot hold"
        );
    }
}

/******************************************************************************/
/**
 * @brief cfgCheckDefault() for every value of a list (a vector or an array parameter)
 * @tparam list_type The list
 * @param key The key of the parameter
 * @param def_vals The defaults
 */
template <typename list_type>
void cfgCheckDefaults(std::string const &key, list_type const &def_vals) {
    for(auto const &def_val : def_vals) {
        // The type is named: an element of a std::vector<bool> may be a proxy (libc++)
        cfgCheckDefault<typename list_type::value_type>(key, def_val);
    }
}

/******************************************************************************/
/**
 * @brief Refuses the entry of a known configuration key that does not have the form the key needs.
 * The rule for every parameter kind: an ABSENT key keeps its registered default, a PRESENT key of
 * the wrong form is an error -- never skipped in silence, which would leave the default in force
 * while the file says otherwise (e.g. a flat "enabled": false).
 * @param key The key as it stands in the file (a group's sub-key as "group/key")
 * @param expected The form the key needs, with an example
 * @param found The entry found under the key
 * @throws GException always
 */
[[noreturn]] inline void cfgRefuseEntry(
    std::string const &key,
    std::string const &expected,
    boost::json::value const &found
) {
    throw GException(
        GErrorStreamer() << "The configuration entry \"" << key
                         << "\" has the wrong form: " << boost::json::serialize(found) << '\n'
                         << "Expected " << expected << '\n'
    );
}

/******************************************************************************/
/**
 * @brief Returns the group object of a group of parameters stored under @p key of @p parent, or
 * nullptr if the key is absent (the registered defaults apply).
 * @param parent The enclosing JSON object
 * @param key The group label to look up
 * @return A pointer to the group object, or nullptr if @p key is absent
 * @throws GException if the entry under @p key is not an object (see cfgRefuseEntry())
 */
inline boost::json::object const *
cfgGroupEntry(boost::json::object const &parent, std::string const &key) {
    auto const *v = parent.if_contains(key);
    if(v == nullptr) {
        return nullptr;
    }
    if(not v->is_object()) {
        cfgRefuseEntry(
            key,
            "an object holding the group's parameters, e.g. \"" + key +
                R"(": { "<name>": { "value": ... }, ... })",
            *v
        );
    }
    return &v->get_object();
}

/******************************************************************************/
/**
 * @brief Returns the "value" of a parameter entry stored under @p key of @p parent, or nullptr if
 * the key is absent (the registered default applies). A present entry must be an object whose
 * "value" is a scalar (@p is_list false) or an array (@p is_list true).
 * @param parent The enclosing JSON object
 * @param key The member key to look up
 * @param is_list Whether the parameter holds a list of values (a vector or array parameter)
 * @param group The label of the enclosing group of a group of parameters, empty otherwise (names
 *        the key in the error text)
 * @param nullable Whether a scalar "value" may be null (a std::optional parameter: not set)
 * @return A pointer to the entry's "value", or nullptr if @p key is absent
 * @throws GException if the entry is not of that form (see cfgRefuseEntry())
 */
inline boost::json::value const *cfgEntryValue(
    boost::json::object const &parent,
    std::string const &key,
    bool is_list,
    std::string const &group = std::string(),
    bool nullable = false
) {
    auto const *entry = parent.if_contains(key);
    if(entry == nullptr) {
        return nullptr;
    }

    auto const *v = entry->is_object() ? entry->get_object().if_contains("value") : nullptr;
    bool const well_formed = v != nullptr && (is_list ? v->is_array()
                                                      : not v->is_object() && not v->is_array() &&
                                                            (not v->is_null() || nullable));
    if(not well_formed) {
        cfgRefuseEntry(
            group.empty() ? key : std::format("{}/{}", group, key),
            is_list
                ? R"(an object with a "value" array, e.g. ")" + key + R"(": { "value": [ ... ] })"
                : R"(an object with a single "value", e.g. ")" + key + R"(": { "value": ... })",
            *entry
        );
    }
    return v;
}

/******************************************************************************/
/**
 * @brief Renders a JSON value expected to hold a scalar as a std::string; a non-string value is
 * rendered via its serialized token, so a native number or boolean yields a parseable string.
 * @param v The JSON value
 * @return The string form
 */
inline std::string cfgValueToString(boost::json::value const &v) {
    if(v.is_string()) {
        auto const &s = v.get_string();
        return {s.data(), s.size()};
    }
    return boost::json::serialize(v);
}

/******************************************************************************/
/**
 * @brief Reads the JSON value of a configuration entry as an enumeration with a name table: a
 * string is the name of a value (see gem_enum_names()), a number without quotes the number of a value
 * (the numeric form). A number in quotes is no name and
 * is refused, as for every other number (the error says so).
 * @tparam T The enumeration
 * @param v The JSON value of the entry
 * @param key The configuration key the value belongs to (named in the error text)
 * @return The value read
 * @throws GException if @p v is neither a name nor the number of a value of T; the text lists
 *         the names and proposes the nearest one, if one is close
 */
template <NamedEnum T>
T cfgEnumFromJson(boost::json::value const &v, std::string const &key) {
    if(v.is_string()) {
        const std::string_view name(v.get_string().data(), v.get_string().size());
        if(const std::optional<T> value = enumFromName<T>(name)) {
            return *value;
        }
        const std::optional<std::string> nearest = nearestName(name, enumNames<T>());
        throw GException(
            GErrorStreamer()
            << "The configuration entry \"" << key << "\" has the name "
            << boost::json::serialize(v) << ", which is not one of the names " << enumNameList<T>()
            << (nearest ? "; did you mean \"" + *nearest + "\"?" : std::string())
            << (parseWhole<std::int64_t>(name) ? "; a number is written without quotes" : "")
            << '\n'
        );
    }
    std::optional<T> numbered;
    if(v.is_int64()) {
        numbered = enumFromNumber<T>(v.get_int64());
    }
    else if(v.is_uint64()) {
        numbered = enumFromNumber<T>(v.get_uint64());
    }
    if(numbered) {
        return *numbered;
    }
    throw GException(
        GErrorStreamer() << "The configuration entry \"" << key << "\" has the value "
                         << boost::json::serialize(v) << ", which is not " << cfgExpectedValue<T>()
                         << " (or the number of one, without quotes)" << '\n'
    );
}

/******************************************************************************/
/**
 * @brief Reads the JSON value of a configuration entry as its parameter type. A number and a
 * boolean are written without quotes; a string in their place is refused, so that "5" is never
 * read as the number 5; the other way round, a text or a path without quotes is refused, so that
 * 1.10 is never read as the text "1.1E0". An enumeration is read by cfgEnumFromJson() (and must have a name table,
 * checked at compile time). A duration is the number of its count, refused by checkedDuration() if
 * it is no time limit. Every other type (a string, a custom type) is stored as a string and read
 * through cfgScalarFromString(). A std::optional reads JSON null as "not set" and refuses an
 * empty string.
 * @tparam T The scalar parameter type
 * @param v The JSON value of the entry
 * @param key The configuration key the value belongs to (named in the error text)
 * @return The value read
 * @throws GException if @p v is a string for a number or a boolean, no string for a text or a
 *         path, or is not a value of type T
 */
template <typename T>
T cfgScalarFromJson(boost::json::value const &v, std::string const &key) {
    static_assert(
        not std::is_enum_v<T> || NamedEnum<T>,
        "An enumeration in a configuration file is read by name: give it a name table "
        "(gem_enum_names(), see common/GCommonEnums.hpp)"
    );
    if constexpr(Gem::Weft::InstanceOf<T, std::optional>) {
        // JSON null is "not set"; an empty string is no value either and is refused, so that a
        // file cannot say "not set" in two ways
        if(v.is_null()) {
            return std::nullopt;
        }
        using value_type = T::value_type;
        auto value = cfgScalarFromJson<value_type>(v, key);
        if constexpr(TextValue<value_type>) {
            checkThat(
                not value.empty(),
                "The configuration entry \"",
                key,
                "\" is the empty string. A value that is not set is written null, e.g. \"",
                key,
                R"(": { "value": null })"
            );
        }
        return T(std::move(value));
    }
    else if constexpr(NamedEnum<T>) {
        return cfgEnumFromJson<T>(v, key);
    }
    else if constexpr(IntegralDuration<T>) {
        const std::string text = cfgValueToString(v);
        const auto count = parseWhole<typename T::rep>(text);
        checkThat(
            not v.is_string() && count.has_value(),
            "The configuration entry \"",
            key,
            "\" has the value ",
            boost::json::serialize(v),
            ", which is not ",
            cfgExpectedValue<T>(),
            v.is_string() ? ": a number is written without quotes" : ""
        );
        return checkedDuration<T>(key, count.value()); // checked above
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        // A JSON number, or the string "auto"; a number in quotes is refused as for every number
        if(v.is_string() && v.get_string() == GNumberOrAuto::AUTO_TEXT) {
            return AUTOMATIC;
        }
        checkThat(
            v.is_number(),
            "The configuration entry \"",
            key,
            "\" has the value ",
            boost::json::serialize(v),
            ", which is not ",
            cfgExpectedValue<T>(),
            v.is_string() && parseWhole<double>(cfgValueToString(v))
                ? ": a number is written without quotes"
                : ""
        );
        return GNumberOrAuto(v.to_number<double>());
    }
    else {
        if constexpr(std::is_arithmetic_v<T>) {
            checkThat(
                not v.is_string(),
                "The configuration entry \"",
                key,
                "\" has the string ",
                boost::json::serialize(v),
                ", which is not ",
                cfgExpectedValue<T>(),
                ": ",
                std::is_same_v<T, bool> ? "a boolean" : "a number",
                " is written without quotes"
            );
        }
        if constexpr(TextValue<T>) {
            checkThat(
                v.is_string(),
                "The configuration entry \"",
                key,
                "\" has the value ",
                boost::json::serialize(v),
                ", which is not ",
                cfgExpectedValue<T>(),
                ": it is written in quotes"
            );
        }
        return cfgScalarFromString<T>(cfgValueToString(v), key);
    }
}

/******************************************************************************/
/**
 * @brief Writes @p lines as a "comment" array into @p target when the list is non-empty. Each line
 * is a separate array element so the pretty-printer emits one comment per line.
 * @param target The JSON object receiving the comment array
 * @param lines The individual comment lines
 */
inline void cfgWriteComments(boost::json::object &target, std::vector<std::string> const &lines) {
    if(not lines.empty()) {
        boost::json::array arr;
        arr.reserve(lines.size());
        for(auto const &line : lines) {
            arr.emplace_back(line);
        }
        target["comment"] = std::move(arr);
    }
}

/******************************************************************************/
/**
 * @brief Writes the names of an enumeration's values as a "names" array into @p target, so that a
 * reader of the file sees every value the entry takes (nothing for a type that is no enumeration).
 * The read path ignores the array; the code's name table (gem_enum_names()) stays the one source.
 * @tparam T The parameter type (an enumeration, a std::optional of one, or another type)
 * @param target The JSON object of the entry
 */
template <typename T>
void cfgWriteEnumNames(boost::json::object &target) {
    if constexpr(Gem::Weft::InstanceOf<T, std::optional>) {
        cfgWriteEnumNames<typename T::value_type>(target);
    }
    else if constexpr(NamedEnum<T>) {
        boost::json::array names;
        for(auto const &[value, name] : enum_names_v<T>) {
            names.emplace_back(name);
        }
        target["names"] = std::move(names);
    }
}

} /* namespace Detail */

/******************************************************************************/
// Indicates whether help was requested using the -h or --help switch on the command line
inline constexpr bool GCL_HELP_REQUESTED = true;
inline constexpr bool GCL_NO_HELP_REQUESTED = false;

// Indicates whether implicit values are allowed (such as in --server vs. --server=true)
inline constexpr bool GCL_IMPLICIT_ALLOWED = true;
inline constexpr bool GCL_IMPLICIT_NOT_ALLOWED = false;

/******************************************************************************/
/**
 * The exception GParserBuilder throws for a command line it cannot read: an unknown option, a value
 * that does not read as its type, a missing value, a flag given a value, any other word that belongs
 * to no option. A malformed command line is the user's error, so the parser does not end the process: the caller decides. A program that does
 * not catch it ends through the fatal report (common/GFatalReport.hpp) with its message and the exit
 * code 1; a caller that catches it can print usage(), the text --help prints, and return.
 */
class GCommandLineError : public GException {
public:
    /** @brief Stores the message (what()) and the text --help prints */
    GCommandLineError(std::string const &message, std::string usage)
      : GException(message)
      , usage_(std::move(usage)) { /* nothing */
    }

    /** @brief The text --help prints: the usage line and the options --help lists */
    [[nodiscard]] std::string const &usage() const noexcept {
        return usage_;
    }

private:
    std::string usage_; ///< The text --help prints
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A manipulator object that allows to identify the id of the comment to be
 * added
 */
class GCommentLevel { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /** @brief Enforce setting of the comment level */
    explicit GCommentLevel(std::size_t cl);

    /*************************************************************************/
    // Defaulted or deleted functions

    GCommentLevel() = delete;

    GCommentLevel(GCommentLevel const &) = default;
    GCommentLevel(GCommentLevel &&) = delete; // enforce explicit setting of comment level

    GCommentLevel &operator=(GCommentLevel const &) = default;
    GCommentLevel &
    operator=(GCommentLevel &&) = delete; // enforce explicit setting of comment level

    /*************************************************************************/

    /** @brief Retrieves the current GCommentLevel */
    [[nodiscard]] std::size_t commentLevel() const;

private:
    std::size_t comment_level_; ///< The id of the comment inside of GParsableI
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A manipulator object that increments the comment level
 */
class GNextComment {
public:
    /** @brief The default constructor */
    GNextComment() = default;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class specifies the interface of parsable parameters, to
 * which a call-back function has been assigned. It also stores some
 * information common to all parameter types.
 */
class GParsableI {
public:
    /** @brief A constructor for individual items */
    GParsableI(std::string const &option_name_var, std::string const &comment_var);

    /** @brief A constructor for vectors */
    GParsableI(
        std::vector<std::string> const &option_name_vec,
        std::vector<std::string> const &comment_vec
    );

    /** @brief The destructor */
    virtual ~GParsableI() = default;

    // Prevent copying, moving and default construction
    GParsableI() = delete;
    GParsableI(GParsableI const &) = delete;
    GParsableI(GParsableI &&) = delete;
    GParsableI &operator=(GParsableI const &) = delete;
    GParsableI &operator=(GParsableI &&) = delete;

    /** @brief Retrieves the option name at a given position */
    [[nodiscard]] std::string optionName(std::size_t pos = 0) const;
    /** @brief Retrieves the comment that was assigned to this variable at a given position */
    [[nodiscard]] std::string comment(std::size_t pos = 0) const;
    /** @brief Checks whether comments have indeed been registered */
    [[nodiscard]] bool hasComments() const;
    /** @brief Retrieves the number of comments available */
    [[nodiscard]] std::size_t numberOfComments() const;
    /** @brief Retrieves the number of option names registered for this parameter */
    [[nodiscard]] std::size_t numberOfOptionNames() const;

    /***************************************************************************/
    /**
	  * Appends a value to the current comment_ entry, formatted as a std::ostringstream does:
	  * a manipulator given before it applies (std::hex, std::boolalpha, ...).
	  *
	  * @tparam T The type of the value to be streamed into the current comment
	  * @param t The value to be appended (via operator<<) to the current comment
	  * @return A reference to this object, to allow chaining
	  */
    template <typename T>
    GParsableI &operator<<(T const &t) {
        format_ << t;
        return appendFormatted_();
    }

    /***************************************************************************/
    /** @brief Applies a manipulator of a std::ostream (std::endl: a new line of the comment) */
    GParsableI &operator<<(std::ostream &(*val)(std::ostream &));
    /** @brief Applies a manipulator of a std::ios to what is streamed after it */
    GParsableI &operator<<(std::ios &(*val)(std::ios &));
    /** @brief Applies a manipulator of a std::ios_base (std::hex) to what is streamed after it */
    GParsableI &operator<<(std::ios_base &(*val)(std::ios_base &));
    /** @brief Allows to indicate the current comment level */
    GParsableI &operator<<(GCommentLevel const &cl);
    /** @brief Allows to switch to the next comment level */
    GParsableI &operator<<(GNextComment const &nc);

protected:
    /***************************************************************************/
    /**
     * @brief Splits a comment into the lines of a configuration file: a newline breaks a line, a ';'
     * is punctuation
     */
    static std::vector<std::string> splitComment(std::string const &comment);

private:
    /** @brief Moves what format_ holds to the end of the current comment @return This object */
    GParsableI &appendFormatted_();

    /***************************************************************************/
    std::ostringstream format_;            ///< Formats what is streamed, and keeps its manipulators
    std::vector<std::string> option_name_; ///< The name of this parameter
    std::vector<std::string> comment_;     ///< A comment assigned to this parameter

    std::size_t cl_; ///< The id of the current comment inside of the comment_ vector
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class specifies the interface of parsable file parameters, to
 * which a call-back function has been assigned. Note that this class cannot
 * be copied; copy and move are explicitly deleted.
 */
class GFileParsableI : public GParsableI {
    // We want GParserBuilder to be able to call our private load- and save functions
    friend class GParserBuilder;

public:
    /** @brief A constructor for individual items */
    GFileParsableI(
        std::string const &option_name_var,
        std::string const &comment_var,
        bool is_essential_var
    );
    /** @brief A constructor for vectors */
    GFileParsableI(
        std::vector<std::string> const &option_name_vec,
        std::vector<std::string> const &comment_vec,
        bool is_essential_var
    );

    /** @brief Checks whether this is an essential variable */
    [[nodiscard]] bool isEssential() const;

    /** @brief Executes a stored call-back function */
    void executeCallBackFunction();

    /**
     * @brief Returns the top-level configuration-file (JSON) key this parameter
     * occupies. By default this is the first option name -- single, vector and
     * array parameters write their data directly under it. A group of parameters
     * overrides this to return its JSON group label, under which its
     * sub-options nest. Used by the unknown-key diagnostic to recognise valid
     * top-level keys.
     * @return The top-level configuration-file key occupied by this parameter
     */
    [[nodiscard]] virtual std::string topLevelConfigKey() const {
        return GParsableI::optionName(0);
    }

    /***************************************************************************/
    /**
     * @brief The keys this parameter reads inside the object under topLevelConfigKey(), if it
     * nests its options in a group; empty otherwise. Used by the
     * unknown-key check, so that a misspelled key inside a group is found as well.
     * @return The keys of the group, or nothing for a parameter that is not a group
     */
    [[nodiscard]] virtual std::vector<std::string> groupConfigKeys() const {
        return {};
    }

private:
    /***************************************************************************/
    /**
     * @brief Loads this parameter's value from the parsed configuration document
     * @param root The root JSON object of the parsed configuration
     */
    virtual void load_from(boost::json::object const &root) = 0;

    /**
     * @brief Saves this parameter (comment, default and value) into the configuration document
     * @param root The root JSON object being assembled
     */
    virtual void save_to(boost::json::object &root) const = 0;

    /** @brief Executes a stored call-back function */
    virtual void executeCallBackFunction_() = 0;

    /***************************************************************************/

    bool is_essential_; ///< Indicates whether this is an essential variable
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps individual parsable file parameters, to which a callback
 * function has been assigned.
 *
 * @tparam parameter_type The type of the wrapped single parameter
 */
template <typename parameter_type>
class GFileSingleParsableParameterT : public GFileParsableI {
    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameter and sets values in the parent class
	  *
	  * @param option_name_var The option name of this parameter
	  * @param comment_var The comment associated with this parameter
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  * @param def_val The default value used when the option is absent from the configuration file
	  */
    GFileSingleParsableParameterT(
        const std::string &option_name_var,
        const std::string &comment_var,
        bool is_essential_var,
        const parameter_type &def_val
    )
      : GFileParsableI(option_name_var, comment_var, is_essential_var)
      , def_val_(def_val)
      , par_(def_val) {
        Detail::cfgCheckDefault(option_name_var, def_val);
    }

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void registerCallBackFunction(GMoveOnlyFunctionT<void(parameter_type)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default value (GParserBuilder::resetFileParameterDefaults()). The
	  * current value is overwritten as well, as a configuration file would otherwise
	  * contain the "old" value.
	  *
	  * @param def_val The new default value, which also overwrites the current parameter value
	  */
    void resetDefault(parameter_type const &def_val) {
        Detail::cfgCheckDefault(GParsableI::optionName(0), def_val);
        def_val_ = def_val;
        par_ = def_val;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        // An absent key takes the default, also when an earlier file held the key; a present one of
        // the wrong form is refused.
        par_ = def_val_;
        if(auto const *v = Detail::cfgEntryValue(
               root,
               GParsableI::optionName(0),
               false,
               std::string(),
               Gem::Weft::InstanceOf<parameter_type, std::optional>
           )) {
            par_ = Detail::cfgScalarFromJson<parameter_type>(*v, GParsableI::optionName(0));
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to the configuration document, including comments.
	  *
	  * @param root The root JSON object to which this parameter is added
	  */
    void save_to(boost::json::object &root) const override {
        boost::json::object entry;

        Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(0)));

        Detail::cfgWriteEnumNames<parameter_type>(entry);
        entry["default"] = Detail::cfgScalarToJson(def_val_);
        entry["value"] = Detail::cfgScalarToJson(par_);
        root[GParsableI::optionName(0)] = std::move(entry);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par_);
    }

    /***************************************************************************/

    parameter_type def_val_; ///< Holds the parameter's default value
    parameter_type par_;     ///< Holds the individual parameter

    GMoveOnlyFunctionT<void(parameter_type)> call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps a group of parsable file parameters, which the configuration file holds under one
 * group key (`"label": { "first": {...}, "second": {...}, ... }`), and to which one call-back
 * function, taking all of their values, has been assigned. A group holds one or more parameters of
 * the scalar kinds of a single parameter.
 *
 * @tparam par_type The types of the parameters, in the order of the file
 */
template <typename... par_type>
class GFileGroupParsableParameterT : public GFileParsableI {
    static_assert(sizeof...(par_type) > 0, "A group holds at least one parameter");

    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /** @brief The values of the parameters, in their order */
    using values_type = std::tuple<par_type...>;

    /***************************************************************************/
    /**
     * Initializes the parameters
     *
     * @param label The JSON group label under which the parameters are nested
     * @param option_names The names of the parameters, one per type
     * @param comments The comments of the parameters, one per type
     * @param def_vals The default values of the parameters
     * @param is_essential_var Whether this is an essential (true) or secondary (false) group
     */
    GFileGroupParsableParameterT(
        std::string label,
        std::vector<std::string> const &option_names,
        std::vector<std::string> const &comments,
        values_type const &def_vals,
        bool is_essential_var
    )
      : GFileParsableI(option_names, comments, is_essential_var)
      , pars_(def_vals)
      , def_vals_(def_vals)
      , label_(std::move(label)) {
        checkThat(
            option_names.size() == sizeof...(par_type) && comments.size() == sizeof...(par_type),
            "The group \"",
            label_,
            "\" needs one name and one comment per parameter"
        );
        checkDefaults_(def_vals);
    }

    /***************************************************************************/
    /**
     * @brief The group nests its parameters under a single JSON group label, so that label -- not
     * the names of the parameters -- is the top-level configuration-file key.
     * @return The group label
     */
    [[nodiscard]] std::string topLevelConfigKey() const override {
        return label_;
    }

    /***************************************************************************/
    /** @brief The parameters are the keys of the group @return Their names */
    [[nodiscard]] std::vector<std::string> groupConfigKeys() const override {
        std::vector<std::string> keys;
        keys.reserve(sizeof...(par_type));
        for(std::size_t i = 0; i < sizeof...(par_type); ++i) {
            keys.push_back(GParsableI::optionName(i));
        }
        return keys;
    }

    /***************************************************************************/
    /**
     * Allows to register a call-back function with this object
     *
     * @param call_back The function to be executed with the values of all parameters
     */
    void registerCallBackFunction(GMoveOnlyFunctionT<void(par_type...)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
     * Resets the default values (GParserBuilder::resetFileGroupDefaults()). The current values are
     * overwritten as well, as a configuration file would otherwise contain the "old" values.
     *
     * @param def_vals The new default values
     */
    void resetDefault(values_type const &def_vals) {
        checkDefaults_(def_vals);
        def_vals_ = def_vals;
        pars_ = def_vals;
    }

    /** @brief Refuses defaults that a file cannot hold @param def_vals The defaults */
    void checkDefaults_(values_type const &def_vals) const {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (Detail::cfgCheckDefault(
                 label_ + "/" + GParsableI::optionName(I),
                 std::get<I>(def_vals)
             ),
             ...);
        }(std::index_sequence_for<par_type...>{});
    }

    /***************************************************************************/
    /**
     * Loads the values of the parameters from the parsed configuration document
     *
     * @param root The root JSON object of the parsed configuration
     */
    void load_from(boost::json::object const &root) override {
        // An absent group or sub-key takes the defaults, also when an earlier file held it; a present
        // one of the wrong form is refused.
        pars_ = def_vals_;
        auto const *group = Detail::cfgGroupEntry(root, label_);
        if(group == nullptr) {
            return;
        }
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (loadOne_<I>(*group), ...);
        }(std::index_sequence_for<par_type...>{});
    }

    /** @brief Loads parameter I from @p group @tparam I Its position @param group The group */
    template <std::size_t I>
    void loadOne_(boost::json::object const &group) {
        using value_type = std::tuple_element_t<I, values_type>;
        if(auto const *v = Detail::cfgEntryValue(
               group,
               GParsableI::optionName(I),
               false,
               label_,
               Gem::Weft::InstanceOf<value_type, std::optional>
           )) {
            std::get<I>(pars_) =
                Detail::cfgScalarFromJson<value_type>(*v, label_ + "/" + GParsableI::optionName(I));
        }
    }

    /***************************************************************************/
    /**
     * Saves data to the configuration document, including comments. The parameters are nested
     * under the group label.
     *
     * @param root The root JSON object to which this group is added
     */
    void save_to(boost::json::object &root) const override {
        boost::json::object group;
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (saveOne_<I>(group), ...);
        }(std::index_sequence_for<par_type...>{});
        root[label_] = std::move(group);
    }

    /** @brief Saves parameter I into @p group @tparam I Its position @param group The group */
    template <std::size_t I>
    void saveOne_(boost::json::object &group) const {
        boost::json::object entry;
        Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(I)));
        Detail::cfgWriteEnumNames<std::tuple_element_t<I, values_type>>(entry);
        entry["default"] = Detail::cfgScalarToJson(std::get<I>(def_vals_));
        entry["value"] = Detail::cfgScalarToJson(std::get<I>(pars_));
        group[GParsableI::optionName(I)] = std::move(entry);
    }

    /***************************************************************************/
    /**
     * Executes a stored call-back function
     */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );
        std::apply(call_back_func_, pars_);
    }

    /***************************************************************************/

    values_type pars_;     ///< The values of the parameters
    values_type def_vals_; ///< Their default values
    std::string label_;    ///< The group label of the JSON path

    GMoveOnlyFunctionT<void(par_type...)> call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps a std::vector of values (obviously of identical type).
 * The default vector may be empty -- that denotes a list-valued parameter which
 * is empty unless the user fills it in; it round-trips through a config file as "[]".
 *
 * @tparam parameter_type The element type of the wrapped parameter vector
 */
template <typename parameter_type>
class GFileVectorParsableParameterT : public GFileParsableI {
    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameters
	  *
	  * @param option_name_var The option name of this parameter
	  * @param comment_var The comment associated with this parameter
	  * @param def_val The default values; par_cnt_ is seeded with these so a write before parsing emits one value per default
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  */
    GFileVectorParsableParameterT(
        std::string const &option_name_var,
        std::string const &comment_var,
        std::vector<parameter_type> const &def_val,
        bool is_essential_var
    )
      : GFileParsableI(option_name_var, comment_var, is_essential_var)
      , def_val_cnt_(def_val)
      // Seeded with the defaults, so that writeConfigFile() emits a "value" for every "default"
      // entry before any parsing has filled par_cnt_.
      , par_cnt_(def_val) {
        Detail::cfgCheckDefaults(option_name_var, def_val);
    }

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void registerCallBackFunction(GMoveOnlyFunctionT<void(std::vector<parameter_type>)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default values (GParserBuilder::resetFileParameterDefaults()). Keeps
	  * par_cnt_ in lock-step with the new defaults so a subsequent writeConfigFile()
	  * before parsing still emits one "value" per "default" entry.
	  *
	  * @param def_val The new default values, which also reseed the current parameter values
	  */
    void resetDefault(std::vector<parameter_type> const &def_val) {
        Detail::cfgCheckDefaults(GParsableI::optionName(0), def_val);
        def_val_cnt_ = def_val;
        par_cnt_ = def_val;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        auto const *values = Detail::cfgEntryValue(root, GParsableI::optionName(0), true);
        if(values == nullptr) {
            // The key is absent from the file -- e.g. a newly-registered vector parameter, or an
            // update-in-place pass over a config written before this parameter existed. It takes the
            // defaults, also when an earlier file held the key. (A present key of the wrong form was
            // refused.)
            par_cnt_ = def_val_cnt_;
            return;
        }

        // The values are present: replace the seeded defaults with the on-disk values.
        par_cnt_.clear();
        for(auto const &v : values->get_array()) {
            par_cnt_.push_back(
                Detail::cfgScalarFromJson<parameter_type>(v, GParsableI::optionName(0))
            );
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to a JSON object, including comments. Default
	  * values are taken from the def_val_ vector, which may be empty (it is
	  * then written out as an empty "default"/"value" array).
	  *
	  * @param root The JSON object to which data should be saved
	  */
    void save_to(boost::json::object &root) const override {
        // An empty default is valid: it denotes a list-valued parameter that is empty unless the user fills
        // it in (e.g. a set of optional paths). save_to() and load_from() both round-trip it as "[]"; the
        // two loops below iterate def_val_cnt_ / par_cnt_ independently, so an empty vector is harmless.
        boost::json::object entry;
        Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(0)));

        boost::json::array default_arr;
        default_arr.reserve(def_val_cnt_.size());
        for(auto const &def_val : def_val_cnt_) {
            // The type is named: an element of a std::vector<bool> may be a proxy (libc++)
            default_arr.emplace_back(Detail::cfgScalarToJson<parameter_type>(def_val));
        }

        boost::json::array value_arr;
        value_arr.reserve(par_cnt_.size());
        for(auto const &value : par_cnt_) {
            value_arr.emplace_back(Detail::cfgScalarToJson<parameter_type>(value));
        }

        Detail::cfgWriteEnumNames<parameter_type>(entry);
        entry["default"] = std::move(default_arr);
        entry["value"] = std::move(value_arr);
        root[GParsableI::optionName(0)] = std::move(entry);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par_cnt_);
    }

    /***************************************************************************/

    std::vector<parameter_type> def_val_cnt_; ///< Holds default values
    std::vector<parameter_type> par_cnt_;     ///< Holds the parsed parameters

    GMoveOnlyFunctionT<void(std::vector<parameter_type>)>
        call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps a std::array of values (obviously of identical type).
 * This class enforces a fixed number of items in the array.
 *
 * @tparam parameter_type The element type of the wrapped parameter array
 * @tparam N The fixed number of elements in the array
 */
template <typename parameter_type, std::size_t N>
class GFileArrayParsableParameterT : public GFileParsableI {
    static_assert(N > 0, "An array parameter has at least one value");

    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameters
	  *
	  * @param option_name_var The option name of this parameter
	  * @param comment_var The comment associated with this parameter
	  * @param def_val The default values used when the option is absent from the configuration file
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  */
    GFileArrayParsableParameterT(
        std::string const &option_name_var,
        std::string const &comment_var,
        std::array<parameter_type, N> const &def_val,
        bool is_essential_var
    )
      : GFileParsableI(option_name_var, comment_var, is_essential_var)
      , def_val_arr_(def_val)
      , par_arr_(def_val) {
        Detail::cfgCheckDefaults(option_name_var, def_val);
    }

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void
    registerCallBackFunction(GMoveOnlyFunctionT<void(std::array<parameter_type, N>)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default values (GParserBuilder::resetFileParameterDefaults()). The
	  * current values are overwritten as well, as a configuration file would otherwise
	  * contain the "old" values.
	  *
	  * @param def_val_arr The new default values, which also overwrite the current parameter values
	  */
    void resetDefault(std::array<parameter_type, N> const &def_val_arr) {
        Detail::cfgCheckDefaults(GParsableI::optionName(0), def_val_arr);
        def_val_arr_ = def_val_arr;
        par_arr_ = def_val_arr;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        auto const *value = Detail::cfgEntryValue(root, GParsableI::optionName(0), true);
        if(value == nullptr) {
            // An absent key takes the defaults, also when an earlier file held the key
            par_arr_ = def_val_arr_;
            return;
        }
        auto const &values = value->get_array();
        if(values.size() != N) {
            Detail::cfgRefuseEntry(
                GParsableI::optionName(0),
                "a \"value\" array of exactly " + std::to_string(N) + " values, not " +
                    std::to_string(values.size()),
                *value
            );
        }
        for(std::size_t i = 0; i < N; ++i) {
            par_arr_.at(i) =
                Detail::cfgScalarFromJson<parameter_type>(values[i], GParsableI::optionName(0));
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to a JSON object, including comments. Default
	  * values are taken from the def_val_ vector.
	  *
	  * @param root The JSON object to which data should be saved
	  */
    void save_to(boost::json::object &root) const override {
        boost::json::object entry;
        Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(0)));

        boost::json::array default_arr;
        default_arr.reserve(def_val_arr_.size());
        for(auto const &def_val : def_val_arr_) {
            default_arr.emplace_back(Detail::cfgScalarToJson(def_val));
        }

        boost::json::array value_arr;
        value_arr.reserve(par_arr_.size());
        for(auto const &value : par_arr_) {
            value_arr.emplace_back(Detail::cfgScalarToJson(value));
        }

        Detail::cfgWriteEnumNames<parameter_type>(entry);
        entry["default"] = std::move(default_arr);
        entry["value"] = std::move(value_arr);
        root[GParsableI::optionName(0)] = std::move(entry);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par_arr_);
    }

    /***************************************************************************/

    std::array<parameter_type, N> def_val_arr_; ///< Holds default values
    std::array<parameter_type, N> par_arr_;     ///< Holds the parsed parameters

    GMoveOnlyFunctionT<void(std::array<parameter_type, N>)>
        call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
/**
 * The name of the environment variable that names a directory below which GParserBuilder places the
 * configuration files of a process (see the comment of GParserBuilder)
 */
inline constexpr std::string_view CONFIG_BASE_DIR_ENV = "GEM_CONFIG_BASE_DIR";

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class implements a "parser builder": a program registers the options it reads from a
 * configuration file and from the command line, each with its default, and the parse writes the
 * values into the registered variables or hands them to call-backs.
 *
 * Command-line options may be hidden (listed by --show_all, not by --help), grouped into sections of
 * the help text, flags or repeatable; a malformed command line throws GCommandLineError; an early
 * parse reads only the options known so far; givenExplicitly() tells a given option from a default.
 * A program that registers command-line options includes common/GCommandLineParser.hpp, which holds
 * the command-line proxies and Boost.ProgramOptions; the configuration files need only this header.
 *
 * The environment variable GEM_CONFIG_BASE_DIR (CONFIG_BASE_DIR_ENV), if it is set and not empty
 * when a GParserBuilder is constructed, names a directory below which parseConfigFile(),
 * updateConfigFile() and writeConfigFile() place their files: a relative path is resolved against
 * it, an absolute one is used as given. The directory is created if it does not exist. The
 * variable's name in an earlier version, GEM_CONFIG_BASENAME, is refused, since the files would
 * silently be read elsewhere. It lets the processes of a job keep their configuration files outside
 * their working directory without a change of the program.
 */
class GParserBuilder {
    // Registers the options whose value goes to a call-back (registerCLParameter())
    template <typename parameter_type>
    friend struct Detail::GCLCallBackOptionT;

public:
    /** @brief The default constructor; reads GEM_CONFIG_BASE_DIR (see the class comment) */
    GParserBuilder();

    /** @brief The destructor */
    virtual ~GParserBuilder(); // in the source file, where GCLParsableI is complete

    // Prevent copying and moving
    GParserBuilder(GParserBuilder const &) = delete;
    GParserBuilder(GParserBuilder &&) = delete;
    GParserBuilder &operator=(GParserBuilder const &) = delete;
    GParserBuilder &operator=(GParserBuilder &&) = delete;

    /**
     * @brief Reads and parses a configuration file, applying the values to the registered options. A
     * missing file is created from defaults; a key the file leaves out takes its default. Optionally
     * hands the parsed JSON document back via the second argument so callers can cache it. Throws if
     * the file cannot be read or applied. The call-back of a parameter may read another
     * configuration file.
     */
    void parseConfigFile(
        std::filesystem::path const &config_file,
        boost::json::value *captured = nullptr
    );
    /**
     * @brief Whether a configuration file exists, at the place parseConfigFile() reads it from
     * (below the directory GEM_CONFIG_BASE_DIR names, if it is set); nothing is created
     */
    [[nodiscard]] bool configFileExists(std::filesystem::path const &config_file) const;
    /**
     * @brief Applies an already-parsed configuration document to the registered options (no file
     * access); runs the optional unknown-key diagnostic. Throws if an entry has the wrong form or
     * a value does not read as its type.
     */
    void loadFromDocument(
        boost::json::value const &root,
        std::filesystem::path const &config_path = {},
        bool run_unknown_key_check = true
    );
    /**
     * @brief Writes out a configuration file; an existing file is refused. The file is written as a
     * whole through a temporary file, so a reader never sees a part of it.
     */
    void writeConfigFile(
        std::filesystem::path const &config_file,
        std::string const &header = "",
        bool write_all = true
    ) const;
    /**
     * @brief Update-in-place: parse @p config_file (if it exists) into the registered options, then rewrite
     * it in canonical form -- stale keys (that no registered parameter consumes) dropped, existing values
     * preserved, newly-registered parameters emitted with their defaults, comments/order refreshed. The
     * value of a key's former name (registerFormerKey()) goes to the new one, unless the file holds that
     * too. The log names every key that is carried over or dropped. A symbolic link stays, and the file
     * behind it is rewritten; the file keeps its permissions. A missing file is created from defaults (same as parseConfigFile). The rewrite is atomic (a temp sibling
     * is written and then renamed over the target), and never runs during a build into the source tree
     * because it targets exactly the file it was given. Throws if the file cannot be read, applied or
     * rewritten.
     */
    void updateConfigFile(std::filesystem::path const &config_file, std::string const &header = "");
    /**
     * @brief Globally enables/disables update-in-place: when enabled, every successful parseConfigFile() that
     * read an existing file also rewrites it in canonical form (mirrors setCheckUnknownKeys). Call once at startup.
     */
    static void setUpdateInPlace(bool enabled);
    /** @brief Retrieves whether update-in-place is globally enabled */
    static bool updateInPlace();
    /**
     * @brief Globally enables/disables the creation-timestamp line in a generated config's header (default:
     * enabled). Disable it to produce byte-stable, reproducible output -- e.g. for a config set that is
     * checked into version control (the config-reference tree), where a changing timestamp would show as a
     * spurious diff on every regeneration. Call once at startup.
     */
    static void setEmitTimestamp(bool enabled);
    /** @brief Retrieves whether the header creation-timestamp line is emitted */
    static bool emitTimestamp();
    /** @brief Globally enables/disables the unknown-configuration-key check (default: enabled; refuses, or warns about, config keys no registered parameter consumes -- see setUnknownKeyIsError()). */
    static void setCheckUnknownKeys(bool enabled);
    /** @brief Retrieves whether the unknown-configuration-key diagnostic is enabled */
    static bool checkUnknownKeys();
    /** @brief Globally selects whether an unknown configuration-file key is an error (true, the default) or a warning (false; a program's --ignore_unknown_keys). Either names the nearest known key. Only takes effect when the check is enabled. Call once at startup. */
    static void setUnknownKeyIsError(bool is_error);
    /** @brief Retrieves whether unknown configuration-file keys are treated as an error */
    static bool unknownKeyIsError();
    /**
     * @brief Restores the four process-wide switches (update-in-place, the creation timestamp, the
     * unknown-key check and whether an unknown key is an error) to their defaults. Meant for tests,
     * which share one process: a test that sets a switch calls it when it is done.
     */
    static void resetProcessSettings();
    /** @brief Provides information on the number of file configuration options stored in this class */
    [[nodiscard]] std::size_t numberOfFileOptions() const;

    /** @brief Parses the command line for options; throws GCommandLineError if it is malformed */
    bool parseCommandLine(int argc, char **argv, bool verbose = false);
    /**
     * @brief Reads the command-line options registered so far and ignores all others, without
     * error (an early parse, no help); throws GCommandLineError if a known option is malformed
     */
    void parseKnownOptions(int argc, char **argv);
    /** @brief Whether the last parse found the option on the command line, not its default */
    [[nodiscard]] bool givenExplicitly(std::string const &option_name) const;

    /**
     * @brief Records that the configuration-file key @p former is called @p key now: a file that
     * still holds the former key is refused (or, with unknown keys allowed, warned about) with the
     * new name; an update of the file (updateConfigFile()) moves the value to the new key. A key of a
     * group is "group/key"
     */
    void registerFormerKey(std::string former, std::string key);
    /**
     * @brief Records that the configuration-file key @p key is gone and what took its place
     * (@p where_now, a sentence): a file that still holds the key is refused (or, with unknown keys
     * allowed, warned about) with that sentence
     */
    void registerRetiredKey(std::string key, std::string where_now);
    /**
     * @brief Starts a section of the help text: the command-line options registered from now on
     * are listed under @p caption, the hidden ones (--show_all) under @p hidden_caption if given
     */
    void beginCLSection(std::string const &caption, std::string const &hidden_caption = "");
    /** @brief Registers a flag, an option without a value: @p flag is true if it is given */
    GCLParsableI &registerCLFlag(
        std::string const &option_name,
        bool &flag,
        std::string const &comment = std::string()
    );
    /** @brief Provides information on the number of command line configuration options stored in this class */
    [[nodiscard]] std::size_t numberOfCLOptions() const;

    /***************************************************************************/
    /**
	  * Allows to retrieve a GFileParsableI-derivative by name and to convert it to
	  * the derived type. This allows us to selectively change properties of these
	  * objects.
	  *
	  * @tparam file_parsable_derivative_type The concrete GFileParsableI-derived type to cast to
	  * @param option_name The first option name identifying the desired file parameter
	  * @return The matching parameter cast to the requested type, or nullptr if none matches; the parser
	  *         owns it
	  */
    template <typename file_parsable_derivative_type>
    file_parsable_derivative_type *file_at(std::string const &option_name) {
        auto const it = findProxyByName_(file_parameter_proxies_, option_name);
        if(it != file_parameter_proxies_.end()) {
            return dynamic_cast<file_parsable_derivative_type *>(it->get());
        }

        return nullptr;
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds a single parameter of configurable type to the collection. When
	  * this parameter has been read using parseConfigFile, a call-back
	  * function is executed.
	  *
	  * @tparam parameter_type The type of the parameter being registered
	  * @param option_name The name of the option
	  * @param def_val A default value used if the parameter is absent from the configuration file
	  * @param call_back The function to be executed with the parsed value
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        const parameter_type &def_val,
        GMoveOnlyFunctionT<void(parameter_type)> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        checkFileKeyFree_(option_name, option_name);

        auto single_parm_ptr = std::make_unique<GFileSingleParsableParameterT<parameter_type>>(
            option_name,
            comment,
            is_essential,
            def_val
        );

        single_parm_ptr->registerCallBackFunction(std::move(call_back));

        return this->addFileProxy_(std::move(single_parm_ptr));
    }

    /***************************************************************************/
    /**
	  * Adds a parameter with a configurable type to the collection.
	  *
	  * @tparam parameter_type The type of the parameter being registered
	  * @param option_name The name of the option
	  * @param parameter The parameter into which the value will be written
	  * @param def_val A default value to be used if the corresponding parameter was not found in the configuration file
	  * @param is_essential A boolean which indicates whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        parameter_type &parameter,
        parameter_type const &def_val,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        // Assigning to the caller's reference is a special case of the callback proxy. The
        // reference must outlive this parser builder.
        return registerFileParameter<parameter_type>(
            option_name,
            def_val,
            [&parameter](parameter_type v) { parameter = std::move(v); },
            is_essential,
            comment
        );
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam parameter_type The type of the parameter whose default is reset
	  * @param option_name The name of the option whose default value should be reset
	  * @param def_val The new default value
	  */
    template <typename parameter_type>
    void resetFileParameterDefaults(std::string const &option_name, parameter_type def_val) {
        // Retrieve the parameter object with this name
        auto *const parm_object =
            file_at<GFileSingleParsableParameterT<parameter_type>>(option_name);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no file parameter \"",
            option_name,
            "\" of a single value of the type of the new default is registered"
        );

        // Reset the default value
        parm_object->resetDefault(def_val);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
     * @brief Adds a group of parameters, which the configuration file holds under one group key.
     * When the group has been read using parseConfigFile, a call-back function is executed with the
     * values of all of its parameters.
     *
     * @tparam par_type The types of the parameters, in the order of the file
     * @param label The JSON group label under which the parameters are nested
     * @param option_names The names of the parameters, one per type
     * @param def_vals The default values of the parameters
     * @param call_back The function to be executed with the parsed values
     * @param is_essential Whether this is an essential or a secondary group
     * @param comments The comments of the parameters, one per type (or none)
     * @return A reference to the registered parameter proxy, to allow further configuration
     */
    template <typename... par_type>
    GParsableI &registerFileGroup(
        std::string const &label,
        std::vector<std::string> const &option_names,
        std::tuple<par_type...> const &def_vals,
        std::type_identity_t<GMoveOnlyFunctionT<void(par_type...)>> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::vector<std::string> const &comments = {}
    ) {
        checkThat(not option_names.empty(), "The group \"", label, "\" holds no parameter");
        checkFileKeyFree_(option_names.front(), label);
        for(std::size_t i = 0; i < option_names.size(); ++i) {
            checkThat(
                std::ranges::count(option_names, option_names[i]) == 1,
                "The group \"",
                label,
                "\" cannot hold two parameters named \"",
                option_names[i],
                "\""
            );
        }

        auto group_ptr = std::make_unique<GFileGroupParsableParameterT<par_type...>>(
            label,
            option_names,
            comments.empty() ? std::vector<std::string>(option_names.size()) : comments,
            def_vals,
            is_essential
        );
        group_ptr->registerCallBackFunction(std::move(call_back));

        return this->addFileProxy_(std::move(group_ptr));
    }

    /***************************************************************************/
    /**
     * @brief Resets the default values of a group (see registerFileGroup()); meant to be called
     * before any parsing takes place, as the values are overwritten as well.
     *
     * @tparam par_type The types of the group's parameters
     * @param first_option_name The name of the group's first parameter, which identifies it
     * @param def_vals The new default values
     */
    template <typename... par_type>
    void resetFileGroupDefaults(
        std::string const &first_option_name,
        std::tuple<par_type...> const &def_vals
    ) {
        auto *const group = file_at<GFileGroupParsableParameterT<par_type...>>(first_option_name);
        checkThat(
            group != nullptr,
            "resetFileGroupDefaults(): no group whose first parameter is \"",
            first_option_name,
            "\" is registered with the types of the new defaults"
        );
        group->resetDefault(def_vals);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds a vector of configurable type to the collection, using a
	  * call-back function
	  *
	  * @tparam parameter_type The element type of the parameter vector
	  * @param option_name The name of the option
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param call_back The function to be executed with the parsed vector
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::vector<parameter_type> const &def_val,
        GMoveOnlyFunctionT<void(std::vector<parameter_type>)> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        checkFileKeyFree_(option_name, option_name);

        auto vec_parm_ptr = std::make_unique<GFileVectorParsableParameterT<parameter_type>>(
            option_name,
            comment,
            def_val,
            is_essential
        );

        vec_parm_ptr->registerCallBackFunction(std::move(call_back));

        return this->addFileProxy_(std::move(vec_parm_ptr));
    }

    /***************************************************************************/
    /**
	  * Adds a reference to a vector of configurable type to the collection
	  *
	  * @tparam parameter_type The element type of the parameter vector
	  * @param option_name The name of the option
	  * @param stored_reference The vector to which the parsed values will be assigned
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::vector<parameter_type> &stored_reference,
        std::vector<parameter_type> const &def_val,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        // Assigning to the caller's reference is a special case of the callback proxy.
        return registerFileParameter<parameter_type>(
            option_name,
            def_val,
            [&stored_reference](std::vector<parameter_type> v) { stored_reference = std::move(v); },
            is_essential,
            comment
        );
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam parameter_type The element type of the parameter vector
	  * @param option_name The name of the option whose default values should be reset
	  * @param def_val The new default values
	  */
    template <typename parameter_type>
    void resetFileParameterDefaults(
        std::string const &option_name,
        std::vector<parameter_type> const &def_val
    ) {
        // Retrieve the parameter object with this name
        auto *const parm_object =
            file_at<GFileVectorParsableParameterT<parameter_type>>(option_name);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no vector file parameter \"",
            option_name,
            "\" is registered with the element type of the new defaults"
        );

        // Reset the default value
        parm_object->resetDefault(def_val);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds an array of configurable type but fixed size to the collection.
	  * This allows to make sure that a given amount of configuration options
	  * must be available.
	  *
	  * @tparam parameter_type The element type of the parameter array
	  * @tparam N The fixed number of elements in the array
	  * @param option_name The name of the option
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param call_back The function to be executed with the parsed array
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type, std::size_t N>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::array<parameter_type, N> const &def_val,
        GMoveOnlyFunctionT<void(std::array<parameter_type, N>)> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        checkFileKeyFree_(option_name, option_name);

        auto array_parm_ptr = std::make_unique<GFileArrayParsableParameterT<parameter_type, N>>(
            option_name,
            comment,
            def_val,
            is_essential
        );

        // Register the call back function
        array_parm_ptr->registerCallBackFunction(std::move(call_back));

        return this->addFileProxy_(std::move(array_parm_ptr));
    }

    /***************************************************************************/
    /**
	  * Adds a reference to an array of configurable type but fixed size
	  * to the file parameter collection
	  *
	  * @tparam parameter_type The element type of the parameter array
	  * @tparam N The fixed number of elements in the array
	  * @param option_name The name of the option
	  * @param stored_reference The array to which the parsed values will be assigned
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type, std::size_t N>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::array<parameter_type, N> &stored_reference,
        std::array<parameter_type, N> const &def_val,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        // Assigning to the caller's reference is a special case of the callback proxy.
        return registerFileParameter<parameter_type, N>(
            option_name,
            def_val,
            [&stored_reference](std::array<parameter_type, N> v) {
                stored_reference = std::move(v);
            },
            is_essential,
            comment
        );
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam parameter_type The element type of the parameter array
	  * @tparam N The fixed number of elements in the array
	  * @param option_name The name of the option whose default values should be reset
	  * @param def_val The new default values
	  */

    template <typename parameter_type, std::size_t N>
    void resetFileParameterDefaults(
        std::string const &option_name,
        std::array<parameter_type, N> const &def_val
    ) {
        // Retrieve the parameter object with this name
        auto *const parm_object =
            file_at<GFileArrayParsableParameterT<parameter_type, N>>(option_name);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no array file parameter \"",
            option_name,
            "\" of ",
            N,
            " values is registered with the element type of the new defaults"
        );

        // Reset the default value
        parm_object->resetDefault(def_val);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds a reference to a configurable type to the command line parameters.
	  *
	  * This and the overloads below (an option without a default, with a call-back, given several
	  * times) are the parser's own entry for command-line options, on which registerCLSettings()
	  * (common/GSettings.hpp) is built. A program declares its own options as a settings struct
	  * with keys() and registers them with registerCLSettings(gpb, options).
	  *
	  * @tparam parameter_type The type of the command-line parameter
	  * @param option_name The name of the option
	  * @param parameter The variable to which the parsed value will be assigned
	  * @param def_val The default value used if the option is absent from the command line
	  * @param comment A comment to be shown in the command-line help
	  * @param implicit_allowed Whether the option may be given without a value (e.g. --server vs --server=true)
	  * @param impl_val The implicit value used when only the option name is given
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GCLParsableI &registerCLParameter(
        std::string const &option_name,
        parameter_type &parameter,
        parameter_type const &def_val,
        std::string const &comment = std::string(),
        bool implicit_allowed = GCL_IMPLICIT_NOT_ALLOWED,
        const parameter_type &impl_val = GDefaultValueT<parameter_type>::value()
    ) {
        checkNotRegistered_(option_name, cl_parameter_proxies_);

        return addCLProxy_(
            std::make_unique<GCLReferenceParsableParameterT<parameter_type>>(
                parameter,
                option_name,
                comment,
                def_val,
                implicit_allowed,
                impl_val
            )
        );
    }

    /***************************************************************************/
    /**
     * @brief Adds an option without a default: @p parameter receives a value only if the option is
     * given, and stays as it was otherwise (so that "not given" needs no reserved value). Defined
     * in common/GCommandLineParser.hpp.
     */
    template <typename parameter_type>
    GCLParsableI &registerCLParameter(
        std::string const &option_name,
        std::optional<parameter_type> &parameter,
        std::string const &comment = std::string(),
        std::optional<std::type_identity_t<parameter_type>> const &implicit_value = std::nullopt
    );

    /***************************************************************************/
    /**
     * @brief Adds an option whose value goes to @p call_back after the parse, @p def_val if the
     * option is not given (the command-line twin of the file parameter with a call-back). The
     * library provides it for the types of Detail::GCLCallBackOptionT; another type (an
     * enumeration of the program) needs common/GCommandLineParser.hpp where it is registered.
     */
    template <typename parameter_type>
    GCLParsableI &registerCLParameter(
        std::string const &option_name,
        parameter_type const &def_val,
        GMoveOnlyFunctionT<void(parameter_type)> call_back,
        std::string const &comment = std::string()
    ) {
        return Detail::GCLCallBackOptionT<parameter_type>::registerOption(
            *this,
            option_name,
            def_val,
            std::move(call_back),
            comment
        );
    }

    /***************************************************************************/
    /**
     * @brief Adds an option that may be given several times (--module a --module b); @p values
     * receives all values in order, @p def_val if the option is not given. Defined in
     * common/GCommandLineParser.hpp.
     */
    template <typename parameter_type>
    GCLParsableI &registerCLRepeatableParameter(
        std::string const &option_name,
        std::vector<parameter_type> &values,
        std::string const &comment = std::string(),
        std::vector<parameter_type> const &def_val = {}
    );

private:
    /***************************************************************************/
    /**
     * @brief Locates the proxy registered under @p option_name, or the end iterator.
     *
     * A proxy is identified by its first option name.
     * @tparam proxy_vector_type The proxy-vector type (file or command-line proxies; const or not)
     * @param proxies The proxy store to search
     * @param option_name The (first) option name to look for
     * @return An iterator to the matching proxy, or proxies.end() if there is none
     */
    template <typename proxy_vector_type>
    static auto findProxyByName_(proxy_vector_type &proxies, std::string const &option_name) {
        return std::ranges::find_if(proxies, [&](auto const &candidate_ptr) {
            return (candidate_ptr->GParsableI::optionName(0) == option_name);
        });
    }

    /***************************************************************************/
    /**
     * @brief The check shared by every registration overload (a file parameter's through
     * checkFileKeyFree_()): throws if an option of the given name was already registered in
     * @p proxies.
     * @tparam proxy_vector_type The proxy-vector type (file or command-line proxies)
     * @param option_name The (first) option name about to be registered
     * @param proxies The proxy store to look in
     * @param place The place of the registration (defaulted to the caller's location)
     */
    template <typename proxy_vector_type>
    static void checkNotRegistered_(
        std::string const &option_name,
        proxy_vector_type const &proxies,
        std::source_location const &place = std::source_location::current()
    ) {
        checkThat(
            GCheckCondition(findProxyByName_(proxies, option_name) == proxies.end(), place),
            "Parameter ",
            option_name,
            " has already been registered"
        );
    }

    /***************************************************************************/
    /**
     * @brief The check of every file-parameter registration: besides the option name (see
     * checkNotRegistered_()), the key the new parameter writes at the top of the configuration file
     * -- its option name, or the label of a group of parameters -- must be free: neither the
     * key of another file parameter nor "header", the key of the file's header. Two parameters with
     * one key would write the same entry, and the later one would replace the earlier one.
     * @param option_name The (first) option name about to be registered
     * @param top_level_key The configuration-file key the new parameter writes
     * @param place The place of the registration (defaulted to the caller's location)
     */
    void checkFileKeyFree_(
        std::string const &option_name,
        std::string const &top_level_key,
        std::source_location const &place = std::source_location::current()
    ) const {
        checkNotRegistered_(option_name, file_parameter_proxies_, place);
        bool const is_header = (top_level_key == "header");
        checkThat(
            GCheckCondition(
                not is_header && std::ranges::none_of(
                                     file_parameter_proxies_,
                                     [&](auto const &proxy_ptr) {
                                         return proxy_ptr->topLevelConfigKey() == top_level_key;
                                     }
                                 ),
                place
            ),
            "The configuration-file key \"",
            top_level_key,
            "\" is already taken",
            is_header ? " by the header of the file"
                      : " by another parameter (a parameter name or the label of a group)"
        );
    }

    /***************************************************************************/

    // In registration order, the order of the written file
    std::vector<std::unique_ptr<GFileParsableI>>
        file_parameter_proxies_; ///< Holds file parameter proxies, in registration order
    std::vector<std::unique_ptr<GCLParsableI>>
        cl_parameter_proxies_; ///< Holds command line parameter proxies, in registration order

    /** A section of the help text (beginCLSection()) */
    struct CLSection {
        std::string caption; ///< The heading of the options --help lists
        std::string
            hidden_caption; ///< The heading of the hidden options; empty: listed under caption
    };
    std::vector<CLSection>
        cl_sections_; ///< The sections of the help text, in the order they were begun
    std::set<std::string>
        given_explicitly_; ///< The options the last parse found on the command line (long names)

    std::filesystem::path
        config_base_dir_; ///< The directory GEM_CONFIG_BASE_DIR names; empty if it was not set

    /** @brief The path of a configuration file below config_base_dir_ (as given if it is empty) */
    [[nodiscard]] std::filesystem::path
    belowBaseDir_(std::filesystem::path const &config_file) const;

    /**
     * @brief Stores a file proxy, in registration order
     * @tparam proxy_type The type of the proxy
     * @param proxy The proxy
     * @return The proxy, to allow further configuration
     */
    template <typename proxy_type>
    proxy_type &addFileProxy_(std::unique_ptr<proxy_type> proxy) {
        proxy_type &stored = *proxy;
        file_parameter_proxies_.push_back(std::move(proxy));
        return stored;
    }

    /** @brief Stores a command-line proxy in the current section of the help text */
    GCLParsableI &addCLProxy_(std::unique_ptr<GCLParsableI> proxy);
    /**
     * @brief Adds the command-line options to @p desc, grouped by section; with @p show_all the
     * hidden ones too, with @p with_help --help and --show_all at the head of the first section
     */
    void describeCLOptions_(
        boost::program_options::options_description &desc,
        bool show_all,
        bool with_help
    ) const;
    /** @brief The text --help prints for the program @p usage_string names */
    [[nodiscard]] std::string helpText_(std::string const &usage_string) const;
    /**
     * @brief Parses the command line against @p desc, records the options given, assigns the
     * values; throws GCommandLineError if it is malformed
     */
    boost::program_options::variables_map parseAgainst_(
        int argc,
        char **argv,
        boost::program_options::options_description const &desc,
        std::string const &usage_string,
        bool permissive
    );

    /**
     * @brief Shared implementation of parseConfigFile()/updateConfigFile(): reads @p config_file (creating
     * it from defaults if absent), applies it to the registered options and, when @p do_rewrite is set and
     * the file already existed, rewrites it in canonical form; throws on any failure.
     */
    void doParseConfigFile_(
        std::filesystem::path const &config_file,
        boost::json::value *captured,
        bool do_rewrite,
        std::string const &rewrite_header = ""
    );
    /** What became of a key of an earlier version */
    struct FormerKey {
        std::string message; ///< What a message about the key says
        std::string key;     ///< Its name now (registerFormerKey()); empty: it is gone
    };
    /** The keys of earlier versions (registerFormerKey(), registerRetiredKey()) */
    std::map<std::string, FormerKey> former_keys_;
    /** @brief The top-level keys the registered parameters occupy, each with the keys of its group */
    [[nodiscard]] std::map<std::string, std::vector<std::string>> knownConfigKeys_() const;
    /** A key of a configuration file that no registered parameter reads */
    struct UnknownKey {
        std::string key;                ///< The key, "group/key" within a group
        std::vector<std::string> known; ///< The keys known at its place
    };
    /** @brief The keys of @p obj that no registered parameter reads, those within a group included */
    [[nodiscard]] std::vector<UnknownKey> unknownKeys_(boost::json::object const &obj) const;
    /**
     * @brief Moves the value of every former key in @p obj to the key's name now, for an update of
     * the file @p config_path, and logs each
     */
    void
    carryOverFormerKeys_(boost::json::object &obj, std::filesystem::path const &config_path) const;
    /**
     * @brief The unknown-key diagnostic of loadFromDocument(): warns about (or refuses) each key of
     * @p obj that no registered parameter consumes, naming the nearest known key
     */
    void checkUnknownKeys_(
        boost::json::object const &obj,
        std::filesystem::path const &config_path
    ) const;
    /**
     * @brief Resolves @p config_file against the configured base directory (creating the directory if
     * absent), creates the file from defaults if it does not yet exist, and validates an existing file
     * (regular file, ".json" extension). Sets @p file_existed and returns the resolved path.
     */
    std::filesystem::path
    resolveConfigPathAndEnsureFile(std::filesystem::path const &config_file, bool &file_existed);
    /**
     * @brief Update-in-place rewrite: reports on-disk keys no registered parameter consumes, then rewrites
     * @p config_path in canonical form (using @p root's current values / @p rewrite_header).
     */
    void reportAndRewriteConfigFile(
        boost::json::value const &root,
        std::filesystem::path const &config_path,
        std::string const &rewrite_header
    );
    /**
     * @brief Builds the canonical configuration document (header + one entry per registered file
     * option: value = the current parsed/default value, default = the registered default). Shared by
     * writeConfigFile() and the update-in-place rewrite.
     */
    [[nodiscard]] boost::json::value
    buildConfigDocument_(std::string const &header, bool write_all) const;
    /**
     * @brief Writes the configuration file from the registered options (creating its directory),
     * replacing it as a whole; without the no-overwrite guard of writeConfigFile(), so that processes
     * that create one missing file at the same time all succeed.
     */
    void createConfigFile_(
        std::filesystem::path const &config_file,
        std::string const &header,
        bool write_all
    ) const;
    /**
     * @brief Atomically replaces @p config_file with the pretty-printed serialization of @p document
     * (Gem::Common::replaceFileAtomically()); used by the creation of a missing file and by the
     * update path, which are the callers that may overwrite a file.
     */
    void atomicReplaceConfigFile_(
        std::filesystem::path const &config_file,
        boost::json::value const &document
    ) const;

    static std::mutex
        configfile_parser_mutex_; ///< Synchronization of access to configuration files (may only happen serially)
    // The four process-wide switches (see resetProcessSettings() for their defaults). Process-wide by
    // design: --update_configs, for one, applies to every configuration file of the process. Atomic,
    // because parsers on several threads read them.
    static std::atomic<bool>
        unknown_key_is_error_; ///< If true, an unknown configuration-file key throws instead of warning
    static std::atomic<bool>
        check_unknown_keys_; ///< If true, a genuine config-file parse warns about keys no registered parameter consumes (group-aware, runs once per parse)
    static std::atomic<bool>
        update_in_place_; ///< If true, a successful parseConfigFile() that read an existing file also rewrites it in canonical form
    static std::atomic<bool>
        emit_timestamp_; ///< If true, a generated config's header carries a creation timestamp (disable for byte-stable, version-controlled output)
};

/******************************************************************************/
namespace Detail {
/**
 * @brief The registration of an option whose value goes to a call-back
 * (GParserBuilder::registerCLParameter()). It needs Boost.ProgramOptions, so it is defined in
 * common/GCommandLineParser.hpp, and the library instantiates it for the types listed below: a
 * translation unit that includes only this header (one that builds a GSettingsListT, say) links
 * for them. An option of another type needs common/GCommandLineParser.hpp where it is registered.
 *
 * @tparam parameter_type The type of the value
 */
template <typename parameter_type>
struct GCLCallBackOptionT {
    /**
     * @brief The body of GParserBuilder::registerCLParameter() with a call-back, on @p gpb
     * (documented at its definition in common/GCommandLineParser.hpp)
     */
    static GCLParsableI &registerOption(
        GParserBuilder &gpb,
        std::string const &option_name,
        parameter_type const &def_val,
        GMoveOnlyFunctionT<void(parameter_type)> call_back,
        std::string const &comment
    );
};

// The types the library instantiates it for (GParserBuilder.cpp holds the same list)
extern template struct GCLCallBackOptionT<bool>;
extern template struct GCLCallBackOptionT<std::int8_t>;
extern template struct GCLCallBackOptionT<std::uint8_t>;
extern template struct GCLCallBackOptionT<std::int16_t>;
extern template struct GCLCallBackOptionT<std::uint16_t>;
extern template struct GCLCallBackOptionT<std::int32_t>;
extern template struct GCLCallBackOptionT<std::uint32_t>;
extern template struct GCLCallBackOptionT<std::int64_t>;
extern template struct GCLCallBackOptionT<std::uint64_t>;
extern template struct GCLCallBackOptionT<float>;
extern template struct GCLCallBackOptionT<double>;
extern template struct GCLCallBackOptionT<std::string>;
extern template struct GCLCallBackOptionT<std::chrono::nanoseconds>;
extern template struct GCLCallBackOptionT<std::chrono::microseconds>;
extern template struct GCLCallBackOptionT<std::chrono::milliseconds>;
extern template struct GCLCallBackOptionT<std::chrono::seconds>;
extern template struct GCLCallBackOptionT<std::chrono::minutes>;
extern template struct GCLCallBackOptionT<std::chrono::hours>;
extern template struct GCLCallBackOptionT<GHmsDuration>;
extern template struct GCLCallBackOptionT<GNumberOrAuto>;
} /* namespace Detail */

/******************************************************************************/
} /* namespace Gem::Common */
